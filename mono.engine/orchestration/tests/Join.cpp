#include <engine/orchestration/Join.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <future>
#include <limits>
#include <string>
#include <thread>

TEST_SUITE_ID("engine.orchestration.join")
TEST_DEPENDS("engine.orchestration.sealedchannel")
TEST_DEPENDS("engine.orchestration.hostsocket")

namespace join_test {
	using namespace engine::orchestration;
	using engine::parallel::Channel;
	using engine::parallel::ChannelStatus;

	using Bytes = std::vector<std::byte>;

	HostSecret Secret(uint8_t seed) {
		HostSecret secret{};
		secret.fill(std::byte{seed});
		return secret;
	}

	HostOffer Offer() {
		return {
			.Name = "box-2",
			.Version = "0.27.0",
			.ContentDigest = "sha256:abc",
			.Capacity = 6,
			.Listening = true
		};
	}

	HostWelcome Terms() {
		HostWelcome terms;
		terms.TickRate = 60.0;
		terms.PhysicsTickRate = 120.0;
		terms.ReplicationTickRate = 20.0;
		terms.WallClock = 1.75e9;
		terms.CheckpointSeconds = 2.5;
		terms.CoordinateTicks = true;
		return terms;
	}

	// A driver on loopback and the clock its gate is told.
	struct Driver {
		std::string Address;
		std::optional<HostGate> Gate;
		double Now = 100.0;

		Driver() {
			std::unique_ptr<HostListener> listener = HostListener::Bind(0);
			REQUIRE(listener != nullptr);
			Address = "127.0.0.1:" + std::to_string(listener->Port());
			Gate.emplace(std::move(listener), Secret(1), Terms());
		}

		std::future<std::pair<std::optional<JoinedDriver>, std::string>>
		Join(const HostSecret &secret = Secret(1), double timeoutSeconds = 10.0) {
			return std::async(std::launch::async, [address = Address, secret, timeoutSeconds] {
				std::string error;
				auto joined = JoinDriver(address, secret, Offer(), timeoutSeconds, error);
				return std::pair(std::move(joined), std::move(error));
			});
		}

