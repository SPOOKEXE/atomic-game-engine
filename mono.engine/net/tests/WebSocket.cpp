// The WebSocket client and server over loopback sockets, against each other and
// against raw peers that misbehave.

#include <engine/net/websocket/Client.hpp>
#include <engine/net/websocket/Server.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <asio/buffer.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/read.hpp>
#include <asio/read_until.hpp>
#include <asio/streambuf.hpp>
#include <asio/write.hpp>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.net.websocket")
TEST_DEPENDS("engine.net.websocket.wire")

namespace {
	using namespace engine::net;
	using namespace engine::net::websocket;
	using asio::ip::tcp;
	using namespace std::chrono_literals;

	// Generous, because the machine that runs this may be busy.
	constexpr auto PATIENCE = 30s;

	std::string AsText(std::span<const std::byte> bytes) {
		return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
	}

	std::span<const std::byte> AsBytes(std::string_view text) {
		return std::as_bytes(std::span(text));
	}

	// Everything one end was called back with.
	struct Recorder {
		struct Message {
			ConnectionId Id = 0;
			std::string Payload;
			bool Binary = false;
		};

		std::mutex Guard;
		std::condition_variable Changed;
		std::vector<std::pair<ConnectionId, OpenInfo>> Opened;
		std::vector<Message> Messages;
		std::vector<std::pair<ConnectionId, CloseInfo>> Closed;

		// What `Open` and `Message` answer.
		std::atomic<bool> HasRoom{true};

		Callbacks Handlers() {
			return {
				.Open =
					[this](ConnectionId id, const OpenInfo &info) {
						const std::lock_guard lock(Guard);
						Opened.emplace_back(id, info);
						Changed.notify_all();
						return HasRoom.load();
					},
				.Message =
					[this](ConnectionId id, std::span<const std::byte> payload, bool binary) {
						const std::lock_guard lock(Guard);
						Messages.push_back({id, AsText(payload), binary});
						Changed.notify_all();
						return HasRoom.load();
					},
				.Close =
					[this](ConnectionId id, const CloseInfo &info) {
						const std::lock_guard lock(Guard);
						Closed.emplace_back(id, info);
						Changed.notify_all();
					},
			};
		}

		bool Wait(const std::function<bool()> &done) {
			std::unique_lock lock(Guard);
			return Changed.wait_for(lock, PATIENCE, done);
		}
	};

	// A peer that sends exactly what it is told.
	struct RawPeer {
		asio::io_context Context;
		tcp::socket Socket{Context};

		explicit RawPeer(uint16_t port) {
			Socket.connect(tcp::endpoint(asio::ip::address_v4::loopback(), port));
		}

		void Send(std::string_view bytes) {
			std::error_code ignored;
			asio::write(Socket, asio::buffer(bytes), ignored);
		}

		void Upgrade() {
			Send(
				"GET /raw HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
				"Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n"
			);
			// One byte at a time, so that no frame behind it is swallowed.
			std::string reply;
			char next = 0;
			while (!reply.ends_with("\r\n\r\n")) {
				asio::read(Socket, asio::buffer(&next, 1));
				reply += next;
			}
			REQUIRE(reply.starts_with("HTTP/1.1 101 "));
		}

		// Everything until the other side ends the stream.
		std::string Rest() {
			std::string rest;
			std::error_code failure;
			asio::read(Socket, asio::dynamic_buffer(rest), failure);
			return rest;
		}
	};

	Endpoint AnyPort() {
		return Endpoint::LoopbackIPv4(0);
	}

	// A masked frame of a payload under 126 bytes, with a zero mask.
	std::string ClientFrame(uint8_t first, std::string_view payload) {
		std::string frame;
		frame += static_cast<char>(first);
		frame += static_cast<char>(0x80u | payload.size());
		frame.append(4, '\0');
		frame += payload;
		return frame;
	}

	std::string ServerFrame(uint8_t first, std::string_view payload) {
		std::string frame;
		frame += static_cast<char>(first);
		frame += static_cast<char>(payload.size());
		frame += payload;
		return frame;
	}
}

