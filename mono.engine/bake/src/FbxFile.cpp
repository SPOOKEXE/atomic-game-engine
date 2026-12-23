#include "FbxFile.hpp"

#include <engine/core/Chars.hpp>

#include <algorithm>
#include <charconv>
#include <cstring>
#include <limits>
#include <miniz.h>

namespace engine::bake::detail {

	namespace {
		constexpr std::string_view BINARY_MAGIC{"Kaydara FBX Binary  \0\x1A\0", 23};

		uint64_t Little(const char *from, size_t width) {
			uint64_t value = 0;
			for (size_t at = width; at-- > 0;)
				value = (value << 8) | static_cast<unsigned char>(from[at]);
			return value;
		}

		// Whole numbers here are indices and ids, far inside what a double holds.
		bool Whole(double value) {
			return value > -9.0e15 && value < 9.0e15;
		}

		size_t WidthOf(char element) {
			switch (element) {
			case 'b':
			case 'c':
				return 1;
			case 'i':
			case 'f':
				return 4;
			case 'l':
			case 'd':
				return 8;
			default:
				return 0;
			}
		}

		// Reads the text form one token at a time.
		class TextReader {
		  public:
			explicit TextReader(std::string_view text, size_t &nodes) : Text(text), Nodes(nodes) {}

			bool Records(int depth, std::vector<FbxNode> &out) {
				if (depth > FbxFile::MAXIMUM_DEPTH) return Fail("nests too deeply");
				for (;;) {
					Skip(true);
					if (At >= Text.size()) return depth == 0 || Fail("ends inside a record");
					if (Text[At] == '}') {
						if (depth == 0) return Fail("closes a record that is not open");
						At++;
						return true;
					}
					FbxNode node;
					const size_t start = At;
					while (At < Text.size() && Text[At] != ':' && !Space(Text[At]))
						At++;
					node.Name = Text.substr(start, At - start);
					if (At >= Text.size() || Text[At] != ':' || node.Name.empty())
						return Fail("expects a name and a colon");
					At++;
					if (++Nodes > FbxFile::MAXIMUM_NODES) return Fail("holds too many records");
					if (!Values(node)) return false;
					Skip(false);
					if (At < Text.size() && Text[At] == '{') {
						At++;
						if (!node.Values.empty() && node.Values.back().Type == FbxValue::Kind::Array) {
							if (!Array(node.Values.back())) return false;
						} else if (!Records(depth + 1, node.Children)) {
							return false;
						}
					}
					out.push_back(std::move(node));
				}
			}

			std::string Failure;

		  private:
			static bool Space(char value) {
				return value == ' ' || value == '\t' || value == '\r' || value == '\n';
			}

			bool Fail(const char *reason) {
				const auto line =
					1 + std::count(
							Text.begin(),
							Text.begin() + static_cast<std::ptrdiff_t>(std::min(At, Text.size())),
							'\n'
						);
				Failure = "line " + std::to_string(line) + " " + reason;
				return false;
			}

			void Skip(bool lines) {
				while (At < Text.size()) {
					if (Text[At] == ';') {
						while (At < Text.size() && Text[At] != '\n')
							At++;
					} else if (Text[At] == ' ' || Text[At] == '\t' || Text[At] == '\r' ||
							   (lines && Text[At] == '\n')) {
						At++;
					} else {
						return;
					}
				}
			}

