// The WebSocket wire format over plain bytes: frames, and the upgrade before
// them. The expected bytes are the examples printed in RFC 6455, so the encoder
// is not its own reference.

#include "../src/Dial.hpp"
#include "../src/websocket/Frame.hpp"
#include "../src/websocket/Handshake.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <initializer_list>
#include <random>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.net.websocket.wire")

namespace {
	using namespace engine::net;
	using namespace engine::net::websocket;
	using Kind = Incoming::Kind;
	using Bytes = std::vector<std::byte>;

	constexpr std::array<std::byte, 4> MASK{
		std::byte{0x37}, std::byte{0xfa}, std::byte{0x21}, std::byte{0x3d}
	};

	// The key in RFC 6455's worked handshake.
	constexpr std::string_view KEY = "dGhlIHNhbXBsZSBub25jZQ==";

	Bytes Raw(std::initializer_list<int> values) {
		Bytes out;
		for (const int value : values) {
			out.push_back(static_cast<std::byte>(value));
		}
		return out;
	}

	Bytes RawText(std::string_view text) {
		const auto bytes = std::as_bytes(std::span(text));
		return {bytes.begin(), bytes.end()};
	}

	// What one reader said, flattened so that two runs compare with `==`.
	struct Heard {
		std::vector<std::string> Events;

		void Add(const Incoming &incoming) {
			std::string payload(
				reinterpret_cast<const char *>(incoming.Payload.data()), incoming.Payload.size()
			);
			switch (incoming.What) {
			case Kind::NeedMore:
				return;
			case Kind::Text:
				Events.push_back("text " + payload);
				return;
			case Kind::Binary:
				Events.push_back("binary " + payload);
				return;
			case Kind::Ping:
				Events.push_back("ping " + payload);
				return;
			case Kind::Pong:
				Events.push_back("pong " + payload);
				return;
			case Kind::Close:
				Events.push_back("close " + std::to_string(incoming.Code) + " " + incoming.Reason);
				return;
			case Kind::Failed:
				Events.push_back("failed " + std::to_string(incoming.Code));
				return;
			}
		}
	};

	// Feeds `stream` in pieces that end at each of `cuts`.
	std::vector<std::string>
	ReadAll(Role role, const Bytes &stream, const std::vector<size_t> &cuts, size_t maximum = 1024) {
		FrameReader reader(role, maximum);
		Heard heard;
		size_t from = 0;
		std::vector<size_t> ends = cuts;
		ends.push_back(stream.size());
		for (const size_t end : ends) {
			std::span<const std::byte> piece = std::span(stream).subspan(from, end - from);
			from = end;
			while (true) {
				const Incoming incoming = reader.Read(piece);
				heard.Add(incoming);
				if (incoming.What == Kind::Failed) {
					return heard.Events;
				}
				if (incoming.What == Kind::NeedMore) {
					break;
				}
			}
			CHECK(piece.empty());
		}
		return heard.Events;
	}

	std::vector<std::string> ReadWhole(Role role, const Bytes &stream, size_t maximum = 1024) {
		return ReadAll(role, stream, {}, maximum);
	}

	std::string FirstOf(Role role, const Bytes &stream, size_t maximum = 1024) {
		const std::vector<std::string> events = ReadWhole(role, stream, maximum);
		return events.empty() ? "nothing" : events.front();
	}

	void Append(Bytes &into, const Bytes &more) {
		into.insert(into.end(), more.begin(), more.end());
	}
}

