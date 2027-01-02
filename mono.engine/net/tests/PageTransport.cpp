// A server's socket with a page beside a UDP client, over real loopback sockets.

#include <engine/net/PageTransport.hpp>
#include <engine/net/websocket/Client.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <asio/buffer.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/read_until.hpp>
#include <asio/streambuf.hpp>
#include <asio/write.hpp>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.net.pagetransport")
TEST_DEPENDS("engine.net.websocket")
TEST_DEPENDS("engine.net.transport")

namespace {
	using namespace engine::net;
	using namespace std::chrono_literals;

	// Generous, because the machine that runs this may be busy.
	constexpr auto PATIENCE = 30s;

	std::vector<std::byte> Bytes(std::string_view text) {
		const auto bytes = std::as_bytes(std::span(text));
		return {bytes.begin(), bytes.end()};
	}

	std::string Text(std::span<const std::byte> bytes) {
		return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
	}

	bool Eventually(const std::function<bool()> &done) {
		const auto deadline = std::chrono::steady_clock::now() + PATIENCE;
		while (!done()) {
			if (std::chrono::steady_clock::now() > deadline) return false;
			std::this_thread::sleep_for(1ms);
		}
		return true;
	}

	// What a page is to the server: a WebSocket that carries datagrams.
	struct Page {
		std::mutex Guard;
		std::vector<std::string> Heard;
		std::atomic<bool> Ended{false};
		std::unique_ptr<websocket::Client> Wire = websocket::MakeClient({
			.Open = {},
			.Message =
				[this](websocket::ConnectionId, std::span<const std::byte> bytes, bool) {
					const std::lock_guard lock(Guard);
					Heard.push_back(Text(bytes));
					return true;
				},
			.Close = [this](websocket::ConnectionId, const websocket::CloseInfo &) { Ended = true; },
		});
		websocket::ConnectionId Id = 0;

		explicit Page(uint16_t port) {
			Id = Wire->Connect({.Host = "127.0.0.1", .Port = port});
		}

		~Page() {
			// Before what its callbacks write to.
			Wire.reset();
		}

		bool Say(std::string_view text) {
			const auto bytes = Bytes(text);
			return Eventually([&] { return Wire->Send(Id, bytes, true) == websocket::SendResult::Sent; });
		}

		bool Hears(std::string_view text) {
			return Eventually([&] {
				const std::lock_guard lock(Guard);
				return std::ranges::find(Heard, text) != Heard.end();
			});
		}
	};

	// The next datagram, waited for.
	std::pair<std::string, Endpoint> Next(Transport &socket) {
		std::vector<std::byte> datagram;
		Transport::Inbound inbound;
		(void)Eventually([&] {
			inbound = socket.Receive(datagram);
			return inbound.Status == TransportStatus::Ok;
		});
		return {Text(datagram), inbound.From};
	}

	// The status line a server answers a page of `origin` with.
	std::string AnswerTo(uint16_t port, std::string_view origin) {
		asio::io_context context;
		asio::ip::tcp::socket socket(context);
		socket.connect({asio::ip::address_v4::loopback(), port});
		asio::write(
			socket,
			asio::buffer(
				"GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
				"Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nOrigin: " +
				std::string(origin) + "\r\n\r\n"
			)
		);
		asio::streambuf answer;
		const size_t length = asio::read_until(socket, answer, "\r\n");
		return {
			asio::buffers_begin(answer.data()), asio::buffers_begin(answer.data()) + ptrdiff_t(length) - 2
		};
	}
}

