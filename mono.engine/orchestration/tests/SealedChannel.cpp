#include <engine/orchestration/SealedChannel.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstring>
#include <functional>
#include <string_view>

TEST_SUITE_ID("engine.orchestration.sealedchannel")
TEST_DEPENDS("engine.parallel.channel")
TEST_DEPENDS("engine.net.handshake")
TEST_DEPENDS("engine.net.cipher")
TEST_TIER("fast")

namespace sealed_channel_test {
	using namespace engine::orchestration;
	using engine::net::HandshakeRole;
	using engine::parallel::Channel;
	using engine::parallel::ChannelSettings;
	using engine::parallel::ChannelStatus;
	using engine::parallel::MakeLocalChannel;

	using Bytes = std::vector<std::byte>;

	constexpr size_t HELLO_BYTES = 37;

	Bytes Raw(std::string_view text) {
		Bytes bytes(text.size());
		std::memcpy(bytes.data(), text.data(), text.size());
		return bytes;
	}

	HostSecret Secret(uint8_t seed) {
		HostSecret secret{};
		for (size_t index = 0; index < secret.size(); ++index) {
			secret[index] = static_cast<std::byte>(seed + index * 7);
		}
		return secret;
	}

	// What one end put on the wire, the largest frame it would take from the
	// other, and a chance to change a frame on the way.
	struct Wire {
		std::vector<Bytes> Sent;
		size_t InboundLimit = 0;
		std::function<void(Bytes &)> Tamper;
	};

	// The channel underneath, with somebody in the middle.
	class TappedChannel final : public Channel {
	  public:
		TappedChannel(std::unique_ptr<Channel> inner, Wire &wire) : Inner(std::move(inner)), Tap(wire) {}

		ChannelStatus Send(std::span<const std::byte> frame) override {
			Bytes copy(frame.begin(), frame.end());
			if (Tap.Tamper) Tap.Tamper(copy);
			const ChannelStatus status = Inner->Send(copy);
			if (status == ChannelStatus::Ok) Tap.Sent.push_back(std::move(copy));
			return status;
		}
		ChannelStatus Receive(Bytes &frame) override {
			return Inner->Receive(frame);
		}
		size_t Pending() const override {
			return Inner->Pending();
		}
		size_t PendingBytes() const override {
			return Inner->PendingBytes();
		}
		bool Open() const override {
			return Inner->Open();
		}
		void Close() override {
			Inner->Close();
		}
		void LimitInbound(const ChannelSettings &settings) override {
			Tap.InboundLimit = settings.MaximumFrame;
		}

	  private:
		std::unique_ptr<Channel> Inner;
		Wire &Tap;
	};

	// Both ends in one process, with everything either one sent.
	struct Pair {
		Wire FromHost;
		Wire FromDriver;
		std::unique_ptr<SealedChannel> Host;
		std::unique_ptr<SealedChannel> Driver;

		explicit Pair(
			const HostSecret &hostSecret = Secret(1),
			const HostSecret &driverSecret = Secret(1),
			const ChannelSettings &settings = SealedChannel::CarrierSettings()
		) {
			auto [left, right] = MakeLocalChannel(settings);
			Host = std::make_unique<SealedChannel>(
				std::make_unique<TappedChannel>(std::move(left), FromHost),
				HandshakeRole::Initiator,
				hostSecret
			);
			Driver = std::make_unique<SealedChannel>(
				std::make_unique<TappedChannel>(std::move(right), FromDriver),
				HandshakeRole::Responder,
				driverSecret
			);
		}

		// Enough turns for every handshake message to cross.
		void Settle() {
			for (int turn = 0; turn < 4; ++turn) {
				Host->State();
				Driver->State();
			}
		}
	};

	bool Contains(const Bytes &haystack, const Bytes &needle) {
		return std::ranges::search(haystack, needle).begin() != haystack.end();
	}
}

using namespace sealed_channel_test;