TEST_CASE("websocket frames match the RFC examples and survive any split", "[net][websocket]") {
	const Bytes hello = RawText("Hello");

	// Section 5.7, in the order it prints them.
	CHECK(EncodeFrame(Role::Server, Opcode::Text, hello, MASK) == Raw({0x81, 0x05, 'H', 'e', 'l', 'l', 'o'}));
	const Bytes masked = Raw({0x81, 0x85, 0x37, 0xfa, 0x21, 0x3d, 0x7f, 0x9f, 0x4d, 0x51, 0x58});
	CHECK(EncodeFrame(Role::Client, Opcode::Text, hello, MASK) == masked);
	CHECK(FirstOf(Role::Server, masked) == "text Hello");
	CHECK(FirstOf(Role::Client, Raw({0x01, 0x03, 'H', 'e', 'l', 0x80, 0x02, 'l', 'o'})) == "text Hello");
	CHECK(FirstOf(Role::Client, Raw({0x89, 0x05, 'H', 'e', 'l', 'l', 'o'})) == "ping Hello");
	CHECK(
		FirstOf(Role::Server, Raw({0x8a, 0x85, 0x37, 0xfa, 0x21, 0x3d, 0x7f, 0x9f, 0x4d, 0x51, 0x58})) ==
		"pong Hello"
	);
	const Bytes medium = EncodeFrame(Role::Server, Opcode::Binary, Bytes(256), MASK);
	CHECK(Bytes(medium.begin(), medium.begin() + 4) == Raw({0x82, 0x7E, 0x01, 0x00}));
	const Bytes large = EncodeFrame(Role::Server, Opcode::Binary, Bytes(65536), MASK);
	CHECK(Bytes(large.begin(), large.begin() + 10) == Raw({0x82, 0x7F, 0, 0, 0, 0, 0, 1, 0, 0}));

	// Every length spelling, both directions, both sides of each boundary.
	for (const size_t size : {0, 1, 125, 126, 127, 65535, 65536, 70000}) {
		Bytes payload(size);
		for (size_t at = 0; at < size; at++) {
			payload[at] = static_cast<std::byte>(at * 31);
		}
		const std::string expected =
			"binary " + std::string(reinterpret_cast<const char *>(payload.data()), size);
		CHECK(
			FirstOf(Role::Server, EncodeFrame(Role::Client, Opcode::Binary, payload, MASK), 70000) == expected
		);
		CHECK(
			FirstOf(Role::Client, EncodeFrame(Role::Server, Opcode::Binary, payload, MASK), 70000) == expected
		);
	}

	// The longest header, cut inside each of its fields.
	const Bytes longest = EncodeFrame(Role::Client, Opcode::Binary, Bytes(65536), MASK);
	for (size_t cut = 1; cut < 16; cut++) {
		CHECK(ReadAll(Role::Server, longest, {cut}, 65536) == ReadWhole(Role::Server, longest, 65536));
	}

	// A ping between two fragments, an empty fragment, a long frame, a binary
	// message and a close, cut in every place and byte by byte.
	const auto client = [](int first, std::string_view text) {
		Bytes frame = EncodeFrame(Role::Client, Opcode::Text, RawText(text), MASK);
		frame[0] = static_cast<std::byte>(first);
		return frame;
	};
	Bytes stream;
	Append(stream, client(0x01, "caf\xC3"));
	Append(stream, client(0x89, "still there"));
	Append(stream, client(0x00, ""));
	Append(stream, client(0x80, "\xA9"));
	Append(stream, client(0x82, std::string(200, 'x')));
	Append(stream, client(0x8A, ""));
	Append(stream, EncodeFrame(Role::Client, Opcode::Close, ClosePayload(4001, "done"), MASK));
	const std::vector<std::string> expected{
		"ping still there", "text caf\xC3\xA9", "binary " + std::string(200, 'x'), "pong ", "close 4001 done"
	};
	CHECK(ReadWhole(Role::Server, stream) == expected);
	std::vector<size_t> each;
	size_t wrong = 0;
	for (size_t cut = 1; cut < stream.size(); cut++) {
		wrong += ReadAll(Role::Server, stream, {cut}) == expected ? 0u : 1u;
		each.push_back(cut);
	}
	CHECK(wrong == 0);
	CHECK(ReadAll(Role::Server, stream, each) == expected);
}