TEST_CASE("websocket client and server exchange text and binary and close cleanly", "[net][websocket]") {
	Recorder atServer;
	Recorder atClient;
	std::string error;
	const auto server = Listen(AnyPort(), atServer.Handlers(), {}, &error);
	INFO(error);
	REQUIRE(server != nullptr);
	CHECK(server->Local().Port != 0);
	const uint16_t port = server->Local().Port;
	const auto client = MakeClient(atClient.Handlers());

	// Two connections, by name and by address.
	const ConnectionId first = client->Connect({.Host = "localhost", .Port = port, .Target = "/a?b=1"});
	REQUIRE(first != 0);
	REQUIRE(atServer.Wait([&] { return atServer.Opened.size() == 1; }));
	const ConnectionId second = client->Connect({.Host = "127.0.0.1", .Port = port});
	REQUIRE(second != 0);
	REQUIRE(atServer.Wait([&] { return atServer.Opened.size() == 2; }));
	REQUIRE(atClient.Wait([&] { return atClient.Opened.size() == 2; }));
	CHECK(atServer.Opened[0].second.Target == "/a?b=1");
	CHECK(atServer.Opened[1].second.Target == "/");
	CHECK(atServer.Opened[0].second.Origin.empty());
	CHECK(atServer.Opened[0].second.Remote.Text().starts_with("127.0.0.1:"));
	CHECK(atClient.Opened[0].second.Remote.Port == port);
	CHECK(server->Connections() == 2);
	CHECK(client->Connections() == 2);
	const ConnectionId peer = atServer.Opened[0].first;

	// Both directions, in order, from empty to larger than one read buffer.
	std::string every;
	for (int value = 0; value < 256; value++) {
		every += static_cast<char>(value);
	}
	const std::string large(300'000, 'z');
	CHECK(client->Send(first, AsBytes("caf\xC3\xA9")) == SendResult::Sent);
	CHECK(client->Send(first, AsBytes(every), true) == SendResult::Sent);
	CHECK(client->Send(first, AsBytes("")) == SendResult::Sent);
	CHECK(client->Send(first, AsBytes(large)) == SendResult::Sent);
	REQUIRE(atServer.Wait([&] { return atServer.Messages.size() == 4; }));
	CHECK((atServer.Messages[0].Payload == "caf\xC3\xA9" && !atServer.Messages[0].Binary));
	CHECK((atServer.Messages[1].Payload == every && atServer.Messages[1].Binary));
	CHECK((atServer.Messages[2].Payload.empty() && !atServer.Messages[2].Binary));
	CHECK(atServer.Messages[3].Payload == large);
	CHECK(atServer.Messages[0].Id == peer);
	CHECK(server->Send(peer, AsBytes("back")) == SendResult::Sent);
	CHECK(server->Send(peer, AsBytes(every), true) == SendResult::Sent);
	REQUIRE(atClient.Wait([&] { return atClient.Messages.size() == 2; }));
	CHECK((atClient.Messages[0].Payload == "back" && atClient.Messages[0].Id == first));
	CHECK((atClient.Messages[1].Payload == every && atClient.Messages[1].Binary));

	// Refused before anything is queued.
	CHECK(client->Send(first, AsBytes("\xFF")) == SendResult::InvalidText);
	CHECK(client->Send(first, std::vector<std::byte>(1024 * 1024 + 1), true) == SendResult::TooLarge);
	CHECK(client->Send(999, AsBytes("x")) == SendResult::NotOpen);

	// Each side closes one of them. What was sent first still arrives.
	CHECK(client->Send(first, AsBytes("last")) == SendResult::Sent);
	client->Close(first, 4000, "bye");
	client->Close(first, 4000, "again");
	server->Close(atServer.Opened[1].first, close::NORMAL, std::string(200, 'r'));
	REQUIRE(atServer.Wait([&] { return atServer.Closed.size() == 2; }));
	REQUIRE(atClient.Wait([&] { return atClient.Closed.size() == 2; }));
	CHECK(atServer.Messages.back().Payload == "last");
	const auto ending = [](Recorder &at, ConnectionId id) {
		return std::ranges::find(at.Closed, id, &std::pair<ConnectionId, CloseInfo>::first)->second;
	};
	CHECK(ending(atServer, peer).Code == 4000);
	CHECK(ending(atServer, peer).Reason == "bye");
	CHECK(ending(atServer, peer).Clean);
	CHECK(ending(atClient, first).Code == 4000);
	CHECK(ending(atClient, first).Reason == "bye");
	CHECK(ending(atClient, first).Clean);
	CHECK(ending(atClient, first).Error.empty());
	CHECK(ending(atClient, second).Reason == std::string(MAXIMUM_CLOSE_REASON_BYTES, 'r'));
	CHECK(client->Send(first, AsBytes("late")) == SendResult::NotOpen);
	CHECK(client->Connections() == 0);
	CHECK(server->Connections() == 0);

	// The port is taken, and an address that is not here cannot be bound.
	CHECK(Listen(Endpoint::LoopbackIPv4(port), {}, {}, &error) == nullptr);
	CHECK(error.find(std::to_string(port)) != std::string::npos);
	CHECK(Listen(Endpoint::FromIPv4({203, 0, 113, 1}, 0), {}) == nullptr);
	CHECK(Listen(Endpoint{}, {}) == nullptr);
}

TEST_CASE("websocket server refuses hostile peers and keeps the honest one", "[net][websocket]") {
	Recorder heard;
	ServerSettings settings;
	settings.MaximumConnections = 4;
	settings.Limits.MaximumMessageBytes = 1000;
	settings.Limits.HandshakeTimeout = 300ms;
	settings.Limits.CloseTimeout = 300ms;
	const auto server = Listen(AnyPort(), heard.Handlers(), settings);
	REQUIRE(server != nullptr);
	const uint16_t port = server->Local().Port;

	{
		RawPeer honest(port);
		honest.Upgrade();
		// Fragmented, with a ping in the middle that must be answered by a pong,
		// and then a frame cut inside its length.
		honest.Send(ClientFrame(0x01, "one "));
		honest.Send(ClientFrame(0x89, "beat"));
		honest.Send(ClientFrame(0x80, "message"));
		std::string pong(6, '\0');
		asio::read(honest.Socket, asio::buffer(pong));
		CHECK(pong == ServerFrame(0x8A, "beat"));
		std::string big;
		big += static_cast<char>(0x82);
		big += static_cast<char>(0xFE);
		big += '\x03';
		honest.Send(big);
		honest.Send(std::string("\xE8\0\0\0\0", 5) + std::string(1000, 'b'));
		REQUIRE(heard.Wait([&] { return heard.Messages.size() == 2; }));
		CHECK((heard.Messages[0].Payload == "one message" && !heard.Messages[0].Binary));
		CHECK((heard.Messages[1].Payload == std::string(1000, 'b') && heard.Messages[1].Binary));

		// A close is answered with the same one, and the stream ends after it.
		honest.Send(ClientFrame(
			0x88,
			std::string_view(
				"\x0F\xA1"
				"done",
				6
			)
		));
		CHECK(
			honest.Rest() == ServerFrame(
								 0x88,
								 "\x0F\xA1"
								 "done"
							 )
		);
	}
	REQUIRE(heard.Wait([&] { return heard.Closed.size() == 1; }));
	CHECK((heard.Closed[0].second.Code == 4001 && heard.Closed[0].second.Reason == "done"));
	CHECK((heard.Closed[0].second.Clean && heard.Closed[0].second.Error.empty()));

	// Each breaks one rule and is told which code by a close frame.
	struct Breach {
		std::string Bytes;
		uint16_t Code;
	};
	for (const Breach &breach : std::vector<Breach>{
			 {ServerFrame(0x81, "unmasked"), 1002},
			 {ClientFrame(0x81, "\xFF"), 1007},
			 {std::string("\x82\xFE\x03\xE9\0\0\0\0", 8), 1009},
		 }) {
		const size_t before = heard.Closed.size();
		RawPeer peer(port);
		peer.Upgrade();
		peer.Send(breach.Bytes);
		const std::string said = peer.Rest();
		REQUIRE(said.size() > 4);
		CHECK(static_cast<uint8_t>(said[0]) == 0x88);
		CHECK((static_cast<uint8_t>(said[2]) << 8 | static_cast<uint8_t>(said[3])) == breach.Code);
		peer.Socket.close();
		REQUIRE(heard.Wait([&] { return heard.Closed.size() == before + 1; }));
		CHECK(heard.Closed.back().second.Code == breach.Code);
		CHECK_FALSE(heard.Closed.back().second.Clean);
		CHECK_FALSE(heard.Closed.back().second.Error.empty());
	}
	CHECK(heard.Messages.size() == 2);

	// A peer that never upgrades is answered or dropped, and never reported.
	const size_t opened = heard.Opened.size();
	const size_t closed = heard.Closed.size();
	{
		RawPeer page(port);
		page.Send(
			"GET / HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
			"Origin: http://evil.example\r\n"
			"Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n"
		);
		CHECK(page.Rest().starts_with("HTTP/1.1 403 "));
	}
	{
		RawPeer endless(port);
		endless.Send("GET / HTTP/1.1\r\n");
		for (int line = 0; line < 40; line++) {
			endless.Send("X-Filler: " + std::string(1000, 'x') + "\r\n");
		}
		CHECK(endless.Rest().size() < 200);
	}
	{
		// Slow: it opens and then says one byte. The timeout ends it, not us.
		RawPeer slow(port);
		slow.Send("G");
		CHECK(slow.Rest().empty());
	}

	// The limit is on every peer, waiting ones included, and room comes back.
	{
		std::vector<std::unique_ptr<RawPeer>> full;
		for (int at = 0; at < 4; at++) {
			full.push_back(std::make_unique<RawPeer>(port));
			full.back()->Upgrade();
		}
		CHECK(server->Connections() == 4);
		RawPeer extra(port);
		CHECK(extra.Rest().empty());
	}
	REQUIRE(heard.Wait([&] { return heard.Closed.size() == closed + 4; }));
	CHECK(heard.Opened.size() == opened + 4);
	CHECK(heard.Closed.back().second.Code == close::ABNORMAL);
	RawPeer again(port);
	again.Upgrade();

	// A peer that stops reading is cut off rather than buffered for.
	ServerSettings small;
	small.Limits.MaximumQueuedBytes = 256 * 1024;
	small.Limits.CloseTimeout = 200ms;
	Recorder stalled;
	const auto narrow = Listen(AnyPort(), stalled.Handlers(), small);
	REQUIRE(narrow != nullptr);
	RawPeer deaf(narrow->Local().Port);
	deaf.Upgrade();
	REQUIRE(stalled.Wait([&] { return stalled.Opened.size() == 1; }));
	const std::string block(200 * 1024, 'q');
	SendResult result = SendResult::Sent;
	for (int at = 0; at < 1000 && result == SendResult::Sent; at++) {
		result = narrow->Send(stalled.Opened[0].first, AsBytes(block), true);
	}
	CHECK(result == SendResult::QueueFull);
	CHECK(narrow->Send(stalled.Opened[0].first, AsBytes("x")) == SendResult::NotOpen);
	REQUIRE(stalled.Wait([&] { return stalled.Closed.size() == 1; }));
	CHECK(stalled.Closed[0].second.Code == close::TRY_AGAIN_LATER);
	CHECK(stalled.Closed[0].second.Error == "the peer reads too slowly");

	// And one that goes silent is pinged, then given up on.
	ServerSettings quick;
	quick.Limits.KeepAlive = 100ms;
	Recorder quiet;
	const auto watch = Listen(AnyPort(), quiet.Handlers(), quick);
	REQUIRE(watch != nullptr);
	RawPeer silent(watch->Local().Port);
	silent.Upgrade();
	CHECK(silent.Rest() == ServerFrame(0x89, ""));
	REQUIRE(quiet.Wait([&] { return quiet.Closed.size() == 1; }));
	CHECK(quiet.Closed[0].second.Error == "the peer stopped answering");

	// An owner with no room, for a peer or for its message, ends the connection.
	// What is behind that message is not delivered.
	for (const bool atOpen : {true, false}) {
		Recorder crowded;
		crowded.HasRoom = !atOpen;
		const auto full = Listen(AnyPort(), crowded.Handlers(), quick);
		REQUIRE(full != nullptr);
		RawPeer talker(full->Local().Port);
		talker.Upgrade();
		if (!atOpen) {
			REQUIRE(crowded.Wait([&] { return crowded.Opened.size() == 1; }));
			crowded.HasRoom = false;
			talker.Send(ClientFrame(0x81, "one") + ClientFrame(0x81, "two"));
		}
		CHECK(talker.Rest().starts_with("\x88\x1A\x03\xF5"));
		talker.Socket.close();
		REQUIRE(crowded.Wait([&] { return crowded.Closed.size() == 1; }));
		CHECK(crowded.Closed[0].second.Code == close::TRY_AGAIN_LATER);
		CHECK(crowded.Messages.size() == (atOpen ? 0u : 1u));
	}
}

TEST_CASE("websocket client refuses bad servers and shuts down at any stage", "[net][websocket]") {
	Recorder heard;
	ClientSettings settings;
	settings.MaximumConnections = 2;
	settings.Limits.HandshakeTimeout = 20s;
	settings.Limits.CloseTimeout = 200ms;
	auto client = MakeClient(heard.Handlers(), settings);

	// Refused before a socket exists.
	std::string error;
	CHECK(client->Connect({.Host = "a b", .Port = 1}, &error) == 0);
	CHECK_FALSE(error.empty());
	CHECK(client->Connect({.Host = "localhost", .Port = 0}) == 0);
	CHECK(client->Connect({.Host = "localhost", .Port = 1, .Target = "/\r\nX: y"}) == 0);
	CHECK(client->Connections() == 0);

	// A listener that says whatever each connection should hear.
	asio::io_context context;
	tcp::acceptor acceptor(context, tcp::endpoint(asio::ip::address_v4::loopback(), 0));
	const uint16_t port = acceptor.local_endpoint().port();
	const auto ending = [&](size_t count) {
		REQUIRE(heard.Wait([&] { return heard.Closed.size() == count; }));
		return heard.Closed.back().second;
	};

	size_t ended = 0;
	for (const auto &[reply, said] : std::vector<std::pair<std::string, std::string>>{
			 {"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n", "HTTP 404"},
			 {"HTTP/1.1 302 Found\r\nLocation: ws://localhost/\r\n\r\n", "HTTP 302"},
			 {"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
			  "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n",
			  "key"},
			 {"", "hung up"},
		 }) {
		REQUIRE(client->Connect({.Host = "127.0.0.1", .Port = port}) != 0);
		tcp::socket peer = acceptor.accept();
		std::string request;
		asio::read_until(peer, asio::dynamic_buffer(request), "\r\n\r\n");
		CHECK(request.starts_with("GET / HTTP/1.1\r\nHost: 127.0.0.1:"));
		asio::write(peer, asio::buffer(reply));
		peer.shutdown(tcp::socket::shutdown_send);
		const CloseInfo info = ending(++ended);
		CHECK(info.Code == close::ABNORMAL);
		CHECK_FALSE(info.Clean);
		INFO(info.Error);
		CHECK(info.Error.find(said) != std::string::npos);
	}
	CHECK(heard.Opened.empty());

	// Nobody listens there, and a name of this machine is not `localhost`.
	const uint16_t vacant = [&] {
		tcp::acceptor taken(context, tcp::endpoint(asio::ip::address_v4::loopback(), 0));
		return taken.local_endpoint().port();
	}();
	REQUIRE(client->Connect({.Host = "127.0.0.1", .Port = vacant}) != 0);
	CHECK(ending(++ended).Error.starts_with("could not connect"));
	REQUIRE(client->Connect({.Host = "sub.localhost", .Port = port}) != 0);
	CHECK(ending(++ended).Error.find("resolve") != std::string::npos);

	// A server that accepts and says nothing: the request's own timeout, a
	// close while opening, and the connection limit.
	REQUIRE(client->Connect({.Host = "127.0.0.1", .Port = port, .Timeout = 100ms}) != 0);
	CHECK(ending(++ended).Error.find("too long") != std::string::npos);
	const ConnectionId waiting = client->Connect({.Host = "127.0.0.1", .Port = port});
	REQUIRE(client->Connect({.Host = "127.0.0.1", .Port = port}) != 0);
	CHECK(client->Connect({.Host = "127.0.0.1", .Port = port}, &error) == 0);
	CHECK(error == "too many connections are open");
	CHECK(client->Send(waiting, AsBytes("early")) == SendResult::NotOpen);
	client->Close(waiting);
	CHECK(ending(++ended).Error == "closed before it opened");

	// Destroyed with one connection still opening: it returns, and nothing is
	// called back afterwards.
	client.reset();
	CHECK(heard.Closed.size() == ended);

	// Destroyed with connections open and busy: peers hear 1001.
	Recorder atServer;
	auto server = Listen(AnyPort(), atServer.Handlers());
	REQUIRE(server != nullptr);
	Recorder atClient;
	client = MakeClient(atClient.Handlers());
	REQUIRE(client->Connect({.Host = "127.0.0.1", .Port = server->Local().Port}) != 0);
	REQUIRE(atServer.Wait([&] { return atServer.Opened.size() == 1; }));
	REQUIRE(atClient.Wait([&] { return atClient.Opened.size() == 1; }));
	client.reset();
	REQUIRE(atServer.Wait([&] { return atServer.Closed.size() == 1; }));
	CHECK(atServer.Closed[0].second.Code == close::GOING_AWAY);
	CHECK(atClient.Closed.empty());

	client = MakeClient(atClient.Handlers());
	REQUIRE(client->Connect({.Host = "127.0.0.1", .Port = server->Local().Port}) != 0);
	REQUIRE(atServer.Wait([&] { return atServer.Opened.size() == 2; }));
	std::atomic<bool> run = true;
	std::thread busy([&] {
		while (run) {
			client->Send(1, AsBytes("busy"));
		}
	});
	REQUIRE(atServer.Wait([&] { return atServer.Messages.size() > 50; }));
	server.reset();
	run = false;
	busy.join();
	REQUIRE(atClient.Wait([&] { return atClient.Closed.size() == 1; }));
	CHECK(atServer.Closed.size() == 1);
}