TEST_CASE("two ends with one secret carry sealed frames both ways", "[orchestration]") {
	Pair pair;
	Bytes frame;

	// Nothing leaves before the peer has proved itself.
	REQUIRE(pair.Driver->Send(Raw("early")) == ChannelStatus::Full);
	REQUIRE(pair.Driver->Receive(frame) == ChannelStatus::Empty);
	REQUIRE(pair.Driver->Open());
	REQUIRE(pair.Driver->Pending() == 0);
	REQUIRE(pair.FromDriver.InboundLimit == HELLO_BYTES);

	pair.Settle();
	REQUIRE(pair.FromDriver.InboundLimit == SealedChannel::CarrierSettings().MaximumFrame);
	REQUIRE(pair.FromHost.InboundLimit == SealedChannel::CarrierSettings().MaximumFrame);
	REQUIRE(pair.Host->State() == SealedState::Established);
	REQUIRE(pair.Driver->State() == SealedState::Established);

	const Bytes up = Raw("a plaintext nobody else should read");
	const Bytes down = Raw("and the answer that goes back to it");
	REQUIRE(pair.Host->Send(up) == ChannelStatus::Ok);
	REQUIRE(pair.Host->Send({}) == ChannelStatus::Ok);
	REQUIRE(pair.Host->Send(up) == ChannelStatus::Ok);
	REQUIRE(pair.Driver->Send(down) == ChannelStatus::Ok);

	REQUIRE(pair.Driver->Pending() == 3);
	REQUIRE(pair.Driver->PendingBytes() == 2 * up.size());
	REQUIRE(pair.Driver->Receive(frame) == ChannelStatus::Ok);
	REQUIRE(frame == up);
	REQUIRE(pair.Driver->Receive(frame) == ChannelStatus::Ok);
	REQUIRE(frame.empty());
	REQUIRE(pair.Driver->Receive(frame) == ChannelStatus::Ok);
	REQUIRE(frame == up);
	REQUIRE(pair.Driver->Receive(frame) == ChannelStatus::Empty);
	REQUIRE(pair.Host->Receive(frame) == ChannelStatus::Ok);
	REQUIRE(frame == down);

	// The wire saw none of it, and the same plaintext never looked the same.
	for (const Bytes &sent : pair.FromHost.Sent) {
		REQUIRE_FALSE(Contains(sent, up));
	}
	for (const Bytes &sent : pair.FromDriver.Sent) {
		REQUIRE_FALSE(Contains(sent, down));
	}
	REQUIRE(pair.FromHost.Sent.size() == 5);
	REQUIRE(pair.FromHost.Sent[2] != pair.FromHost.Sent[4]);

	// The largest frame a channel promises still fits once it is sealed.
	Bytes large(Channel::DEFAULT_MAXIMUM_FRAME);
	for (size_t index = 0; index < large.size(); ++index) {
		large[index] = static_cast<std::byte>(index * 31);
	}
	REQUIRE(pair.Host->Send(large) == ChannelStatus::Ok);
	REQUIRE(pair.Driver->Receive(frame) == ChannelStatus::Ok);
	REQUIRE((frame == large));
	large.push_back(std::byte{0});
	REQUIRE(pair.Host->Send(large) == ChannelStatus::TooLarge);
	REQUIRE(pair.Host->Open());

	// Closed and drained, in that order.
	REQUIRE(pair.Host->Send(up) == ChannelStatus::Ok);
	pair.Host->Close();
	REQUIRE_FALSE(pair.Driver->Open());
	REQUIRE(pair.Driver->Receive(frame) == ChannelStatus::Ok);
	REQUIRE(frame == up);
	REQUIRE(pair.Driver->Receive(frame) == ChannelStatus::Closed);
	REQUIRE(pair.Driver->Send(down) == ChannelStatus::Closed);
	REQUIRE(pair.Driver->State() == SealedState::Established);
}

TEST_CASE("a full inner channel delays a sealed frame and never loses one", "[orchestration]") {
	// Room for the handshake, then for two sealed frames at a time.
	ChannelSettings settings;
	settings.Capacity = 160;
	Pair pair(Secret(1), Secret(1), settings);
	pair.Settle();
	REQUIRE(pair.Host->State() == SealedState::Established);

	// Every frame that was taken arrives once and in order, which a counter
	// spent on a refused frame would break at the first one.
	uint8_t sent = 0;
	uint8_t received = 0;
	bool refused = false;
	Bytes frame;
	while (received < 50) {
		while (sent < 50) {
			const ChannelStatus status = pair.Host->Send(Bytes(50, std::byte{sent}));
			if (status == ChannelStatus::Full) {
				refused = true;
				break;
			}
			REQUIRE(status == ChannelStatus::Ok);
			++sent;
		}
		while (pair.Driver->Receive(frame) == ChannelStatus::Ok) {
			REQUIRE(frame == Bytes(50, std::byte{received}));
			++received;
		}
		REQUIRE(pair.Host->Open());
	}
	REQUIRE(refused);
}

TEST_CASE("a peer with another secret is refused and learns nothing", "[orchestration]") {
	Pair pair(Secret(1), Secret(2));
	pair.Settle();

	REQUIRE(pair.Driver->State() == SealedState::Refused);
	REQUIRE(pair.Host->State() == SealedState::Refused);

	// The host proved itself first, and the driver answered with its hello and
	// nothing made from the secret.
	REQUIRE(pair.FromHost.Sent.size() == 2);
	REQUIRE(pair.FromDriver.Sent.size() == 1);
	REQUIRE(pair.FromDriver.Sent[0].size() == HELLO_BYTES);
	REQUIRE(pair.FromDriver.InboundLimit == HELLO_BYTES);

	Bytes frame;
	REQUIRE_FALSE(pair.Host->Open());
	REQUIRE(pair.Host->Send(Raw("x")) == ChannelStatus::Closed);
	REQUIRE(pair.Driver->Receive(frame) == ChannelStatus::Closed);
}

