#include <engine/replication/Standby.hpp>

#include <utility>

namespace engine::replication {

	namespace {
		// What a server may say to somebody who only waits.
		constexpr size_t MAXIMUM_HEARD = 64;
	}

	Standby::Standby(
		std::unique_ptr<net::Transport> wire,
		const net::Endpoint &server,
		double nowSeconds,
		const ConnectorSettings &settings,
		std::vector<std::byte> greeting,
		double repeat
	)
		: Nothing("standby"), Greeting(std::move(greeting)), Repeat(repeat) {
		Held.Wire = std::move(wire);
		Held.Link = std::make_unique<Connector>(*Held.Wire, server, nowSeconds, settings);
		Held.Link->OnUserMessage([this](std::span<const std::byte> message) {
			if (Heard.size() < MAXIMUM_HEARD) Heard.emplace_back(message.begin(), message.end());
		});
	}

	void Standby::Pump(double nowSeconds, ecs::Store *world) {
		Held.Link->Poll(world == nullptr ? Nothing : *world, nowSeconds);
		if (world == nullptr && (Held.Link->Joined() || Held.Link->Prefaced())) Early = true;
		if (Held.Link->Admitted() && nowSeconds >= GreetAt && Held.Link->SendUser(Greeting, nowSeconds)) {
			Greeted = true;
			GreetAt = nowSeconds + Repeat;
		}
		Held.Link->Advance(nowSeconds);
	}

	bool Standby::Failed() const {
		return Early || Held.Link->Rejected() || (Held.Link->Admitted() && !Held.Link->Live());
	}

	std::vector<std::vector<std::byte>> Standby::Take() {
		return std::exchange(Heard, {});
	}

	Standby::Opened Standby::Release() {
		Held.Link->OnUserMessage({});
		return std::move(Held);
	}
}
