#include "Answer.hpp"

#include <algorithm>
#include <charconv>
#include <optional>
#include <utility>

namespace engine::net::fetch {
	namespace {
		// Interim answers before the real one. One `100` is usual.
		constexpr size_t MAXIMUM_INTERIM = 8;

		// A chunk's size line, extensions included.
		constexpr size_t MAXIMUM_CHUNK_LINE_BYTES = 1024;

		// Chunk framing allowed for each byte of body, beyond a fixed start. A
		// server that sends one byte a chunk spends five.
		constexpr size_t FRAMING_PER_BYTE = 8;
		constexpr size_t FREE_FRAMING_BYTES = 64u * 1024u;

		bool IsDigit(char value) {
			return value >= '0' && value <= '9';
		}

		std::string_view Trimmed(std::string_view text) {
			const size_t first = text.find_first_not_of(" \t");
			if (first == std::string_view::npos) {
				return {};
			}
			return text.substr(first, text.find_last_not_of(" \t") - first + 1);
		}

		std::string LowerCase(std::string_view text) {
			std::string lowered(text);
			for (char &value : lowered) {
				value = value >= 'A' && value <= 'Z' ? static_cast<char>(value - 'A' + 'a') : value;
			}
			return lowered;
		}

		// A whole number in the given base, with no sign, space or prefix.
		std::optional<uint64_t> ReadNumber(std::string_view text, int base) {
			uint64_t value = 0;
			const auto [end, failure] = std::from_chars(text.data(), text.data() + text.size(), value, base);
			if (text.empty() || failure != std::errc() || end != text.data() + text.size()) {
				return std::nullopt;
			}
			return value;
		}
	}

	bool IsFieldName(std::string_view name) {
		constexpr std::string_view MARKS = "!#$%&'*+-.^_`|~";
		return !name.empty() && std::ranges::all_of(name, [&](char c) {
			return IsDigit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
				   MARKS.find(c) != std::string_view::npos;
		});
	}

	bool IsFieldValue(std::string_view value) {
		return std::ranges::all_of(value, [](char c) {
			const auto byte = static_cast<unsigned char>(c);
			return byte == '\t' || (byte >= 0x20 && byte != 0x7F);
		});
	}

	void AnswerReader::Fail(std::string why) {
		At = Stage::Failed;
		Failure = std::move(why);
	}

	bool AnswerReader::TakeLine(std::span<const std::byte> &bytes) {
		while (!bytes.empty()) {
			const char next = static_cast<char>(bytes.front());
			bytes = bytes.subspan(1);
			const bool isChunk = At == Stage::ChunkSize || At == Stage::ChunkEnd;
			(isChunk ? Framing : HeaderBytes)++;
			if (HeaderBytes > Limits.HeaderBytes || (isChunk && Line.size() > MAXIMUM_CHUNK_LINE_BYTES)) {
				Fail("the answer's header is too large");
				return false;
			}
			if (Framing > FREE_FRAMING_BYTES + Got.Body.size() * FRAMING_PER_BYTE) {
				Fail("the answer has more chunk framing than body");
				return false;
			}
			if (next == '\n') {
				if (!Line.ends_with('\r')) {
					Fail("a line of the answer does not end in CR LF");
					return false;
				}
				Line.pop_back();
				if (!IsFieldValue(Line)) {
					Fail("the answer's header has a control character");
					return false;
				}
				return true;
			}
			Line += next;
		}
		return false;
	}

	void AnswerReader::ReadStatus() {
		// `HTTP/1.1 200 OK`. The words may be missing, and the space with them.
		const std::string_view line = Line;
		const bool isKnown = line.starts_with("HTTP/1.1 ") || line.starts_with("HTTP/1.0 ");
		if (!isKnown || line.size() < 12 || !std::all_of(line.begin() + 9, line.begin() + 12, IsDigit) ||
			line[9] == '0' || (line.size() > 12 && line[12] != ' ')) {
			Fail("the server did not answer with HTTP/1.1");
			return;
		}
		IsOldVersion = line[7] == '0';
		Got.Status = (line[9] - '0') * 100 + (line[10] - '0') * 10 + (line[11] - '0');
		Got.Reason = line.size() > 13 ? line.substr(13) : std::string_view();
		At = Stage::Fields;
	}

	void AnswerReader::ReadField(bool isTrailer) {
		const std::string_view line = Line;
		if (line.empty()) {
			if (isTrailer) {
				At = Stage::Done;
			} else {
				HeadDone();
			}
			return;
		}
		if (++HeaderCount > Limits.HeaderCount) {
			Fail("the answer has too many header fields");
			return;
		}
		// A line that begins with a space continues the last one in the old
		// syntax. The name check refuses it.
		const size_t colon = line.find(':');
		if (colon == std::string_view::npos || !IsFieldName(line.substr(0, colon))) {
			Fail("the answer has a malformed header field");
			return;
		}
		// What a trailer says came too late to be believed, so it is dropped.
		if (!isTrailer) {
			Got.Headers.push_back(
				{LowerCase(line.substr(0, colon)), std::string(Trimmed(line.substr(colon + 1)))}
			);
		}
	}

