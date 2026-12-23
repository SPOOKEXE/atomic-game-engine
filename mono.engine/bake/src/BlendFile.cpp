#include "BlendFile.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <miniz.h>
#include <unordered_set>
#include <zstd.h>

namespace engine::bake::detail {

	namespace {
		// How much one step of either decompressor produces.
		constexpr size_t INFLATE_STEP = size_t{1} << 18;

		bool Starts(std::span<const std::byte> bytes, std::initializer_list<unsigned char> magic) {
			if (bytes.size() < magic.size()) return false;
			size_t at = 0;
			for (const unsigned char value : magic)
				if (std::to_integer<unsigned char>(bytes[at++]) != value) return false;
			return true;
		}

		// Blender 3.0 and later compress as a chain of small Zstandard frames
		// with a seek table in a skippable one, so the stream continues past the
		// first frame's end.
		bool
		InflateZstd(std::span<const std::byte> bytes, std::vector<std::byte> &out, std::string &failure) {
			ZSTD_DStream *stream = ZSTD_createDStream();
			if (stream == nullptr) {
				failure = "cannot start the Zstandard decoder";
				return false;
			}
			ZSTD_inBuffer input{bytes.data(), bytes.size(), 0};
			size_t state = 1;
			while (input.pos < input.size || state != 0) {
				const size_t held = out.size();
				if (held >= BlendFile::MAXIMUM_INFLATED_BYTES) {
					failure = "inflates past 1 GiB";
					break;
				}
				out.resize(held + INFLATE_STEP);
				ZSTD_outBuffer output{out.data() + held, INFLATE_STEP, 0};
				const size_t consumed = input.pos;
				state = ZSTD_decompressStream(stream, &output, &input);
				out.resize(held + output.pos);
				if (ZSTD_isError(state) != 0) {
					failure = "the Zstandard data is damaged";
					break;
				}
				if (output.pos == 0 && input.pos == consumed) {
					if (state != 0) failure = "the Zstandard data ends early";
					break;
				}
			}
			ZSTD_freeDStream(stream);
			return failure.empty();
		}

		// Files before 3.0 are one gzip member. The header has optional fields and
		// the body is a bare deflate stream.
		bool
		InflateGzip(std::span<const std::byte> bytes, std::vector<std::byte> &out, std::string &failure) {
			const auto byte = [&bytes](size_t at) {
				return at < bytes.size() ? std::to_integer<unsigned>(bytes[at]) : 0u;
			};
			const unsigned flags = byte(3);
			size_t at = 10;
			if ((flags & 4u) != 0) at += 2 + byte(at) + (byte(at + 1) << 8);
			for (const unsigned text : {8u, 16u}) {
				if ((flags & text) == 0) continue;
				while (at < bytes.size() && byte(at) != 0)
					at++;
				at++;
			}
			if ((flags & 2u) != 0) at += 2;
			if (at >= bytes.size() || bytes.size() > 0xFFFFFFFFu) {
				failure = "the gzip header is damaged";
				return false;
			}
			mz_stream stream{};
			stream.next_in = reinterpret_cast<const unsigned char *>(bytes.data() + at);
			stream.avail_in = static_cast<unsigned>(bytes.size() - at);
			if (mz_inflateInit2(&stream, -MZ_DEFAULT_WINDOW_BITS) != MZ_OK) {
				failure = "cannot start the gzip decoder";
				return false;
			}
			int state = MZ_OK;
			while (state == MZ_OK) {
				const size_t held = out.size();
				if (held >= BlendFile::MAXIMUM_INFLATED_BYTES) {
					failure = "inflates past 1 GiB";
					break;
				}
				// Deflate reaches about 1030 to 1. A stream past that spends no
				// input: the decoder takes a block with no codes in it, which
				// goes on for ever.
				if (held / 1040 > bytes.size()) break;
				out.resize(held + INFLATE_STEP);
				stream.next_out = reinterpret_cast<unsigned char *>(out.data() + held);
				stream.avail_out = INFLATE_STEP;
				state = mz_inflate(&stream, MZ_NO_FLUSH);
				const size_t produced = INFLATE_STEP - stream.avail_out;
				out.resize(held + produced);
				if (state == MZ_OK && produced == 0) break;
			}
			mz_inflateEnd(&stream);
			if (failure.empty() && state != MZ_STREAM_END) failure = "the gzip data is damaged";
			return failure.empty();
		}

		size_t AlignFour(size_t offset) {
			return (offset + 3u) & ~size_t{3};
		}
	}