			bool Values(FbxNode &node) {
				for (;;) {
					// A value list goes over a line end only after a comma.
					Skip(!node.Values.empty());
					if (At >= Text.size() || Text[At] == '{' || Text[At] == '}' || Text[At] == '\n')
						return true;
					FbxValue value;
					if (Text[At] == '"') {
						const size_t close = Text.find('"', At + 1);
						if (close == std::string_view::npos) return Fail("leaves a string open");
						value.Type = FbxValue::Kind::Text;
						value.Bytes = Text.substr(At + 1, close - At - 1);
						At = close + 1;
					} else if (Text[At] == '*') {
						At++;
						uint32_t count = 0;
						const auto read = std::from_chars(Text.data() + At, Text.data() + Text.size(), count);
						if (read.ec != std::errc{}) return Fail("states an array of no length");
						At = static_cast<size_t>(read.ptr - Text.data());
						value.Type = FbxValue::Kind::Array;
						value.Element = 't';
						value.Count = count;
						node.Values.push_back(value);
						return true;
					} else {
						const size_t start = At;
						while (At < Text.size() && Text[At] != ',' && Text[At] != '{' && Text[At] != '}' &&
							   !Space(Text[At]))
							At++;
						const std::string_view word = Text.substr(start, At - start);
						if (word.empty()) return Fail("expects a value");
						const char *end = word.data() + word.size();
						if (const auto whole = std::from_chars(word.data(), end, value.Integer);
							whole.ec == std::errc{} && whole.ptr == end) {
							value.Type = FbxValue::Kind::Integer;
						} else if (const auto real = core::FromChars(word.data(), end, value.Real);
								   real.ec == std::errc{} && real.ptr == end) {
							value.Type = FbxValue::Kind::Real;
						} else {
							value.Type = FbxValue::Kind::Text;
							value.Bytes = word;
						}
					}
					node.Values.push_back(value);
					Skip(false);
					if (At >= Text.size() || Text[At] != ',') return true;
					At++;
				}
			}

			bool Array(FbxValue &value) {
				Skip(true);
				if (Text.substr(At, 2) == "a:") At += 2;
				const size_t close = Text.find('}', At);
				if (close == std::string_view::npos) return Fail("leaves an array open");
				value.Bytes = Text.substr(At, close - At);
				At = close + 1;
				return true;
			}

			std::string_view Text;
			size_t At = 0;
			size_t &Nodes;
		};
	}

	const FbxNode *FbxNode::Child(std::string_view name) const {
		for (const FbxNode &child : Children)
			if (child.Name == name) return &child;
		return nullptr;
	}

	std::string_view FbxNode::Text(size_t index) const {
		return index < Values.size() && Values[index].Type == FbxValue::Kind::Text ? Values[index].Bytes
																				   : std::string_view{};
	}

	int64_t FbxNode::Integer(size_t index, int64_t fallback) const {
		if (index >= Values.size()) return fallback;
		const FbxValue &value = Values[index];
		if (value.Type == FbxValue::Kind::Integer) return value.Integer;
		if (value.Type == FbxValue::Kind::Real && Whole(value.Real)) return static_cast<int64_t>(value.Real);
		return fallback;
	}

	bool FbxFile::Open(std::span<const std::byte> bytes, std::string &failure) {
		Bytes = bytes;
		const std::string_view text(reinterpret_cast<const char *>(bytes.data()), bytes.size());
		const bool read =
			text.starts_with(BINARY_MAGIC.substr(0, 20)) ? OpenBinary(failure) : OpenText(failure);
		if (!read) return false;
		if (Format < 7000 || Format >= 8000) {
			failure = "is FBX version " + std::to_string(Format) + "; export it as FBX 7.0 to 7.7";
			return false;
		}
		return true;
	}

	bool FbxFile::OpenBinary(std::string &failure) {
		if (Bytes.size() < 27) {
			failure = "ends inside its header";
			return false;
		}
		Format = static_cast<int64_t>(Little(reinterpret_cast<const char *>(Bytes.data()) + 23, 4));
		size_t at = 27;
		return ReadRecords(at, Bytes.size(), 0, Tree.Children, failure);
	}

	bool FbxFile::OpenText(std::string &failure) {
		const std::string_view text(reinterpret_cast<const char *>(Bytes.data()), Bytes.size());
		if (text.substr(0, 4096).find("FBX") == std::string_view::npos) {
			failure = "not an FBX file";
			return false;
		}
		TextReader reader(text, Nodes);
		if (!reader.Records(0, Tree.Children)) {
			failure = reader.Failure;
			return false;
		}
		if (const FbxNode *header = Tree.Child("FBXHeaderExtension"))
			if (const FbxNode *version = header->Child("FBXVersion")) Format = version->Integer();
		return true;
	}