TEST_CASE("websocket frames that break the protocol end the connection with its code", "[net][websocket]") {
	// Each names the rule it breaks. The masked ones carry a zero mask.
	struct Bad {
		const char *Rule;
		Role Self;
		Bytes Stream;
		const char *Expected;
	};
	const std::vector<Bad> bad{
		{"client frame without a mask", Role::Server, Raw({0x81, 0x00}), "failed 1002"},
		{"server frame with a mask", Role::Client, Raw({0x81, 0x80}), "failed 1002"},
		{"reserved bit 1", Role::Client, Raw({0xC1, 0x00}), "failed 1002"},
		{"reserved bit 3", Role::Client, Raw({0x91, 0x00}), "failed 1002"},
		{"unknown data opcode", Role::Client, Raw({0x83, 0x00}), "failed 1002"},
		{"unknown control opcode", Role::Client, Raw({0x8B, 0x00}), "failed 1002"},
		{"fragmented ping", Role::Client, Raw({0x09, 0x00}), "failed 1002"},
		{"ping over 125 bytes", Role::Client, Raw({0x89, 0x7E}), "failed 1002"},
		{"continuation of nothing", Role::Client, Raw({0x80, 0x00}), "failed 1002"},
		{"message inside a message", Role::Client, Raw({0x01, 0x00, 0x81, 0x00}), "failed 1002"},
		{"16-bit length that fits 7", Role::Client, Raw({0x82, 0x7E, 0x00, 0x7D}), "failed 1002"},
		{"64-bit length that fits 16",
		 Role::Client,
		 Raw({0x82, 0x7F, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF}),
		 "failed 1002"},
		{"64-bit length with the top bit",
		 Role::Client,
		 Raw({0x82, 0x7F, 0x80, 0, 0, 0, 0, 0, 0, 0}),
		 "failed 1002"},
		{"close with half a code", Role::Client, Raw({0x88, 0x01, 0x03}), "failed 1002"},
		{"close with 1005", Role::Client, Raw({0x88, 0x02, 0x03, 0xED}), "failed 1002"},
		{"close with 999", Role::Client, Raw({0x88, 0x02, 0x03, 0xE7}), "failed 1002"},
		{"close with 2000", Role::Client, Raw({0x88, 0x02, 0x07, 0xD0}), "failed 1002"},
		{"close reason that is not UTF-8", Role::Client, Raw({0x88, 0x03, 0x03, 0xE8, 0xFF}), "failed 1007"},
		{"text that is not UTF-8", Role::Client, Raw({0x81, 0x01, 0xFF}), "failed 1007"},
		// Refused on the claim. None of the payload is here.
		{"claim over the limit", Role::Client, Raw({0x82, 0x7E, 0x04, 0x01}), "failed 1009"},
		{"claim of the largest length",
		 Role::Client,
		 Raw({0x82, 0x7F, 0x7F, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}),
		 "failed 1009"},
	};
	for (const Bad &one : bad) {
		INFO(one.Rule);
		CHECK(FirstOf(one.Self, one.Stream) == one.Expected);
	}

	// The limit is on the message, so fragments cannot walk past it.
	Bytes pieces = Raw({0x02, 0x7E, 0x03, 0xFF});
	Append(pieces, Bytes(1023));
	Append(pieces, Raw({0x00, 0x01, 0x00}));
	Bytes over = pieces;
	Append(over, Raw({0x80, 0x01}));
	CHECK(FirstOf(Role::Client, over) == "failed 1009");
	Append(pieces, Raw({0x80, 0x00}));
	CHECK(FirstOf(Role::Client, pieces) == "binary " + std::string(1024, '\0'));

	// A broken stream stays broken.
	FrameReader reader(Role::Client, 1024);
	const Bytes garbage = Raw({0xFF, 0xFF});
	const Bytes good = Raw({0x81, 0x00});
	std::span<const std::byte> input = garbage;
	CHECK(reader.Read(input).What == Kind::Failed);
	input = good;
	CHECK(reader.Read(input).What == Kind::Failed);

	// Well-formed UTF-8, and the forms that look like it.
	for (const std::string_view text :
		 {"",
		  "plain",
		  "\xC2\x80",
		  "\xDF\xBF",
		  "\xE0\xA0\x80",
		  "\xED\x9F\xBF",
		  "\xEE\x80\x80",
		  "\xEF\xBF\xBF",
		  "\xF0\x90\x80\x80",
		  "\xF4\x8F\xBF\xBF"}) {
		CHECK(IsUtf8(RawText(text)));
	}
	for (const std::string_view text :
		 {"\x80",
		  "\xC0\xAF",
		  "\xC1\xBF",
		  "\xC2",
		  "\xE0\x9F\xBF",
		  "\xED\xA0\x80",
		  "\xE2\x82",
		  "\xF0\x8F\xBF\xBF",
		  "\xF4\x90\x80\x80",
		  "\xF5\x80\x80\x80",
		  "\xFF",
		  "a\xE2\x28\xA1"}) {
		CHECK_FALSE(IsUtf8(RawText(text)));
	}
	// A long reason is cut between characters, never inside one.
	const std::string reason = std::string(122, 'a') + "\xC3\xA9";
	CHECK(FitCloseReason(reason) == std::string(122, 'a'));
	CHECK(FitCloseReason("short") == "short");
}