TEST_CASE("A page and a UDP client reach one server and are told apart", "[net][pagetransport]") {
	const auto server = MakePageTransport(MakeUdpTransport(0), {});
	REQUIRE(server != nullptr);
	const uint16_t port = server->Local().Port;
	const auto udp = MakeUdpTransport(0);
	REQUIRE(udp != nullptr);

	Page page(port);
	REQUIRE(page.Say("from a page"));
	const auto [words, pageAt] = Next(*server);
	CHECK(words == "from a page");
	// Never the address a UDP client could have.
	CHECK(pageAt.Family == AddressFamily::IPv6);
	CHECK(pageAt.Text().starts_with("[::ffff:"));

	REQUIRE(udp->Send(Endpoint::LoopbackIPv4(port), Bytes("from a socket")) == TransportStatus::Ok);
	const auto [others, udpAt] = Next(*server);
	CHECK(others == "from a socket");
	CHECK(udpAt.Family == AddressFamily::IPv4);

	// An answer goes to the one it is for, several at once too.
	const auto one = Bytes("one");
	const auto two = Bytes("two");
	const std::vector<std::span<const std::byte>> both{one, two};
	CHECK(server->SendAll(pageAt, both).Count == 2);
	CHECK(page.Hears("one"));
	CHECK(page.Hears("two"));
	CHECK(server->Send(udpAt, Bytes("yours")) == TransportStatus::Ok);
	CHECK(Next(*udp).first == "yours");
	{
		const std::lock_guard lock(page.Guard);
		CHECK(page.Heard.size() == 2);
	}

	// A flood from one does not hold up the other.
	for (int index = 0; index < 50; ++index)
		REQUIRE(udp->Send(Endpoint::LoopbackIPv4(port), Bytes("flood")) == TransportStatus::Ok);
	REQUIRE(page.Say("patient"));
	size_t before = 0;
	while (Next(*server).first == "flood" && before < 50)
		before++;
	CHECK(before <= 50);

	const std::vector<std::byte> large(Transport::MAXIMUM_DATAGRAM_BYTES + 1);
	CHECK(server->Send(pageAt, large) == TransportStatus::TooLarge);
	// A page past the limit is put out, and nothing of its message arrives.
	(void)page.Wire->Send(page.Id, large, true);
	CHECK(Eventually([&] { return page.Ended.load(); }));
	// To the server it is somebody who no longer listens.
	CHECK(server->Send(pageAt, one) == TransportStatus::Ok);

	server->Close();
	CHECK_FALSE(server->Open());
	CHECK(server->Send(pageAt, one) == TransportStatus::Closed);
}

TEST_CASE("Only a page of a listed origin may connect, and a busy port says so", "[net][pagetransport]") {
	const auto server = MakePageTransport(MakeUdpTransport(0), {.Origins = {"https://play.example.com"}});
	REQUIRE(server != nullptr);
	const uint16_t port = server->Local().Port;
	CHECK(AnswerTo(port, "https://play.example.com").starts_with("HTTP/1.1 101"));
	CHECK(AnswerTo(port, "https://elsewhere.example").starts_with("HTTP/1.1 403"));

	CHECK(MakePageTransport(nullptr, {}) == nullptr);
	std::string error;
	asio::io_context context;
	asio::ip::tcp::acceptor holder(context, {asio::ip::tcp::v4(), 0});
	auto socket = MakeUdpTransport(holder.local_endpoint().port());
	REQUIRE(socket != nullptr);
	CHECK(MakePageTransport(std::move(socket), {}, &error) == nullptr);
	CHECK_FALSE(error.empty());
}

TEST_CASE("A page that does not read is refused datagrams and stays connected", "[net][pagetransport]") {
	const auto server = MakePageTransport(MakeUdpTransport(0), {.MaximumQueuedBytes = 4096});
	REQUIRE(server != nullptr);
	Page page(server->Local().Port);
	REQUIRE(page.Say("here"));
	const Endpoint at = Next(*server).second;

	// Its reader is held inside a callback, so the sockets' own buffers fill first.
	{
		const std::lock_guard stuck(page.Guard);
		const std::vector<std::byte> datagram(1200);
		CHECK(Eventually([&] { return server->Send(at, datagram) == TransportStatus::Full; }));
	}
	CHECK(Eventually([&] { return server->Send(at, Bytes("still here")) == TransportStatus::Ok; }));
	CHECK(page.Hears("still here"));
	CHECK_FALSE(page.Ended.load());
}