	bool
	FbxFile::ReadRecords(size_t &at, size_t end, int depth, std::vector<FbxNode> &out, std::string &failure) {
		const char *base = reinterpret_cast<const char *>(Bytes.data());
		// 7.5 widened the three lengths, which is the only difference.
		const size_t width = Format >= 7500 ? 8 : 4;
		const size_t head = width * 3 + 1;
		const auto refuse = [&](const char *reason) {
			failure = "the record at byte " + std::to_string(at) + " " + reason;
			return false;
		};
		if (depth > MAXIMUM_DEPTH) return refuse("nests too deeply");
		while (end - at >= head) {
			const uint64_t recordEnd = Little(base + at, width);
			const uint64_t values = Little(base + at + width, width);
			const uint64_t valueBytes = Little(base + at + width * 2, width);
			const size_t nameBytes = static_cast<unsigned char>(base[at + width * 3]);
			if (recordEnd == 0) {
				// The empty record that closes a list.
				at += head;
				return true;
			}
			const size_t start = at + head;
			if (recordEnd > end || recordEnd < start || nameBytes > recordEnd - start ||
				valueBytes > recordEnd - start - nameBytes)
				return refuse("runs past what holds it");
			if (++Nodes > MAXIMUM_NODES) return refuse("is one of too many");
			FbxNode node;
			node.Name = std::string_view(base + start, nameBytes);
			size_t inside = start + nameBytes;
			const size_t valueEnd = inside + static_cast<size_t>(valueBytes);
			if (values > valueBytes) return refuse("states more values than it has bytes for");
			if (!ReadValues(inside, valueEnd, static_cast<size_t>(values), node))
				return refuse("holds a damaged value");
			if (inside < recordEnd &&
				!ReadRecords(inside, static_cast<size_t>(recordEnd), depth + 1, node.Children, failure))
				return false;
			at = static_cast<size_t>(recordEnd);
			out.push_back(std::move(node));
		}
		// The file's own list may end at its footer. An inner one has a closing
		// record, or stops exactly where it should.
		return true;
	}

	bool FbxFile::ReadValues(size_t &at, size_t end, size_t count, FbxNode &node) {
		const char *base = reinterpret_cast<const char *>(Bytes.data());
		for (size_t index = 0; index < count; index++) {
			if (at >= end) return false;
			const char type = base[at++];
			FbxValue value;
			const auto fixed = [&](size_t width) -> uint64_t {
				if (end - at < width) return 0;
				const uint64_t raw = Little(base + at, width);
				at += width;
				return raw;
			};
			const size_t left = end - at;
			switch (type) {
			case 'Y':
				if (left < 2) return false;
				value.Integer = static_cast<int16_t>(fixed(2));
				break;
			case 'C':
			case 'B':
				if (left < 1) return false;
				value.Integer = static_cast<int64_t>(fixed(1) & 1u);
				break;
			case 'I':
				if (left < 4) return false;
				value.Integer = static_cast<int32_t>(fixed(4));
				break;
			case 'L':
				if (left < 8) return false;
				value.Integer = static_cast<int64_t>(fixed(8));
				break;
			case 'F': {
				if (left < 4) return false;
				const uint32_t raw = static_cast<uint32_t>(fixed(4));
				float narrow = 0.0f;
				std::memcpy(&narrow, &raw, 4);
				value.Type = FbxValue::Kind::Real;
				value.Real = narrow;
				break;
			}
			case 'D': {
				if (left < 8) return false;
				const uint64_t raw = fixed(8);
				value.Type = FbxValue::Kind::Real;
				std::memcpy(&value.Real, &raw, 8);
				break;
			}
			case 'S':
			case 'R': {
				if (left < 4) return false;
				const uint64_t length = fixed(4);
				if (length > end - at) return false;
				value.Type = FbxValue::Kind::Text;
				value.Bytes = std::string_view(base + at, static_cast<size_t>(length));
				at += static_cast<size_t>(length);
				break;
			}
			case 'b':
			case 'c':
			case 'i':
			case 'l':
			case 'f':
			case 'd': {
				if (left < 12) return false;
				value.Type = FbxValue::Kind::Array;
				value.Element = type;
				value.Count = static_cast<uint32_t>(fixed(4));
				const uint64_t encoding = fixed(4);
				const uint64_t stored = fixed(4);
				const uint64_t plain = uint64_t{value.Count} * WidthOf(type);
				const uint64_t length = encoding == 0 ? plain : stored;
				if (encoding > 1 || length > end - at) return false;
				value.Deflated = encoding == 1;
				value.Bytes = std::string_view(base + at, static_cast<size_t>(length));
				at += static_cast<size_t>(length);
				break;
			}
			default:
				return false;
			}
			node.Values.push_back(value);
		}
		return at == end;
	}