TEST_CASE("websocket frames with random damage read the same however they are cut", "[net][websocket]") {
	constexpr size_t MAXIMUM = 300;
	std::mt19937 random(6455);
	const auto below = [&](size_t bound) {
		return std::uniform_int_distribution<size_t>(0, bound - 1)(random);
	};
	size_t failed = 0;
	size_t whole = 0;
	for (int round = 0; round < 4000; round++) {
		const Role reader = round % 2 == 0 ? Role::Server : Role::Client;
		const Role writer = round % 2 == 0 ? Role::Client : Role::Server;
		Bytes stream;
		for (size_t count = 1 + below(5); count > 0; count--) {
			constexpr std::array KINDS{
				Opcode::Text, Opcode::Binary, Opcode::Ping, Opcode::Pong, Opcode::Close
			};
			const Opcode kind = KINDS[below(KINDS.size())];
			const size_t size = kind == Opcode::Close ? 0 : below(kind == Opcode::Binary ? 310 : 126);
			Append(stream, EncodeFrame(writer, kind, Bytes(size, std::byte{'a'}), MASK));
		}
		for (size_t count = below(4); count > 0; count--) {
			stream[below(stream.size())] = static_cast<std::byte>(below(256));
		}
		std::vector<size_t> cuts;
		for (size_t at = below(9); at < stream.size(); at += 1 + below(40)) {
			cuts.push_back(at);
		}
		const std::vector<std::string> events = ReadWhole(reader, stream, MAXIMUM);
		INFO("round " << round);
		CHECK(ReadAll(reader, stream, cuts, MAXIMUM) == events);
		for (const std::string &event : events) {
			CHECK(event.size() <= MAXIMUM + std::string_view("binary ").size());
			failed += event.starts_with("failed ") ? 1u : 0u;
			whole += event.starts_with("failed ") ? 0u : 1u;
		}
	}
	// Both ways out were taken often enough for this to mean something.
	CHECK((failed > 500 && whole > 500));
}

