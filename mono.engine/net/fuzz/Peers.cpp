// What a stranger's server or client may send to a script's connection: WebSocket
// frames, both halves of the upgrade, and HTTP answers. Also the request a page opens
// a WebTransport session with. Whatever arrives, it reads
// the same however the network cut it, stays inside its limits, and gives a script
// no byte that a line of the protocol cannot hold.

#include "../src/Dial.hpp"
#include "../src/fetch/Answer.hpp"
#include "../src/websocket/Frame.hpp"
#include "../src/websocket/Handshake.hpp"
#include "../src/webtransport/Http3.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {
	using namespace engine::net;
	using Bytes = std::span<const std::byte>;

	constexpr size_t MAXIMUM_MESSAGE_BYTES = 1000;
	constexpr size_t MAXIMUM_HANDSHAKE_BYTES = 2048;
	constexpr fetch::AnswerLimits ANSWER{.HeaderBytes = 1024, .HeaderCount = 16, .BodyBytes = 1000};
	constexpr std::string_view KEY = "dGhlIHNhbXBsZSBub25jZQ==";

	// The first byte of an input says who reads the rest, and the second how it is
	// cut.
	enum class Reader : uint8_t {
		ServerFrames,
		ClientFrames,
		Request,
		Response,
		Answer,
		HeadAnswer,
		PageRequest,
		Count
	};

	void Require(bool condition, const char *what) {
		if (condition) {
			return;
		}
		std::fprintf(stderr, "not so: %s\n", what);
		std::abort();
	}

	// Calls `take` with the input in pieces, or whole when `cut` is zero. It says
	// whether it wants more.
	template <class Take> void Feed(Bytes input, uint8_t cut, Take &&take) {
		size_t size = cut == 0 ? input.size() : cut;
		while (!input.empty()) {
			const Bytes piece = input.first(std::min(size, input.size()));
			input = input.subspan(piece.size());
			if (!take(piece)) {
				return;
			}
			size = cut == 0 ? size : 1 + (size * 7 + 3) % (size_t(cut) * 2);
		}
	}

	void Say(std::string &heard, std::string_view text) {
		heard += std::to_string(text.size()) + ":";
		heard += text;
	}

	std::string ReadFrames(websocket::Role role, Bytes input, uint8_t cut) {
		using Kind = websocket::Incoming::Kind;
		websocket::FrameReader reader(role, MAXIMUM_MESSAGE_BYTES);
		std::string heard;
		Feed(input, cut, [&](Bytes piece) {
			while (true) {
				const websocket::Incoming incoming = reader.Read(piece);
				if (incoming.What == Kind::NeedMore) {
					Require(piece.empty(), "a reader that wants more has read everything");
					return true;
				}
				const std::string_view payload(
					reinterpret_cast<const char *>(incoming.Payload.data()), incoming.Payload.size()
				);
				const bool isMessage = incoming.What == Kind::Text || incoming.What == Kind::Binary;
				Require(
					payload.size() <= (isMessage ? MAXIMUM_MESSAGE_BYTES : 125), "a payload has its limit"
				);
				Require(incoming.What != Kind::Text || websocket::IsUtf8(incoming.Payload), "text is UTF-8");
				heard += static_cast<char>('a' + static_cast<int>(incoming.What));
				heard += std::to_string(incoming.Code);
				Say(heard, incoming.What == Kind::Close ? incoming.Reason : payload);
				if (incoming.What == Kind::Failed) {
					Require(reader.Read(piece).What == Kind::Failed, "a broken stream stays broken");
					return false;
				}
			}
		});
		return heard;
	}

	std::string ReadAnswer(bool isHead, Bytes input, uint8_t cut) {
		fetch::AnswerReader reader(ANSWER, isHead);
		auto state = fetch::AnswerReader::State::NeedMore;
		Feed(input, cut, [&](Bytes piece) {
			state = reader.Read(piece);
			Require(reader.BodyBytes() <= ANSWER.BodyBytes, "a body has its limit");
			return state == fetch::AnswerReader::State::NeedMore;
		});
		if (state == fetch::AnswerReader::State::NeedMore) {
			state = reader.End(true);
		}
		if (state == fetch::AnswerReader::State::Failed) {
			return "failed " + reader.Error();
		}
		const fetch::Answer answer = reader.Take();
		Require(answer.Status >= 200 && answer.Status <= 999, "a status is a final one");
		Require(answer.Headers.size() <= ANSWER.HeaderCount, "the fields have their limit");
		Require(fetch::IsFieldValue(answer.Reason), "the reason is one line");
		std::string heard = std::to_string(answer.Status);
		Say(heard, answer.Reason);
		for (const http::Header &field : answer.Headers) {
			Require(
				fetch::IsFieldName(field.Name) && fetch::IsFieldValue(field.Value), "a field is one line"
			);
			Say(heard, field.Name);
			Say(heard, field.Value);
		}
		Say(heard, {reinterpret_cast<const char *>(answer.Body.data()), answer.Body.size()});
		return heard;
	}

	std::string ReadPageRequest(Bytes input, uint8_t cut) {
		using State = webtransport::RequestReader::State;
		webtransport::RequestReader reader;
		auto state = State::NeedMore;
		Feed(input, cut, [&](Bytes piece) {
			state = reader.Read(piece);
			return state == State::NeedMore;
		});
		if (state != State::Ready) {
			return state == State::Broken ? "broken" : "more";
		}
		const webtransport::Request &request = reader.Taken();
		std::string heard;
		for (const std::string *const field :
			 {&request.Method,
			  &request.Protocol,
			  &request.Scheme,
			  &request.Authority,
			  &request.Path,
			  &request.Origin}) {
			// The shortest Huffman code has five bits.
			Require(
				field->size() <= webtransport::MAXIMUM_REQUEST_BYTES * 8 / 5, "a field fits in its request"
			);
			Say(heard, *field);
		}
		return heard;
	}

	void CheckUpgrade(bool isRequest, Bytes input) {
		using Kind = websocket::HandshakeResult::Kind;
		const std::array<std::string, 1> origins{"https://game.example"};
		const websocket::HandshakeResult result =
			isRequest ? websocket::ReadUpgradeRequest(input, MAXIMUM_HANDSHAKE_BYTES, origins)
					  : websocket::ReadUpgradeResponse(input, MAXIMUM_HANDSHAKE_BYTES, KEY);
		Require(result.Consumed <= input.size(), "an upgrade ends inside its input");
		Require(
			result.What != Kind::NeedMore || input.size() <= MAXIMUM_HANDSHAKE_BYTES,
			"an upgrade has its limit"
		);
		// The reply is one header block, whatever was in the request.
		const size_t end = result.Reply.find("\r\n\r\n");
		Require(result.Reply.empty() || end + 4 == result.Reply.size(), "a reply ends once");
		if (result.What != Kind::Accepted) {
			return;
		}
		Require(!isRequest || IsTarget(result.Info.Target), "a target is one a request may carry");
		// Bytes behind the upgrade are frames and change nothing in it.
		const Bytes head = input.first(result.Consumed);
		const websocket::HandshakeResult again =
			isRequest ? websocket::ReadUpgradeRequest(head, MAXIMUM_HANDSHAKE_BYTES, origins)
					  : websocket::ReadUpgradeResponse(head, MAXIMUM_HANDSHAKE_BYTES, KEY);
		Require(again.What == Kind::Accepted && again.Consumed == head.size(), "an upgrade is whole");
	}

	void WriteSeeds(const std::filesystem::path &directory) {
		std::filesystem::create_directories(directory);
		int count = 0;
		const auto write = [&](Reader reader, std::string_view bytes) {
			for (const char cut : {'\0', '\5'}) {
				std::ofstream file(directory / std::to_string(count++), std::ios::binary);
				file << static_cast<char>(reader) << cut << bytes;
				file.close();
				Require(file.good(), "a seed is written");
			}
		};
		constexpr std::array<std::byte, 4> MASK{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
		for (const bool isServer : {true, false}) {
			const auto writer = isServer ? websocket::Role::Client : websocket::Role::Server;
			std::string stream;
			const auto add = [&](websocket::Opcode opcode, std::string_view payload) {
				const auto frame = EncodeFrame(writer, opcode, std::as_bytes(std::span(payload)), MASK);
				stream.append(reinterpret_cast<const char *>(frame.data()), frame.size());
			};
			add(websocket::Opcode::Text, "hello \xC3\xA9");
			add(websocket::Opcode::Ping, "p");
			add(websocket::Opcode::Binary, std::string(300, 'b'));
			add(websocket::Opcode::Close, std::string_view("\x03\xE8 bye", 6));
			write(isServer ? Reader::ServerFrames : Reader::ClientFrames, stream);
		}
		const std::string request = websocket::WriteUpgradeRequest("server.example", "/chat?a=1", KEY);
		write(Reader::Request, request);
		write(
			Reader::Request, request.substr(0, request.size() - 2) + "Origin: https://game.example\r\n\r\n"
		);
		write(
			Reader::Response,
			"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
			"Sec-WebSocket-Accept: " +
				websocket::AcceptKey(KEY) + "\r\n\r\n"
		);
		const std::vector<std::byte> page = webtransport::WriteRequest(
			{"CONNECT", "webtransport", "https", "server.example", "/", "https://game.example"}
		);
		write(Reader::PageRequest, {reinterpret_cast<const char *>(page.data()), page.size()});
		// Rows of the static table and a Huffman coded origin, as a browser writes them.
		write(
			Reader::PageRequest,
			std::string_view(
				"\x01\x23\0\0\xCF\xD7\xC1\x5F\x4B\x9B\x9D\x29\xAD\x17\x18\x62\xBA\x07\xE9\x72"
				"\xF9\x1D\x35\xD0\x55\xC8\x7A\x6E\x3C\xD3\x4C\xB1\x08\xFF\xFB\xFF\x3F",
				37
			)
		);
		for (const Reader reader : {Reader::Answer, Reader::HeadAnswer}) {
			write(reader, "HTTP/1.1 200 OK\r\nSet-Cookie: a=b\r\nContent-Length: 5\r\n\r\nhello");
			write(
				reader,
				"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5;x=y\r\nhello\r\n0\r\nT: 1\r\n\r\n"
			);
			write(reader, "HTTP/1.1 103 Early Hints\r\nA: b\r\n\r\nHTTP/1.0 404 \r\n\r\nto the end");
		}
	}
}