		// Pumps until an offer arrives. The bound is for a broken build.
		std::optional<JoinRequest> Await() {
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
			while (std::chrono::steady_clock::now() < deadline) {
				std::vector<JoinRequest> arrived = Gate->Pump(Now);
				if (!arrived.empty()) {
					REQUIRE(arrived.size() == 1);
					return std::move(arrived.front());
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			return std::nullopt;
		}

		// A connection that never says anything, and is in a place of its own
		// once this returns: its hello from the gate has arrived.
		std::unique_ptr<Channel> Stranger() {
			std::string error;
			std::unique_ptr<Channel> socket = DialHost(Address, 10.0, error);
			REQUIRE(socket != nullptr);
			REQUIRE(Settles([&] { return socket->Pending() == 1; }));
			return socket;
		}

		// Pumps until something is true, or the bound is reached.
		template <typename Step> bool Settles(Step step) {
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
			while (!step()) {
				if (std::chrono::steady_clock::now() >= deadline) return false;
				REQUIRE(Gate->Pump(Now).empty());
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			return true;
		}
	};
}

using namespace join_test;

TEST_CASE("a host with the secret joins, or is told why not", "[orchestration]") {
	Driver driver;
	Bytes frame;

	auto joining = driver.Join();
	std::optional<JoinRequest> request = driver.Await();
	REQUIRE(request);
	REQUIRE(request->Address == "127.0.0.1");
	REQUIRE(request->Offer.Name == "box-2");
	REQUIRE(request->Offer.Version == "0.27.0");
	REQUIRE(request->Offer.ContentDigest == "sha256:abc");
	REQUIRE(request->Offer.Capacity == 6);
	REQUIRE(request->Offer.Listening);
	REQUIRE(driver.Gate->Welcome(*request));

	auto [joined, error] = joining.get();
	INFO(error);
	REQUIRE(joined);
	REQUIRE(joined->DriverAddress == "127.0.0.1");
	REQUIRE(joined->Terms.Accepted);
	REQUIRE(joined->Terms.Refusal.empty());
	REQUIRE(joined->Terms.ObservedAddress == "127.0.0.1");
	REQUIRE(joined->Terms.TickRate == 60.0);
	REQUIRE(joined->Terms.PhysicsTickRate == 120.0);
	REQUIRE(joined->Terms.ReplicationTickRate == 20.0);
	REQUIRE(joined->Terms.WallClock == 1.75e9);
	REQUIRE(joined->Terms.CheckpointSeconds == 2.5);
	REQUIRE(joined->Terms.CoordinateTicks);
	REQUIRE_FALSE(joined->Terms.Chatter);

	// The same channel then carries whatever the two agree on, and outlives the
	// gate that admitted it.
	driver.Gate.reset();
	const Bytes word(3u * 1024u * 1024u, std::byte{42});
	REQUIRE(request->Channel->Send(word) == ChannelStatus::Ok);
	ChannelStatus status = ChannelStatus::Empty;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (status == ChannelStatus::Empty && std::chrono::steady_clock::now() < deadline) {
		REQUIRE(request->Channel->Open());
		status = joined->Channel->Receive(frame);
	}
	REQUIRE(status == ChannelStatus::Ok);
	REQUIRE((frame == word));

	// Turned away, with a reason longer than the wire allows.
	Driver full;
	joining = full.Join();
	request = full.Await();
	REQUIRE(request);
	full.Gate->Refuse(*request, "the driver is full" + std::string(1000, '.'));
	REQUIRE(request->Channel == nullptr);
	REQUIRE_FALSE(full.Gate->Welcome(*request));
	std::tie(joined, error) = joining.get();
	REQUIRE_FALSE(joined);
	REQUIRE(error.find("refused this host: the driver is full") != std::string::npos);
}

TEST_CASE("a host with another secret never reaches the caller", "[orchestration]") {
	Driver driver;
	auto joining = driver.Join(Secret(2));
	REQUIRE(driver.Settles([&] {
		return joining.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
	}));
	const auto [joined, error] = joining.get();
	REQUIRE_FALSE(joined);
	REQUIRE(error.find("another secret") != std::string::npos);
}

TEST_CASE("strangers hold a bounded number of places until their deadline", "[orchestration]") {
	Driver driver;

	// Every place taken by a connection that says nothing.
	std::vector<std::unique_ptr<Channel>> strangers;
	for (size_t index = 0; index < HostGate::MAXIMUM_PENDING; ++index) {
		strangers.push_back(driver.Stranger());
	}

	// One more gets no hello, because it was never accepted.
	std::string error;
	std::unique_ptr<Channel> waiting = DialHost(driver.Address, 10.0, error);
	REQUIRE(waiting != nullptr);
	driver.Now += HostGate::ADMISSION_SECONDS - 0.5;
	for (int turn = 0; turn < 50; ++turn) {
		REQUIRE(driver.Gate->Pump(driver.Now).empty());
	}
	REQUIRE(waiting->Pending() == 0);
	for (const std::unique_ptr<Channel> &stranger : strangers) {
		REQUIRE(stranger->Open());
	}

	// Past the deadline they go, and the one behind them is let in.
	driver.Now += 1.0;
	REQUIRE(driver.Settles([&] { return waiting->Pending() == 1; }));
	for (const std::unique_ptr<Channel> &stranger : strangers) {
		REQUIRE(driver.Settles([&] { return !stranger->Open(); }));
	}
	REQUIRE(waiting->Open());

	// A stranger that announces a huge frame is dropped at once and takes
	// nothing with it: an honest host still joins.
	REQUIRE(waiting->Send(Bytes(1024u * 1024u)) == ChannelStatus::Ok);
	REQUIRE(driver.Settles([&] { return !waiting->Open(); }));
	auto joining = driver.Join();
	std::optional<JoinRequest> request = driver.Await();
	REQUIRE(request);
	REQUIRE(driver.Gate->Welcome(*request));
	REQUIRE(joining.get().first);
}

TEST_CASE("join messages refuse anything but one whole bounded value", "[orchestration]") {
	const std::optional<Bytes> offer = EncodeOffer(Offer());
	HostWelcome accepted = Terms();
	accepted.Accepted = true;
	accepted.ObservedAddress = "fe80::1%eth0";
	const std::optional<Bytes> welcome = EncodeWelcome(accepted);
	REQUIRE(offer);
	REQUIRE(welcome);
	REQUIRE(DecodeOffer(*offer)->ContentDigest == "sha256:abc");
	REQUIRE(DecodeWelcome(*welcome)->ObservedAddress == "fe80::1%eth0");

	// Every truncation, one byte too many, and each read as the other.
	for (size_t size = 0; size < offer->size(); ++size) {
		REQUIRE_FALSE(DecodeOffer(std::span(*offer).first(size)));
	}
	for (size_t size = 0; size < welcome->size(); ++size) {
		REQUIRE_FALSE(DecodeWelcome(std::span(*welcome).first(size)));
	}
	Bytes longer = *offer;
	longer.push_back(std::byte{0});
	REQUIRE_FALSE(DecodeOffer(longer));
	longer = *welcome;
	longer.push_back(std::byte{0});
	REQUIRE_FALSE(DecodeWelcome(longer));
	REQUIRE_FALSE(DecodeOffer(*welcome));
	REQUIRE_FALSE(DecodeWelcome(*offer));

	// A string at its limit passes and one past it does not, in both codecs.
	// The refused bytes are made by growing a length the encoder wrote.
	HostOffer wide = Offer();
	wide.Name = std::string(HostOffer::MAXIMUM_NAME, 'n');
	std::optional<Bytes> widest = EncodeOffer(wide);
	REQUIRE(widest);
	REQUIRE(DecodeOffer(*widest)->Name == wide.Name);
	(*widest)[1] = static_cast<std::byte>(HostOffer::MAXIMUM_NAME + 1);
	widest->insert(widest->begin() + 5, std::byte{'n'});
	REQUIRE_FALSE(DecodeOffer(*widest));
	wide.Name += 'n';
	REQUIRE_FALSE(EncodeOffer(wide));
	std::string error;
	REQUIRE_FALSE(JoinDriver("127.0.0.1:1", Secret(1), wide, 1.0, error));
	REQUIRE(error.find("size limit") != std::string::npos);
	accepted.Refusal = std::string(HostWelcome::MAXIMUM_REFUSAL + 1, 'r');
	REQUIRE_FALSE(EncodeWelcome(accepted));
	accepted.Refusal.clear();

	// A rate that is not a number, on the way out and on the way in. The five
	// doubles end two bytes before the end.
	for (const double bad : {std::nan(""), std::numeric_limits<double>::infinity()}) {
		HostWelcome broken = accepted;
		broken.CheckpointSeconds = bad;
		REQUIRE_FALSE(EncodeWelcome(broken));
	}
	for (size_t field = 0; field < 5; ++field) {
		Bytes infinite = *welcome;
		const size_t end = infinite.size() - 2 - field * 8;
		infinite[end - 1] = std::byte{0x7F};
		infinite[end - 2] = std::byte{0xF0};
		for (size_t index = 3; index <= 8; ++index) {
			infinite[end - index] = std::byte{0};
		}
		REQUIRE_FALSE(DecodeWelcome(infinite));
	}
}
