#include "Http3.hpp"

#include <algorithm>
#include <array>

namespace engine::net::webtransport {
	namespace {
		constexpr uint64_t CONTROL_STREAM = 0x00;
		constexpr uint64_t HEADERS_FRAME = 0x01;
		constexpr uint64_t SETTINGS_FRAME = 0x04;

		// Settings. The two WebTransport ones are draft 2's and draft 7's, which are what browsers ask
		// for. A later draft wants RESET_STREAM_AT, which this transport does not have.
		//@{
		constexpr uint64_t ENABLE_CONNECT_PROTOCOL = 0x08;
		constexpr uint64_t H3_DATAGRAM = 0x33;
		constexpr uint64_t ENABLE_WEBTRANSPORT = 0x2b603742;
		constexpr uint64_t WEBTRANSPORT_MAX_SESSIONS = 0xc671706a;
		//@}

		// The rows of QPACK's static table that say something here, RFC 9204 appendix A.
		//@{
		constexpr uint64_t STATIC_ROWS = 99;
		constexpr uint64_t AUTHORITY = 0;
		constexpr uint64_t PATH_ROOT = 1;
		constexpr uint64_t FIRST_METHOD = 15;
		constexpr uint64_t LAST_METHOD = 21;
		constexpr uint64_t SCHEME_HTTP = 22;
		constexpr uint64_t SCHEME_HTTPS = 23;
		constexpr uint64_t ORIGIN = 90;
		//@}

		// How many bits the Huffman code of each byte has, RFC 7541 appendix B. The code is a canonical
		// one, so the lengths are all of it. The last row is the end mark, which no string may hold.
		constexpr std::array<uint8_t, 257> CODE_BITS{
			13, 23, 28, 28, 28, 28, 28, 28, 28, 24, 30, 28, 28, 30, 28, 28, 28, 28, 28, 28, 28, 28, 30, 28,
			28, 28, 28, 28, 28, 28, 28, 28, 6,	10, 10, 12, 13, 6,	8,	11, 10, 10, 8,	11, 8,	6,	6,	6,
			5,	5,	5,	6,	6,	6,	6,	6,	6,	6,	7,	8,	15, 6,	12, 10, 13, 6,	7,	7,	7,	7,	7,	7,
			7,	7,	7,	7,	7,	7,	7,	7,	7,	7,	7,	7,	7,	7,	7,	7,	8,	7,	8,	13, 19, 13, 14, 6,
			15, 5,	6,	5,	6,	5,	6,	6,	6,	5,	7,	7,	6,	6,	6,	5,	6,	7,	6,	5,	5,	6,	7,	7,
			7,	7,	7,	15, 11, 14, 13, 28, 20, 22, 20, 20, 22, 22, 22, 23, 22, 23, 23, 23, 23, 23, 24, 23,
			24, 24, 22, 23, 24, 23, 23, 23, 23, 21, 22, 23, 22, 23, 23, 24, 22, 21, 20, 22, 22, 23, 23, 21,
			23, 22, 22, 24, 21, 22, 23, 23, 21, 21, 22, 21, 23, 22, 23, 23, 20, 22, 22, 22, 23, 22, 22, 23,
			26, 26, 20, 19, 22, 23, 22, 25, 26, 26, 26, 27, 27, 26, 24, 25, 19, 21, 26, 27, 27, 26, 27, 24,
			21, 21, 26, 26, 28, 27, 27, 27, 20, 24, 20, 21, 22, 21, 21, 23, 22, 22, 25, 25, 24, 24, 26, 23,
			26, 27, 26, 26, 27, 27, 27, 27, 27, 28, 27, 27, 27, 27, 27, 26, 30
		};
		constexpr uint32_t LONGEST_CODE = 30;
		constexpr uint32_t END_MARK = 256;

		// The code sorted by length: for each length the first code of it, how many there are, and where
		// their bytes start in `Symbols`.
		struct HuffmanTable {
			std::array<uint32_t, LONGEST_CODE + 1> First{};
			std::array<uint32_t, LONGEST_CODE + 1> Count{};
			std::array<uint32_t, LONGEST_CODE + 1> Start{};
			std::array<uint16_t, 257> Symbols{};
		};