	void AnswerReader::HeadDone() {
		if (Got.Status == 101) {
			Fail("the server switched protocols, which nobody asked for");
			return;
		}
		if (Got.Status < 200) {
			if (++Interim > MAXIMUM_INTERIM) {
				Fail("the server sent interim answers and no real one");
				return;
			}
			Got = {};
			At = Stage::Status;
			return;
		}

		const http::Header *length = nullptr;
		const http::Header *coding = nullptr;
		for (const http::Header &header : Got.Headers) {
			const http::Header **found = header.Name == "content-length"	  ? &length
										 : header.Name == "transfer-encoding" ? &coding
																			  : nullptr;
			if (found == nullptr) {
				continue;
			}
			// Two equal ones are refused too: whoever sent both is not the server
			// the first one came from.
			if (*found != nullptr) {
				Fail("the answer gives its length twice");
				return;
			}
			*found = &header;
		}
		if (coding != nullptr &&
			(length != nullptr || IsOldVersion || LowerCase(coding->Value) != "chunked")) {
			Fail("the answer's length and its transfer coding disagree");
			return;
		}
		std::optional<uint64_t> bytes;
		if (length != nullptr) {
			// Read with a sign refused, so `+5` and `-1` are not numbers here.
			bytes = ReadNumber(length->Value, 10);
			if (!bytes) {
				Fail("the answer's length is not a number");
				return;
			}
		}

		if (IsHead || Got.Status == 204 || Got.Status == 304) {
			At = Stage::Done;
		} else if (coding != nullptr) {
			At = Stage::ChunkSize;
		} else if (!bytes) {
			At = Stage::UntilClose;
		} else if (*bytes > Limits.BodyBytes) {
			Fail("the answer is too large");
		} else {
			Left = *bytes;
			At = Left == 0 ? Stage::Done : Stage::Sized;
		}
	}

	void AnswerReader::ReadChunkSize() {
		// An extension means nothing to anybody and may be there.
		const std::string_view line = Line;
		const std::string_view digits = Trimmed(line.substr(0, std::min(line.find(';'), line.size())));
		const std::optional<uint64_t> bytes = ReadNumber(digits, 16);
		if (!bytes || line.starts_with(' ') || line.starts_with('\t')) {
			Fail("the answer has a malformed chunk");
			return;
		}
		if (*bytes > Limits.BodyBytes - Got.Body.size()) {
			Fail("the answer is too large");
			return;
		}
		Left = *bytes;
		At = Left == 0 ? Stage::Trailer : Stage::ChunkBody;
	}

	void AnswerReader::Keep(std::span<const std::byte> &bytes) {
		const size_t kept = static_cast<size_t>(std::min<uint64_t>(Left, bytes.size()));
		Got.Body.insert(Got.Body.end(), bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(kept));
		bytes = bytes.subspan(kept);
		Left -= kept;
	}

	AnswerReader::State AnswerReader::Read(std::span<const std::byte> bytes) {
		while (At != Stage::Done && At != Stage::Failed && !bytes.empty()) {
			switch (At) {
			case Stage::Sized:
				Keep(bytes);
				At = Left == 0 ? Stage::Done : Stage::Sized;
				continue;
			case Stage::ChunkBody:
				Keep(bytes);
				At = Left == 0 ? Stage::ChunkEnd : Stage::ChunkBody;
				continue;
			case Stage::UntilClose:
				if (bytes.size() > Limits.BodyBytes - Got.Body.size()) {
					Fail("the answer is too large");
					continue;
				}
				Left = bytes.size();
				Keep(bytes);
				continue;
			default:
				break;
			}

			if (!TakeLine(bytes)) {
				continue;
			}
			switch (At) {
			case Stage::Status:
				ReadStatus();
				break;
			case Stage::Fields:
				ReadField(false);
				break;
			case Stage::ChunkSize:
				ReadChunkSize();
				break;
			case Stage::ChunkEnd:
				if (Line.empty()) {
					At = Stage::ChunkSize;
				} else {
					Fail("the answer has a malformed chunk");
				}
				break;
			case Stage::Trailer:
				ReadField(true);
				break;
			default:
				break;
			}
			Line.clear();
		}
		return At == Stage::Done ? State::Done : At == Stage::Failed ? State::Failed : State::NeedMore;
	}

	AnswerReader::State AnswerReader::End(bool isWhole) {
		switch (At) {
		case Stage::Done:
			return State::Done;
		case Stage::Failed:
			return State::Failed;
		case Stage::UntilClose:
			if (isWhole) {
				At = Stage::Done;
				return State::Done;
			}
			Fail("the answer gives no length and the connection ended, so it may have been cut short");
			return State::Failed;
		default:
			Fail(
				HeaderBytes == 0 ? "the server hung up without an answer"
								 : "the server hung up in the middle of its answer"
			);
			return State::Failed;
		}
	}
}