	bool BlendFile::Open(std::span<const std::byte> bytes, std::string &failure) {
		failure.clear();
		Bytes = bytes;
		if (Starts(bytes, {0x28, 0xB5, 0x2F, 0xFD})) {
			if (!InflateZstd(bytes, Owned, failure)) return false;
			Bytes = Owned;
		} else if (Starts(bytes, {0x1F, 0x8B})) {
			if (!InflateGzip(bytes, Owned, failure)) return false;
			Bytes = Owned;
		}
		return Index(failure);
	}

	uint64_t BlendFile::Unsigned(size_t offset, size_t width) const {
		if (offset > Bytes.size() || width > Bytes.size() - offset) return 0;
		uint64_t value = 0;
		for (size_t at = 0; at < width; at++) {
			const size_t from = Swapped ? at : width - 1 - at;
			value = (value << 8) | std::to_integer<uint64_t>(Bytes[offset + from]);
		}
		return value;
	}

	bool BlendFile::Index(std::string &failure) {
		const std::string_view head(
			reinterpret_cast<const char *>(Bytes.data()), std::min<size_t>(Bytes.size(), 17)
		);
		if (head.size() < 12 || head.substr(0, 7) != "BLENDER") {
			failure = "not a Blender file";
			return false;
		}
		const auto digits = [&head](size_t at, size_t count) {
			int value = 0;
			for (size_t index = at; index < at + count; index++) {
				if (index >= head.size() || head[index] < '0' || head[index] > '9') return -1;
				value = value * 10 + (head[index] - '0');
			}
			return value;
		};
		// "BLENDER-v279" or "BLENDER_V279" up to 4.5, "BLENDER17-01v0503" from
		// 5.0. The later one states its own length.
		if (head[7] == '_' || head[7] == '-') {
			PointerBytes = head[7] == '_' ? 4 : 8;
			Swapped = head[8] == 'V';
			SavedBy = digits(9, 3);
			HeaderBytes = 12;
			if (head[8] != 'v' && head[8] != 'V') SavedBy = -1;
		} else {
			HeaderBytes = static_cast<size_t>(std::max(digits(7, 2), 0));
			if (HeaderBytes != 17 || head.size() < 17 || head[9] != '-' || digits(10, 2) != 1 ||
				head[12] != 'v') {
				failure = "a Blender container newer than this reads";
				return false;
			}
			PointerBytes = 8;
			LargeHeads = true;
			SavedBy = digits(13, 4);
		}
		if (SavedBy < 0) {
			failure = "the header holds no version";
			return false;
		}

		const uint32_t end = BlendCode('E', 'N', 'D', 'B');
		const uint32_t data = BlendCode('D', 'A', 'T', 'A');
		const size_t headBytes = LargeHeads ? 32 : 16 + PointerBytes;
		size_t at = HeaderBytes;
		size_t table = SIZE_MAX;
		bool ended = false;
		while (Bytes.size() - at >= headBytes) {
			BlendBlock block;
			// The code is four characters, so it has no byte order.
			block.Code = BlendCode(
				static_cast<char>(Bytes[at]),
				static_cast<char>(Bytes[at + 1]),
				static_cast<char>(Bytes[at + 2]),
				static_cast<char>(Bytes[at + 3])
			);
			uint64_t length = 0;
			if (LargeHeads) {
				block.Struct = static_cast<uint32_t>(Unsigned(at + 4, 4));
				block.Address = Unsigned(at + 8, 8);
				length = Unsigned(at + 16, 8);
				block.Count = Unsigned(at + 24, 8);
			} else {
				length = Unsigned(at + 4, 4);
				block.Address = Unsigned(at + 8, PointerBytes);
				block.Struct = static_cast<uint32_t>(Unsigned(at + 8 + PointerBytes, 4));
				block.Count = Unsigned(at + 12 + PointerBytes, 4);
			}
			at += headBytes;
			if (block.Code == end) {
				ended = true;
				break;
			}
			if (length > Bytes.size() - at) {
				failure = "a block states more bytes than the file holds";
				return false;
			}
			block.Offset = at;
			block.Length = static_cast<size_t>(length);
			const uint32_t self = static_cast<uint32_t>(Blocks.size());
			block.Owner = block.Code == data && self != 0 ? Blocks.back().Owner : self;
			if (block.Code == BlendCode('D', 'N', 'A', '1')) table = Blocks.size();
			Blocks.push_back(block);
			at += block.Length;
		}
		if (!ended) {
			failure = "the file ends before its last block";
			return false;
		}
		if (table == SIZE_MAX) {
			failure = "the file carries no structure table";
			return false;
		}

		ByAddress.resize(Blocks.size());
		for (uint32_t index = 0; index < ByAddress.size(); index++)
			ByAddress[index] = index;
		// Stable, so of two blocks at one address the first written answers.
		std::stable_sort(ByAddress.begin(), ByAddress.end(), [this](uint32_t left, uint32_t right) {
			const BlendBlock &a = Blocks[left];
			const BlendBlock &b = Blocks[right];
			return a.Owner != b.Owner ? a.Owner < b.Owner : a.Address < b.Address;
		});
		for (uint32_t index = 0; index < Blocks.size(); index++)
			if (Blocks[index].Owner == index) Named.push_back(index);
		std::stable_sort(Named.begin(), Named.end(), [this](uint32_t left, uint32_t right) {
			return Blocks[left].Address < Blocks[right].Address;
		});
		ListSteps = Blocks.size() * 64 + 1024;
		return ReadTable(Blocks[table], failure);
	}