TEST_CASE("a frame or a key changed on the way is refused", "[orchestration]") {
	Bytes frame = Raw("untouched");

	SECTION("a sealed frame") {
		Pair pair;
		pair.Settle();
		pair.FromHost.Tamper = [](Bytes &sealed) { sealed.front() ^= std::byte{1}; };
		REQUIRE(pair.Host->Send(Raw("change me")) == ChannelStatus::Ok);
		REQUIRE(pair.Driver->Receive(frame) == ChannelStatus::Closed);
		REQUIRE(frame == Raw("untouched"));
		REQUIRE(pair.Driver->State() == SealedState::Refused);
		REQUIRE_FALSE(pair.Host->Open());
	}

	SECTION("a sealed frame sent twice") {
		// The counter is implied, so a repeat is a frame under the wrong one.
		Pair pair;
		pair.Settle();
		REQUIRE(pair.Host->Send(Raw("once")) == ChannelStatus::Ok);
		const Bytes captured = pair.FromHost.Sent.back();
		pair.FromHost.Tamper = [captured](Bytes &sealed) { sealed = captured; };
		REQUIRE(pair.Host->Send(Raw("more")) == ChannelStatus::Ok);
		REQUIRE(pair.Driver->Receive(frame) == ChannelStatus::Ok);
		REQUIRE(frame == Raw("once"));
		REQUIRE(pair.Driver->Receive(frame) == ChannelStatus::Closed);
	}

	SECTION("a relay's own key in a hello") {
		// Both ends hold the secret and neither holds the other's key, which is
		// the case the proofs cover the keys for.
		auto [hostInner, relayHost] = MakeLocalChannel(SealedChannel::CarrierSettings());
		auto [driverInner, relayDriver] = MakeLocalChannel(SealedChannel::CarrierSettings());
		SealedChannel host(std::move(hostInner), HandshakeRole::Initiator, Secret(1));
		SealedChannel driver(std::move(driverInner), HandshakeRole::Responder, Secret(1));

		auto relay = engine::net::Handshake::Begin(HandshakeRole::Initiator);
		REQUIRE(relay);
		const auto substitute = [&](Channel &from, Channel &to) {
			Bytes hello;
			REQUIRE(from.Receive(hello) == ChannelStatus::Ok);
			REQUIRE(hello.size() == HELLO_BYTES);
			std::ranges::copy(relay->Message(), hello.begin() + 5);
			REQUIRE(to.Send(hello) == ChannelStatus::Ok);
		};
		substitute(*relayHost, *relayDriver);
		substitute(*relayDriver, *relayHost);

		REQUIRE(host.State() == SealedState::Handshaking);
		Bytes proof;
		REQUIRE(relayHost->Receive(proof) == ChannelStatus::Ok);
		REQUIRE(relayDriver->Send(proof) == ChannelStatus::Ok);
		REQUIRE(driver.State() == SealedState::Refused);
	}
}

TEST_CASE("a peer that does not speak the protocol is refused", "[orchestration]") {
	// A well-formed hello, for the cases that spoil one part of it.
	Bytes hello;
	{
		auto [inner, peer] = MakeLocalChannel();
		SealedChannel channel(std::move(inner), HandshakeRole::Initiator, Secret(1));
		REQUIRE(peer->Receive(hello) == ChannelStatus::Ok);
		REQUIRE(hello.size() == HELLO_BYTES);
	}

	Bytes magic = hello;
	magic[0] ^= std::byte{1};
	Bytes version = hello;
	version[4] ^= std::byte{1};
	Bytes lowOrder = hello;
	std::fill(lowOrder.begin() + 5, lowOrder.end(), std::byte{0});
	const Bytes cut(hello.begin(), hello.end() - 1);

	for (const Bytes &first : {Bytes{}, Raw("GET / HTTP/1.1\r\n\r\n"), magic, version, lowOrder, cut}) {
		auto [inner, peer] = MakeLocalChannel();
		SealedChannel channel(std::move(inner), HandshakeRole::Responder, Secret(1));
		REQUIRE(channel.State() == SealedState::Handshaking);
		REQUIRE(peer->Send(first) == ChannelStatus::Ok);
		REQUIRE(channel.State() == SealedState::Refused);
		REQUIRE_FALSE(peer->Open());
	}

	// A hello that is right, then a proof that is noise.
	auto [inner, peer] = MakeLocalChannel();
	SealedChannel channel(std::move(inner), HandshakeRole::Responder, Secret(1));
	REQUIRE(peer->Send(hello) == ChannelStatus::Ok);
	REQUIRE(channel.State() == SealedState::Handshaking);
	REQUIRE(peer->Send(Bytes(32, std::byte{7})) == ChannelStatus::Ok);
	REQUIRE(channel.State() == SealedState::Refused);

	// Closing early, from either side, ends it too.
	auto [left, right] = MakeLocalChannel();
	SealedChannel abandoned(std::move(left), HandshakeRole::Responder, Secret(1));
	right->Close();
	REQUIRE(abandoned.State() == SealedState::Refused);
	SealedChannel nothing(nullptr, HandshakeRole::Initiator, Secret(1));
	REQUIRE(nothing.State() == SealedState::Refused);
	REQUIRE_FALSE(nothing.Open());
}