TEST_CASE("websocket upgrades are judged on every field that matters", "[net][websocket]") {
	CHECK(AcceptKey(KEY) == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
	CHECK(MakeKey({}) == "AAAAAAAAAAAAAAAAAAAAAA==");

	const std::vector<std::string> origins{"https://game.example"};
	const auto judge = [&](std::string request, const std::vector<std::string> &admitted) {
		return ReadUpgradeRequest(RawText(request), 16384, admitted);
	};
	// The RFC's own request, with one line replaced or added per check.
	const auto request = [&](std::string_view drop = {}, std::string_view add = {}) {
		std::string text = "GET /chat?room=1 HTTP/1.1\r\n";
		for (const std::string_view line :
			 {"Host: server.example.com",
			  "Upgrade: websocket",
			  "Connection: keep-alive, Upgrade",
			  "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==",
			  "Sec-WebSocket-Version: 13"}) {
			if (drop.empty() || !line.starts_with(drop)) {
				text += std::string(line) + "\r\n";
			}
		}
		return text + std::string(add) + "\r\n";
	};

	HandshakeResult good = judge(request() + "\x81", origins);
	REQUIRE(good.What == HandshakeResult::Kind::Accepted);
	CHECK(good.Consumed == request().size());
	CHECK(good.Info.Target == "/chat?room=1");
	CHECK(good.Info.Origin.empty());
	CHECK(good.Reply.starts_with("HTTP/1.1 101 "));
	CHECK(good.Reply.find("Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n") != std::string::npos);

	// Every prefix waits. None of them is an answer.
	const std::string whole = request();
	size_t early = 0;
	for (size_t size = 0; size < whole.size(); size++) {
		early += judge(whole.substr(0, size), origins).What == HandshakeResult::Kind::NeedMore ? 0u : 1u;
	}
	CHECK(early == 0);

	struct Refused {
		std::string Request;
		const char *Status;
	};
	for (const Refused &one : std::vector<Refused>{
			 {request("Upgrade"), "HTTP/1.1 426 "},
			 {request("Connection"), "HTTP/1.1 426 "},
			 {request("Sec-WebSocket-Version"), "HTTP/1.1 426 "},
			 {request("Sec-WebSocket-Version", "Sec-WebSocket-Version: 8\r\n"), "HTTP/1.1 426 "},
			 {request("Sec-WebSocket-Key"), "HTTP/1.1 400 "},
			 {request("Sec-WebSocket-Key", "Sec-WebSocket-Key: short\r\n"), "HTTP/1.1 400 "},
			 {request({}, "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"), "HTTP/1.1 400 "},
			 {request("Host"), "HTTP/1.1 400 "},
			 {request({}, "Host: another\r\n"), "HTTP/1.1 400 "},
			 {"PUT" + request({}, "Content-Length: 0\r\n").substr(3), "HTTP/1.1 426 "},
			 {"GET /chat HTTP/1.0\r\n\r\n", "HTTP/1.1 400 "},
			 {request({}, "X: " + std::string(20000, 'a') + "\r\n"), "HTTP/1.1 431 "},
			 {"GET /" + std::string(20000, 'a'), "HTTP/1.1 431 "},
			 // A script reads the target as its client's `Url`, so it is one.
			 {"GET /\xFF\xFE" + request().substr(16), "HTTP/1.1 400 "},
			 {"GET /a#b" + request().substr(16), "HTTP/1.1 400 "},
			 // The origin rule: a page nobody listed, an empty one, a sandboxed
			 // one, and two at once.
			 {request({}, "Origin: https://evil.example\r\n"), "HTTP/1.1 403 "},
			 {request({}, "Origin: \r\n"), "HTTP/1.1 403 "},
			 {request({}, "Origin: null\r\n"), "HTTP/1.1 403 "},
			 {request({}, "Origin: https://game.example\r\nOrigin: https://evil.example\r\n"),
			  "HTTP/1.1 403 "},
		 }) {
		INFO(one.Request.substr(0, 400));
		const HandshakeResult result = judge(one.Request, origins);
		CHECK(result.What == HandshakeResult::Kind::Refused);
		CHECK(result.Reply.starts_with(one.Status));
		CHECK_FALSE(result.Error.empty());
	}
	const std::string page = request({}, "Origin: https://Game.example\r\n");
	CHECK(judge(page, origins).What == HandshakeResult::Kind::Accepted);
	CHECK(judge(page, origins).Info.Origin == "https://Game.example");
	CHECK(judge(page, {}).What == HandshakeResult::Kind::Refused);
	CHECK(judge(page, {"*"}).What == HandshakeResult::Kind::Accepted);

	// What the client writes is what the server takes, and the reply is what the
	// client takes, for that key and no other.
	const std::string written = WriteUpgradeRequest(WriteAuthority("::1", 9001, 80), "/", KEY);
	CHECK(written.find("Host: [::1]:9001\r\n") != std::string::npos);
	CHECK(
		WriteUpgradeRequest(WriteAuthority("a.example", 80, 80), "/", KEY).find("Host: a.example\r\n") !=
		std::string::npos
	);
	const HandshakeResult answered = judge(written, {});
	REQUIRE(answered.What == HandshakeResult::Kind::Accepted);
	const auto answer = [&](const std::string &reply, std::string_view key = KEY) {
		return ReadUpgradeResponse(RawText(reply), 16384, key);
	};
	CHECK(answer(answered.Reply).What == HandshakeResult::Kind::Accepted);
	CHECK(answer(answered.Reply).Consumed == answered.Reply.size());
	CHECK(answer(answered.Reply.substr(0, 40)).What == HandshakeResult::Kind::NeedMore);
	const std::string head = answered.Reply.substr(0, answered.Reply.size() - 2);
	for (const HandshakeResult &result : {
			 answer(answered.Reply, "AAAAAAAAAAAAAAAAAAAAAA=="),
			 answer("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\r\n"),
			 answer(
				 "HTTP/1.1 101 Switching Protocols\r\nSec-WebSocket-Accept: " + AcceptKey(KEY) + "\r\n\r\n"
			 ),
			 answer("HTTP/1.1 302 Found\r\nLocation: ws://10.0.0.1/\r\n\r\n"),
			 answer("HTTP/1.1 404 Not Found\r\nContent-Length: 99999\r\n\r\n"),
			 answer(head + "Sec-WebSocket-Extensions: permessage-deflate\r\n\r\n"),
			 answer(head + "Sec-WebSocket-Protocol: chat\r\n\r\n"),
			 answer(std::string(20000, 'a')),
			 answer("SSH-2.0-OpenSSH\r\n\r\n"),
		 }) {
		CHECK(result.What == HandshakeResult::Kind::Refused);
		CHECK_FALSE(result.Error.empty());
	}

	// Text that would add a line to the request is not a host or a target.
	CHECK((IsHost("server.example.com") && IsHost("127.0.0.1") && IsHost("::1") && IsHost("a_b-c")));
	for (const std::string_view host :
		 {"", "a b", "a\r\nX: y", "a/b", "a@b", "::1%\r\nX: y", "fe80::1%eth0", "1:2", "[::1]"}) {
		INFO(host);
		CHECK_FALSE(IsHost(host));
	}
	CHECK((IsTarget("/") && IsTarget("/a?b=c&d=%20")));
	for (const std::string_view target : {"", "a", "/a b", "/a\r\nX: y", "/a#b", "/\xC3\xA9"}) {
		CHECK_FALSE(IsTarget(target));
	}

	// Which DNS answers a name may lead to.
	for (const char *text :
		 {"8.8.8.8:1",
		  "10.0.0.1:1",
		  "192.168.1.5:1",
		  "[2001:db8::1]:1",
		  "[fd00::1]:1",
		  "[64:ff9b::808:808]:1",
		  // The prefix a network's own NAT64 gateway may use.
		  "[64:ff9b:1::808:808]:1",
		  "[64:ff9b:1::a00:5]:1",
		  "[64:ff9b:1:808:8:800::]:1",
		  "[2001:4860:4860::8888]:1",
		  "192.0.2.1:1"}) {
		INFO(text);
		CHECK(IsOrdinaryAddress(Endpoint::Parse(text).value()));
	}
	for (const char *text :
		 {"127.0.0.1:1",
		  "127.8.8.8:1",
		  "0.0.0.0:1",
		  "169.254.169.254:1",
		  "224.0.0.1:1",
		  "255.255.255.255:1",
		  "[::1]:1",
		  "[::]:1",
		  "[fe80::1]:1",
		  "[ff02::1]:1",
		  "[::ffff:127.0.0.1]:1",
		  "[::ffff:169.254.1.1]:1",
		  "[::127.0.0.1]:1",
		  // An IPv4 address inside IPv6, for NAT64 and for 6to4.
		  "[64:ff9b::a9fe:a9fe]:1",
		  "[2002:7f00:1::1]:1",
		  // The same with the address after 48, 56, 64 and 96 bits, and bytes
		  // behind it that a gateway ignores.
		  "[64:ff9b:1:a9fe:a9:fe00:808:808]:1",
		  "[64:ff9b:1:a9:fe:a9fe:808:808]:1",
		  "[64:ff9b:1:0:7f:0:108:808]:1",
		  "[64:ff9b:1::7f00:1]:1",
		  // For SIIT, and any address of Teredo.
		  "[::ffff:0:127.0.0.1]:1",
		  "[2001:0:808:808::1]:1",
		  // The metadata services that no address class covers.
		  "[fd00:ec2::254]:1",
		  "[fd20:ce::254]:1",
		  "[fd00:c1::a9fe:a9fe]:1",
		  "100.100.100.200:1",
		  "168.63.129.16:1",
		  "192.0.0.192:1"}) {
		INFO(text);
		CHECK_FALSE(IsOrdinaryAddress(Endpoint::Parse(text).value()));
	}
}