	bool BlendFile::ReadTable(const BlendBlock &block, std::string &failure) {
		if (block.Length > MAXIMUM_TABLE_BYTES) {
			failure = "the structure table is larger than any Blender writes";
			return false;
		}
		const size_t begin = block.Offset;
		const size_t end = block.Offset + block.Length;
		size_t at = begin;
		bool good = true;

		const auto tag = [&](std::string_view expected) {
			if (end - at < 4 || std::memcmp(Bytes.data() + at, expected.data(), 4) != 0) {
				good = false;
				return;
			}
			at += 4;
		};
		const auto count = [&](size_t bytesEach) -> size_t {
			if (!good || end - at < 4) {
				good = false;
				return 0;
			}
			const uint64_t value = Unsigned(at, 4);
			at += 4;
			if (value > (end - at) / bytesEach) {
				good = false;
				return 0;
			}
			return static_cast<size_t>(value);
		};
		const auto align = [&] { at = std::min(begin + AlignFour(at - begin), end); };
		const auto strings = [&](std::vector<std::string> &out) {
			const size_t total = count(1);
			out.reserve(total);
			for (size_t index = 0; good && index < total; index++) {
				const size_t start = at;
				while (at < end && Bytes[at] != std::byte{0})
					at++;
				if (at >= end || at - start > MAXIMUM_NAME_BYTES) {
					good = false;
					return;
				}
				out.emplace_back(reinterpret_cast<const char *>(Bytes.data() + start), at - start);
				at++;
			}
			align();
		};

		std::vector<std::string> names;
		tag("SDNA");
		if (good) tag("NAME");
		if (good) strings(names);
		if (good) tag("TYPE");
		if (good) strings(Types);
		if (good) tag("TLEN");
		if (good && (end - at) / 2 < Types.size()) good = false;
		if (good) {
			TypeSizes.resize(Types.size());
			for (uint32_t &size : TypeSizes) {
				size = static_cast<uint32_t>(Unsigned(at, 2));
				at += 2;
			}
			align();
			tag("STRC");
		}
		const size_t structures = good ? count(4) : 0;
		Structs.reserve(structures);
		for (size_t index = 0; good && index < structures; index++) {
			if (end - at < 4) {
				good = false;
				break;
			}
			const size_t type = static_cast<size_t>(Unsigned(at, 2));
			const size_t fields = static_cast<size_t>(Unsigned(at + 2, 2));
			at += 4;
			if (type >= Types.size() || (end - at) / 4 < fields) {
				good = false;
				break;
			}
			BlendStruct structure;
			structure.Name = Types[type];
			structure.Size = TypeSizes[type];
			uint64_t offset = 0;
			for (size_t field = 0; field < fields; field++, at += 4) {
				const size_t fieldType = static_cast<size_t>(Unsigned(at, 2));
				const size_t fieldName = static_cast<size_t>(Unsigned(at + 2, 2));
				if (fieldType >= Types.size() || fieldName >= names.size()) {
					good = false;
					break;
				}
				// "*next", "(*func)()", "mat[4][4]", "name[66]".
				const std::string_view declared = names[fieldName];
				BlendField entry;
				entry.Offset = static_cast<uint32_t>(offset);
				entry.Type = static_cast<uint32_t>(fieldType);
				std::string plain;
				uint64_t elements = 1;
				for (size_t letter = 0; letter < declared.size(); letter++) {
					const char value = declared[letter];
					if (value == '*') {
						entry.Pointers++;
					} else if (value == '[') {
						uint64_t extent = 0;
						for (letter++; letter < declared.size() && declared[letter] != ']'; letter++) {
							if (declared[letter] < '0' || declared[letter] > '9' || extent > 0xFFFFFF) {
								good = false;
								break;
							}
							extent = extent * 10 + static_cast<uint64_t>(declared[letter] - '0');
						}
						elements *= extent;
						if (elements > 0xFFFFFF) good = false;
					} else if (value == ')') {
						break;
					} else if (value != '(') {
						plain.push_back(value);
					}
					if (!good) break;
				}
				if (!good) break;
				entry.Count = static_cast<uint32_t>(elements);
				const uint64_t each = entry.Pointers > 0 ? PointerBytes : TypeSizes[fieldType];
				offset += each * elements;
				if (offset > structure.Size) {
					good = false;
					break;
				}
				structure.Fields.emplace(std::move(plain), entry);
			}
			if (!good) break;
			StructByName.emplace(structure.Name, static_cast<uint32_t>(Structs.size()));
			Structs.push_back(std::move(structure));
		}
		if (!good) {
			failure = "the structure table is damaged";
			return false;
		}
		return true;
	}

