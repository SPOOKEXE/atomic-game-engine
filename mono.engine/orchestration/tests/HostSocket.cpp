#include <engine/orchestration/HostSocket.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <string>
#include <thread>

TEST_SUITE_ID("engine.orchestration.hostsocket")
TEST_DEPENDS("engine.parallel.processchannel")

namespace host_socket_test {
	using namespace engine::orchestration;
	using engine::parallel::Channel;
	using engine::parallel::ChannelStatus;

	// Runs a step until it answers or ten seconds have gone. The loop is a bound
	// on a broken build and not a wait: loopback answers in the first few turns.
	template <typename Step> bool Eventually(Step step) {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (!step()) {
			if (std::chrono::steady_clock::now() >= deadline) return false;
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		return true;
	}

	std::string At(std::string_view host, uint16_t port) {
		return std::string(host) + ":" + std::to_string(port);
	}
}

using namespace host_socket_test;

TEST_CASE("a dialled host and its listener carry frames and see each other go", "[orchestration]") {
	const std::unique_ptr<HostListener> listener = HostListener::Bind(0);
	REQUIRE(listener != nullptr);
	REQUIRE(listener->Port() != 0);
	REQUIRE(listener->Accept().empty());

	// The port is taken, and saying so is not an exception.
	REQUIRE(HostListener::Bind(listener->Port()) == nullptr);

	std::string error;
	std::unique_ptr<Channel> first = DialHost(At("127.0.0.1", listener->Port()), 10.0, error);
	std::unique_ptr<Channel> second = DialHost(At("localhost", listener->Port()), 10.0, error);
	INFO(error);
	REQUIRE(first != nullptr);
	REQUIRE(second != nullptr);
	REQUIRE(error.empty());

	// One at a time when asked, and the rest wait their turn.
	std::vector<AcceptedSocket> accepted;
	REQUIRE(Eventually([&] {
		accepted = listener->Accept(1);
		return !accepted.empty();
	}));
	REQUIRE(accepted.size() == 1);
	REQUIRE(accepted[0].Address == "127.0.0.1");
	REQUIRE(Eventually([&] { return listener->Accept().size() == 1; }));

	// A frame far past a socket buffer, both ways at once.
	std::vector<std::byte> large(4u * 1024u * 1024u);
	for (size_t index = 0; index < large.size(); ++index) {
		large[index] = static_cast<std::byte>(index * 31);
	}
	Channel &driver = *accepted[0].Channel;
	REQUIRE(first->Send(large) == ChannelStatus::Ok);
	REQUIRE(driver.Send(large) == ChannelStatus::Ok);
	std::vector<std::byte> atDriver;
	std::vector<std::byte> atHost;
	ChannelStatus up = ChannelStatus::Empty;
	ChannelStatus down = ChannelStatus::Empty;
	REQUIRE(Eventually([&] {
		if (up == ChannelStatus::Empty) up = driver.Receive(atDriver);
		if (down == ChannelStatus::Empty) down = first->Receive(atHost);
		return up != ChannelStatus::Empty && down != ChannelStatus::Empty;
	}));
	REQUIRE(up == ChannelStatus::Ok);
	REQUIRE(down == ChannelStatus::Ok);
	REQUIRE((atDriver == large));
	REQUIRE((atHost == large));

	first.reset();
	REQUIRE(Eventually([&] { return !driver.Open(); }));
	REQUIRE(driver.Receive(atDriver) == ChannelStatus::Closed);
}

TEST_CASE("an address that cannot be dialled says why", "[orchestration]") {
	for (const std::string_view bad :
		 {"",
		  "127.0.0.1",
		  "127.0.0.1:",
		  ":7000",
		  "127.0.0.1:0",
		  "127.0.0.1:70000",
		  "127.0.0.1:70x",
		  "::1:7000",
		  "[::1:7000",
		  "[]:7000"}) {
		std::string error;
		REQUIRE(DialHost(bad, 1.0, error) == nullptr);
		INFO(bad);
		REQUIRE(error.find("is not host:port") != std::string::npos);
	}

	// A port nobody listens on, and below the range a dialling socket is given,
	// so this cannot connect to itself.
	std::string error;
	REQUIRE(DialHost("127.0.0.1:1", 10.0, error) == nullptr);
	REQUIRE(error.find("could not connect") != std::string::npos);

	// No time is no attempt.
	error.clear();
	REQUIRE(DialHost("127.0.0.1:1", 0.0, error) == nullptr);
	REQUIRE_FALSE(error.empty());
}

TEST_CASE("an IPv6 host is dialled in brackets", "[orchestration]") {
	const std::unique_ptr<HostListener> listener = HostListener::Bind(0);
	REQUIRE(listener != nullptr);
	std::string error;
	const std::unique_ptr<Channel> host = DialHost(At("[::1]", listener->Port()), 10.0, error);
	if (host == nullptr) {
		SKIP("this machine has no IPv6 loopback: " + error);
	}
	std::vector<AcceptedSocket> accepted;
	REQUIRE(Eventually([&] {
		accepted = listener->Accept();
		return !accepted.empty();
	}));
	REQUIRE(accepted[0].Address == "::1");
}