	template <typename Value> bool FbxFile::Numbers(const FbxNode *node, std::vector<Value> &out) {
		out.clear();
		if (node == nullptr || node->Values.empty()) return false;
		const FbxValue &array = node->Values.front();
		if (array.Type != FbxValue::Kind::Array) {
			// Before arrays had a form of their own, and in files written by
			// hand, the numbers are the values.
			out.reserve(node->Values.size());
			for (const FbxValue &value : node->Values) {
				if constexpr (std::numeric_limits<Value>::is_integer)
					if (value.Type == FbxValue::Kind::Real && !Whole(value.Real)) return false;
				out.push_back(static_cast<Value>(value.Number()));
			}
			return true;
		}
		if (array.Element == 't') {
			const char *at = array.Bytes.data();
			const char *const end = at + array.Bytes.size();
			// A number and its comma are two characters at least.
			if (array.Count > array.Bytes.size() / 2 + 1) return false;
			out.reserve(array.Count);
			while (at < end) {
				if (*at == ',' || *at == ' ' || *at == '\t' || *at == '\r' || *at == '\n') {
					at++;
					continue;
				}
				double value = 0.0;
				const auto read = core::FromChars(at, end, value);
				if (read.ec != std::errc{} || out.size() >= array.Count) return false;
				if constexpr (std::numeric_limits<Value>::is_integer)
					if (!Whole(value)) return false;
				out.push_back(static_cast<Value>(value));
				at = read.ptr;
			}
			return out.size() == array.Count;
		}

		const size_t width = WidthOf(array.Element);
		const uint64_t plain = uint64_t{array.Count} * width;
		if (plain > MAXIMUM_ARRAY_BYTES || plain > MAXIMUM_INFLATED_BYTES - Inflated) return false;
		std::vector<char> inflated;
		const char *from = array.Bytes.data();
		if (array.Deflated) {
			// Deflate reaches about 1030 to 1, so a count past that is a claim the
			// bytes cannot meet and is refused before it is allocated.
			if (plain / 1040 > array.Bytes.size()) return false;
			Inflated += static_cast<size_t>(plain);
			inflated.resize(static_cast<size_t>(plain));
			mz_ulong produced = static_cast<mz_ulong>(plain);
			if (mz_uncompress(
					reinterpret_cast<unsigned char *>(inflated.data()),
					&produced,
					reinterpret_cast<const unsigned char *>(from),
					static_cast<mz_ulong>(array.Bytes.size())
				) != MZ_OK ||
				produced != plain)
				return false;
			from = inflated.data();
		}
		out.resize(array.Count);
		for (size_t index = 0; index < out.size(); index++) {
			const uint64_t raw = Little(from + index * width, width);
			double real = 0.0;
			int64_t whole = 0;
			switch (array.Element) {
			case 'f': {
				const uint32_t bits = static_cast<uint32_t>(raw);
				float narrow = 0.0f;
				std::memcpy(&narrow, &bits, 4);
				real = narrow;
				break;
			}
			case 'd':
				std::memcpy(&real, &raw, 8);
				break;
			case 'i':
				whole = static_cast<int32_t>(raw);
				break;
			default:
				whole = static_cast<int64_t>(raw);
				break;
			}
			const bool isReal = array.Element == 'f' || array.Element == 'd';
			if constexpr (std::numeric_limits<Value>::is_integer) {
				if (isReal && !Whole(real)) return false;
				out[index] = isReal ? static_cast<Value>(real) : static_cast<Value>(whole);
			} else {
				out[index] = isReal ? real : static_cast<double>(whole);
			}
		}
		return true;
	}

	bool FbxFile::Reals(const FbxNode *node, std::vector<double> &out) {
		return Numbers(node, out);
	}

	bool FbxFile::Integers(const FbxNode *node, std::vector<int64_t> &out) {
		return Numbers(node, out);
	}
}