	double BlendFile::Value(size_t offset, uint32_t type) const {
		const std::string &name = Types[type];
		const size_t width = TypeSizes[type];
		const uint64_t raw = Unsigned(offset, std::min<size_t>(width, 8));
		if (name == "float") {
			const uint32_t bits = static_cast<uint32_t>(raw);
			float value = 0.0f;
			std::memcpy(&value, &bits, 4);
			return value;
		}
		if (name == "double") {
			double value = 0.0;
			std::memcpy(&value, &raw, 8);
			return value;
		}
		if (name == "uchar" || name == "ushort" || name == "ulong" || name == "uint64_t" || name == "uint")
			return static_cast<double>(raw);
		switch (width) {
		case 1:
			return static_cast<int8_t>(raw);
		case 2:
			return static_cast<int16_t>(raw);
		case 4:
			return static_cast<int32_t>(raw);
		case 8:
			return static_cast<double>(static_cast<int64_t>(raw));
		default:
			return 0.0;
		}
	}

	const BlendStruct *BlendFile::Structure(const std::string &name) const {
		const auto found = StructByName.find(name);
		return found == StructByName.end() ? nullptr : &Structs[found->second];
	}

	const BlendBlock *BlendFile::Find(uint32_t owner, uint64_t address) const {
		if (address == 0) return nullptr;
		const auto search = [this, address](uint32_t from) -> const BlendBlock * {
			const auto found = std::lower_bound(
				ByAddress.begin(), ByAddress.end(), address, [this, from](uint32_t index, uint64_t wanted) {
					const BlendBlock &block = Blocks[index];
					return block.Owner != from ? block.Owner < from : block.Address < wanted;
				}
			);
			if (found == ByAddress.end()) return nullptr;
			const BlendBlock &block = Blocks[*found];
			return block.Owner == from && block.Address == address ? &block : nullptr;
		};
		if (const BlendBlock *local = search(owner)) return local;
		const auto other =
			std::lower_bound(Named.begin(), Named.end(), address, [this](uint32_t index, uint64_t wanted) {
				return Blocks[index].Address < wanted;
			});
		return other == Named.end() || Blocks[*other].Address != address ? nullptr : &Blocks[*other];
	}

	BlendView BlendFile::Resolve(uint32_t owner, uint64_t address) const {
		const BlendBlock *block = Find(owner, address);
		if (block == nullptr || block->Struct >= Structs.size()) return {};
		const BlendStruct &type = Structs[block->Struct];
		if (type.Size > block->Length) return {};
		return {*this, block->Owner, type, block->Offset, address};
	}

	std::vector<BlendView> BlendFile::Datablocks(uint32_t code) const {
		std::vector<BlendView> found;
		for (const BlendBlock &block : Blocks)
			if (block.Code == code && block.Struct < Structs.size() &&
				Structs[block.Struct].Size <= block.Length)
				found.emplace_back(*this, block.Owner, Structs[block.Struct], block.Offset, block.Address);
		return found;
	}

	BlendView BlendFile::Element(const BlendBlock &block, const std::string &type, uint64_t index) const {
		const BlendStruct *structure = Structure(type);
		if (structure == nullptr || structure->Size == 0 || index >= block.Length / structure->Size)
			return {};
		const size_t inside = static_cast<size_t>(index) * structure->Size;
		return {*this, block.Owner, *structure, block.Offset + inside, block.Address + inside};
	}

	uint64_t BlendFile::Elements(const BlendBlock &block, const std::string &type) const {
		const BlendStruct *structure = Structure(type);
		return structure == nullptr || structure->Size == 0 ? 0 : block.Length / structure->Size;
	}

