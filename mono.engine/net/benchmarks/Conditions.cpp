// What simulating a network costs, by datagram.
//
// **The first pair is the one that has to stay close.** Every build with test
// hooks wraps its socket, so what an unchosen profile costs over the bare
// socket is what each developer's server pays for a tool it is not using.
//
// The rest say how many simulated players one machine can carry before the
// simulation itself is what it is measuring, which is the figure `loadtest` and
// `netlab` are sized against.

#include <engine/net/Conditions.hpp>
#include <engine/net/LossyTransport.hpp>
#include <engine/net/Transport.hpp>
#include <engine/testing/Bench.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.net.bench.conditions")

namespace {
	using namespace engine::net;

	constexpr size_t DATAGRAMS = 10'000;
	constexpr size_t DATAGRAM_BYTES = 1200;

	// Sends every datagram and drains the far end, 100 at a time so neither
	// queue is what is measured. The clock steps 1 ms a batch.
	size_t Cross(Transport &from, Transport &to, double &now) {
		const std::vector<std::byte> bytes(DATAGRAM_BYTES);
		std::vector<std::byte> read;
		size_t arrived = 0;
		for (size_t sent = 0; sent < DATAGRAMS; sent += 100) {
			now += 0.001;
			for (size_t index = 0; index < 100; index++)
				from.Send(to.Local(), bytes);
			while (to.Receive(read).Status == TransportStatus::Ok)
				arrived++;
		}
		return arrived;
	}

	NetworkProfile Profile(std::string_view spec) {
		std::string error;
		const std::optional<NetworkProfile> profile = ParseProfileSpec(spec, {}, error);
		return profile.value_or(NetworkProfile{});
	}

	void Simulated(std::string_view spec) {
		std::vector<std::unique_ptr<Transport>> ends = MakeLoopbackTransport(2);
		double now = 0.0;
		LossSettings settings = SettingsFor(Profile(spec), LinkEnd::Client, 1);
		settings.Now = [&now] { return now; };
		LossyTransport link(std::move(ends[0]), settings);
		engine::testing::Consume(Cross(link, *ends[1], now));
	}
}

BENCH("Bare loopback · 10k datagrams", DATAGRAMS) {
	std::vector<std::unique_ptr<Transport>> ends = MakeLoopbackTransport(2);
	double now = 0.0;
	engine::testing::Consume(Cross(*ends[0], *ends[1], now));
}

BENCH("Wrapped, no profile · 10k datagrams", DATAGRAMS) {
	Simulated("off");
}

BENCH("Delay alone · 10k datagrams", DATAGRAMS) {
	Simulated("off,latency-ms=50");
}

BENCH("Every condition at once · 10k datagrams", DATAGRAMS) {
	Simulated("extreme");
}

BENCH("Deciding alone · 10k datagrams", DATAGRAMS) {
	LinkConditioner link(Profile("extreme").Up, 1);
	for (size_t index = 0; index < DATAGRAMS; index++)
		engine::testing::Consume(link.Offer(DATAGRAM_BYTES, static_cast<double>(index) * 0.0001));
}