		constexpr HuffmanTable SortCodes() {
			HuffmanTable table;
			for (const uint8_t bits : CODE_BITS)
				table.Count[bits]++;
			uint32_t code = 0;
			uint32_t start = 0;
			for (uint32_t bits = 1; bits <= LONGEST_CODE; bits++) {
				code <<= 1;
				table.First[bits] = code;
				table.Start[bits] = start;
				uint32_t at = start;
				for (uint32_t symbol = 0; symbol < CODE_BITS.size(); symbol++)
					if (CODE_BITS[symbol] == bits) table.Symbols[at++] = static_cast<uint16_t>(symbol);
				code += table.Count[bits];
				start += table.Count[bits];
			}
			return table;
		}
		constexpr HuffmanTable HUFFMAN = SortCodes();

		std::optional<std::string> ReadHuffman(std::span<const std::byte> bytes) {
			std::string text;
			uint32_t code = 0;
			uint32_t bits = 0;
			for (const std::byte value : bytes) {
				for (int shift = 7; shift >= 0; shift--) {
					code = code << 1 | (std::to_integer<uint32_t>(value) >> shift & 1u);
					bits++;
					if (bits > LONGEST_CODE) return std::nullopt;
					const uint32_t index = code - HUFFMAN.First[bits];
					if (code < HUFFMAN.First[bits] || index >= HUFFMAN.Count[bits]) continue;
					const uint16_t symbol = HUFFMAN.Symbols[HUFFMAN.Start[bits] + index];
					if (symbol == END_MARK) return std::nullopt;
					text.push_back(static_cast<char>(symbol));
					code = 0;
					bits = 0;
				}
			}
			// What fills the last byte is the front of the end mark, which is all ones.
			if (bits > 7 || code != (1u << bits) - 1) return std::nullopt;
			return text;
		}

		// Reads a field section front to back. Once `Broken`, what it returns means nothing.
		struct FieldReader {
			std::span<const std::byte> Bytes;
			bool Broken = false;

			uint8_t Next() {
				if (Broken || Bytes.empty()) {
					Broken = true;
					return 0;
				}
				const auto value = std::to_integer<uint8_t>(Bytes.front());
				Bytes = Bytes.subspan(1);
				return value;
			}

			// An integer that starts in the low `bits` bits of `first`, RFC 7541 section 5.1.
			uint64_t Number(uint8_t first, uint32_t bits) {
				const uint64_t most = (1u << bits) - 1;
				uint64_t value = first & most;
				if (value < most) return value;
				for (uint32_t shift = 0; shift <= 21; shift += 7) {
					const uint8_t next = Next();
					value += uint64_t(next & 0x7fu) << shift;
					if ((next & 0x80u) == 0) return value;
				}
				Broken = true;
				return 0;
			}

			// A string whose length starts in the low `bits` bits of `first`, with the bit above them
			// saying whether it is Huffman coded.
			std::string Text(uint8_t first, uint32_t bits) {
				const uint64_t size = Number(first, bits);
				if (Broken || size > Bytes.size()) {
					Broken = true;
					return {};
				}
				const std::span<const std::byte> raw = Bytes.first(size_t(size));
				Bytes = Bytes.subspan(size_t(size));
				if ((first >> bits & 1u) == 0)
					return {reinterpret_cast<const char *>(raw.data()), raw.size()};
				std::optional<std::string> text = ReadHuffman(raw);
				Broken = !text.has_value();
				return std::move(text).value_or("");
			}
		};

		// The name of a row of the static table, or nothing for one no session is judged by.
		std::string_view NameOf(uint64_t row) {
			if (row == AUTHORITY) return ":authority";
			if (row == PATH_ROOT) return ":path";
			if (row >= FIRST_METHOD && row <= LAST_METHOD) return ":method";
			if (row == SCHEME_HTTP || row == SCHEME_HTTPS) return ":scheme";
			if (row == ORIGIN) return "origin";
			return {};
		}