	float BlendFile::Real(const BlendBlock &block, uint64_t index) const {
		const uint32_t bits = static_cast<uint32_t>(Word(block, index));
		float value = 0.0f;
		std::memcpy(&value, &bits, 4);
		return value;
	}

	int32_t BlendFile::Word(const BlendBlock &block, uint64_t index) const {
		if (index >= block.Length / 4) return 0;
		return static_cast<int32_t>(Unsigned(block.Offset + static_cast<size_t>(index) * 4, 4));
	}

	uint8_t BlendFile::Byte(const BlendBlock &block, uint64_t index) const {
		return index >= block.Length
				   ? uint8_t{0}
				   : std::to_integer<uint8_t>(Bytes[block.Offset + static_cast<size_t>(index)]);
	}

	uint64_t BlendFile::Address(const BlendBlock &block, uint64_t index) const {
		if (index >= block.Length / PointerBytes) return 0;
		return Unsigned(block.Offset + static_cast<size_t>(index) * PointerBytes, PointerBytes);
	}

	std::string BlendFile::Text(const BlendBlock &block) const {
		const std::string_view all(reinterpret_cast<const char *>(Bytes.data() + block.Offset), block.Length);
		return std::string(all.substr(0, all.find('\0')));
	}

	std::span<const std::byte> BlendFile::Contents(const BlendBlock &block) const {
		return Bytes.subspan(block.Offset, block.Length);
	}

	const BlendField *BlendView::Field(const std::string &name, uint32_t index) const {
		if (File == nullptr) return nullptr;
		const auto found = Type->Fields.find(name);
		return found == Type->Fields.end() || index >= found->second.Count ? nullptr : &found->second;
	}

	bool BlendView::Has(const std::string &field) const {
		return Field(field, 0) != nullptr;
	}

	double BlendView::Number(const std::string &field, double fallback, uint32_t index) const {
		const BlendField *found = Field(field, index);
		if (found == nullptr || found->Pointers != 0) return fallback;
		const double value =
			File->Value(Offset + found->Offset + size_t{index} * File->TypeSizes[found->Type], found->Type);
		return std::isfinite(value) ? value : fallback;
	}

	int64_t BlendView::Integer(const std::string &field, int64_t fallback, uint32_t index) const {
		const double value = Number(field, static_cast<double>(fallback), index);
		// Every count and index this reads is far below 2^53; a value outside
		// it is not a number any caller could use.
		if (!(value > -9.0e15 && value < 9.0e15)) return fallback;
		return static_cast<int64_t>(value);
	}

	std::string BlendView::Text(const std::string &field) const {
		const BlendField *found = Field(field, 0);
		if (found == nullptr || found->Pointers != 0 || File->TypeSizes[found->Type] != 1) return {};
		const std::string_view all(
			reinterpret_cast<const char *>(File->Bytes.data() + Offset + found->Offset), found->Count
		);
		return std::string(all.substr(0, all.find('\0')));
	}

	uint64_t BlendView::Pointer(const std::string &field, uint32_t index) const {
		const BlendField *found = Field(field, index);
		if (found == nullptr || found->Pointers == 0) return 0;
		return File->Unsigned(
			Offset + found->Offset + size_t{index} * File->PointerBytes, File->PointerBytes
		);
	}

	BlendView BlendView::Follow(const std::string &field) const {
		const uint64_t address = Pointer(field);
		return address == 0 ? BlendView{} : File->Resolve(Owner, address);
	}

	BlendView BlendView::Inner(const std::string &field) const {
		const BlendField *found = Field(field, 0);
		if (found == nullptr || found->Pointers != 0) return {};
		const BlendStruct *type = File->Structure(File->Types[found->Type]);
		// Two types may share a name. The one found has to be the one this
		// structure made room for, or the view runs past it.
		if (type == nullptr || type->Size != File->TypeSizes[found->Type]) return {};
		return {*File, Owner, *type, Offset + found->Offset, At + found->Offset};
	}

	std::vector<BlendView> BlendView::List(const std::string &field, const std::string &base) const {
		std::vector<BlendView> out;
		const BlendView list = Inner(field);
		if (!list) return out;
		std::unordered_set<uint64_t> seen;
		for (BlendView item = list.Follow("first");
			 item && File->ListSteps > 0 && seen.insert(item.Address()).second;
			 item = base.empty() || item.Has("next") ? item.Follow("next")
													 : item.Inner(base).Follow("next")) {
			File->ListSteps--;
			out.push_back(item);
		}
		return out;
	}

	const BlendBlock *BlendView::Block(const std::string &field) const {
		const uint64_t address = Pointer(field);
		return address == 0 ? nullptr : File->Find(Owner, address);
	}
}