extern "C" int LLVMFuzzerInitialize(int *count, char ***arguments) {
	if (*count != 3 || std::string_view((*arguments)[1]) != "--write-seeds") {
		return 0;
	}
	WriteSeeds((*arguments)[2]);
	std::exit(0);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	if (size < 2) {
		return 0;
	}
	const Bytes input = std::as_bytes(std::span(data, size)).subspan(2);
	const uint8_t cut = data[1];
	const auto reader = static_cast<Reader>(data[0] % static_cast<uint8_t>(Reader::Count));
	switch (reader) {
	case Reader::ServerFrames:
	case Reader::ClientFrames: {
		const auto role = reader == Reader::ServerFrames ? websocket::Role::Server : websocket::Role::Client;
		Require(ReadFrames(role, input, cut) == ReadFrames(role, input, 0), "frames read the same when cut");
		break;
	}
	case Reader::Request:
	case Reader::Response:
		CheckUpgrade(reader == Reader::Request, input);
		break;
	case Reader::Answer:
	case Reader::HeadAnswer: {
		const bool isHead = reader == Reader::HeadAnswer;
		Require(
			ReadAnswer(isHead, input, cut) == ReadAnswer(isHead, input, 0), "answers read the same when cut"
		);
		break;
	}
	case Reader::PageRequest:
		Require(
			ReadPageRequest(input, cut) == ReadPageRequest(input, 0), "a request reads the same when cut"
		);
		break;
	case Reader::Count:
		break;
	}
	return 0;
}