		// The value of a row of the static table. A method other than CONNECT is only that.
		std::string_view ValueOf(uint64_t row) {
			if (row == PATH_ROOT) return "/";
			if (row == FIRST_METHOD) return "CONNECT";
			if (row > FIRST_METHOD && row <= LAST_METHOD) return "another";
			if (row == SCHEME_HTTP) return "http";
			if (row == SCHEME_HTTPS) return "https";
			return {};
		}

		std::string *FieldOf(Request &request, std::string_view name) {
			if (name == ":method") return &request.Method;
			if (name == ":protocol") return &request.Protocol;
			if (name == ":scheme") return &request.Scheme;
			if (name == ":authority") return &request.Authority;
			if (name == ":path") return &request.Path;
			if (name == "origin") return &request.Origin;
			return nullptr;
		}

		std::vector<std::byte> Frame(uint64_t type, std::span<const std::byte> payload) {
			std::vector<std::byte> frame;
			PutNumber(frame, type);
			PutNumber(frame, payload.size());
			frame.insert(frame.end(), payload.begin(), payload.end());
			return frame;
		}
	}

	std::optional<uint64_t> TakeNumber(std::span<const std::byte> &bytes) {
		if (bytes.empty()) return std::nullopt;
		const auto first = std::to_integer<uint8_t>(bytes.front());
		const size_t size = size_t(1) << (first >> 6);
		if (bytes.size() < size) return std::nullopt;
		uint64_t value = first & 0x3fu;
		for (size_t index = 1; index < size; index++)
			value = value << 8 | std::to_integer<uint64_t>(bytes[index]);
		bytes = bytes.subspan(size);
		return value;
	}

	void PutNumber(std::vector<std::byte> &out, uint64_t value) {
		const uint32_t power = value < 1u << 6 ? 0 : value < 1u << 14 ? 1 : value < 1u << 30 ? 2 : 3;
		const uint32_t size = 1u << power;
		for (uint32_t index = 0; index < size; index++) {
			const auto part = static_cast<uint8_t>(value >> 8 * (size - 1 - index));
			out.push_back(static_cast<std::byte>(index == 0 ? part | power << 6 : part));
		}
	}

	std::vector<std::byte> ServerSettings() {
		std::vector<std::byte> settings;
		for (const uint64_t setting :
			 {ENABLE_CONNECT_PROTOCOL, H3_DATAGRAM, ENABLE_WEBTRANSPORT, WEBTRANSPORT_MAX_SESSIONS}) {
			PutNumber(settings, setting);
			PutNumber(settings, 1);
		}
		std::vector<std::byte> stream;
		PutNumber(stream, CONTROL_STREAM);
		const std::vector<std::byte> frame = Frame(SETTINGS_FRAME, settings);
		stream.insert(stream.end(), frame.begin(), frame.end());
		return stream;
	}

	std::vector<std::byte> Answer(bool accepted) {
		// No table is used, then `:status 200` or `:status 403` by its row in the static one: 25 fits
		// the first byte, and 68 is 63 and 5 more.
		constexpr std::array<std::byte, 3> OPENED{std::byte{0}, std::byte{0}, std::byte{0xc0 | 25}};
		constexpr std::array<std::byte, 4> FORBIDDEN{
			std::byte{0}, std::byte{0}, std::byte{0xff}, std::byte{68 - 63}
		};
		return accepted ? Frame(HEADERS_FRAME, OPENED) : Frame(HEADERS_FRAME, FORBIDDEN);
	}

	std::optional<Request> ReadFields(std::span<const std::byte> block) {
		FieldReader reader{block};
		// How much of a dynamic table the block needs, which is none, and then where it counts from.
		if (reader.Number(reader.Next(), 8) != 0) return std::nullopt;
		reader.Number(reader.Next(), 7);

		Request request;
		while (!reader.Broken && !reader.Bytes.empty()) {
			const uint8_t first = reader.Next();
			std::string name;
			std::string value;
			if ((first & 0x80u) != 0) {
				// A whole row of a table, and bit 6 says that it is the static one.
				const uint64_t row = reader.Number(first, 6);
				if ((first & 0x40u) == 0 || row >= STATIC_ROWS) return std::nullopt;
				name = NameOf(row);
				value = ValueOf(row);
			} else if ((first & 0x40u) != 0) {
				// The name of a row, and bit 4 says that it is of the static table.
				const uint64_t row = reader.Number(first, 4);
				if ((first & 0x10u) == 0 || row >= STATIC_ROWS) return std::nullopt;
				name = NameOf(row);
				value = reader.Text(reader.Next(), 7);
			} else if ((first & 0x20u) != 0) {
				name = reader.Text(first, 3);
				value = reader.Text(reader.Next(), 7);
			} else {
				// Rows the page added to the dynamic table later.
				return std::nullopt;
			}
			if (reader.Broken) return std::nullopt;
			std::string *const field = FieldOf(request, name);
			if (field == nullptr) continue;
			if (!field->empty()) return std::nullopt;
			*field = std::move(value);
		}
		if (reader.Broken) return std::nullopt;
		return request;
	}

	std::vector<std::byte> WriteRequest(const Request &request) {
		std::vector<std::byte> block(2);
		const auto number = [&block](uint8_t flags, uint32_t bits, size_t value) {
			const size_t most = (size_t(1) << bits) - 1;
			block.push_back(static_cast<std::byte>(flags | std::min(value, most)));
			if (value < most) return;
			for (value -= most; value >= 0x80; value >>= 7)
				block.push_back(static_cast<std::byte>(0x80u | (value & 0x7fu)));
			block.push_back(static_cast<std::byte>(value));
		};
		const auto text = [&](uint8_t flags, uint32_t bits, std::string_view word) {
			number(flags, bits, word.size());
			const auto bytes = std::as_bytes(std::span(word));
			block.insert(block.end(), bytes.begin(), bytes.end());
		};
		const std::array<std::pair<std::string_view, std::string_view>, 6> fields{{
			{":method", request.Method},
			{":protocol", request.Protocol},
			{":scheme", request.Scheme},
			{":authority", request.Authority},
			{":path", request.Path},
			{"origin", request.Origin},
		}};
		for (const auto &[name, value] : fields) {
			if (value.empty()) continue;
			text(0x20, 3, name);
			text(0, 7, value);
		}
		return Frame(HEADERS_FRAME, block);
	}

	RequestReader::State RequestReader::Read(std::span<const std::byte> bytes) {
		if (Now != State::NeedMore) return Now;
		// The header block may still be in the part that fits.
		bytes = bytes.first(std::min(bytes.size(), MAXIMUM_REQUEST_BYTES - Seen));
		Seen += bytes.size();
		Held.insert(Held.end(), bytes.begin(), bytes.end());

		std::span<const std::byte> rest(Held);
		while (true) {
			std::span<const std::byte> frame = rest;
			const std::optional<uint64_t> type = TakeNumber(frame);
			const std::optional<uint64_t> size = type.has_value() ? TakeNumber(frame) : std::nullopt;
			if (!size.has_value() || *size > frame.size()) break;
			if (*type == HEADERS_FRAME) {
				std::optional<Request> request = ReadFields(frame.first(size_t(*size)));
				Now = request.has_value() ? State::Ready : State::Broken;
				if (request.has_value()) Fields = std::move(*request);
				Held = {};
				return Now;
			}
			// A frame of a kind made up to see that it is skipped. The kinds that mean something may
			// not come before the header block.
			if (*type <= 0x0d) {
				Now = State::Broken;
				Held = {};
				return Now;
			}
			rest = frame.subspan(size_t(*size));
		}
		if (Seen == MAXIMUM_REQUEST_BYTES) {
			Now = State::Broken;
			Held = {};
			return Now;
		}
		Held.erase(Held.begin(), Held.end() - ptrdiff_t(rest.size()));
		return Now;
	}

	bool Admits(std::span<const std::string> origins, std::string_view origin) {
		const auto lower = [](char letter) {
			return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter - 'A' + 'a') : letter;
		};
		return origin.empty() || std::ranges::any_of(origins, [&](std::string_view allowed) {
				   return allowed == "*" || std::ranges::equal(allowed, origin, {}, lower, lower);
			   });
	}
}
