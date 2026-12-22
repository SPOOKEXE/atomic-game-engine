// A whole client and server under a bad network, run twice.
//
// The network lab rests on this: with the clock passed in, one seed and one
// profile, the two runs are the same run. What is compared is every datagram's
// time, direction and size, and every value the client holds after every tick.
//
// The bytes of a sealed datagram are not compared and cannot be: keys and
// connection ids are drawn from the operating system on every run, and a cipher
// that repeated them would be broken.

#include "Wire.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/net/LossyTransport.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/replication/Listener.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <memory>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.replication.reproduction")
TEST_DEPENDS("engine.net.lossytransport")
TEST_DEPENDS("engine.replication.negotiation")

using namespace replication_wire;
using namespace engine;

namespace reproduction_test {
	// Writes down what the far end sent, when, and how big it was.
	class Witness final : public net::Transport {
	  public:
		Witness(
			std::unique_ptr<Transport> beneath,
			char direction,
			const double &now,
			std::vector<std::string> &log
		)
			: Inner(std::move(beneath)), Direction(direction), Now(now), Log(log) {}

		net::TransportStatus Send(const net::Endpoint &to, std::span<const std::byte> datagram) override {
			Log.push_back(Direction + std::to_string(Now) + " " + std::to_string(datagram.size()));
			return Inner->Send(to, datagram);
		}
		Inbound Receive(std::vector<std::byte> &datagram) override {
			return Inner->Receive(datagram);
		}
		net::Endpoint Local() const override {
			return Inner->Local();
		}
		bool Open() const override {
			return Inner->Open();
		}
		void Close() override {
			Inner->Close();
		}

	  private:
		std::unique_ptr<Transport> Inner;
		char Direction;
		const double &Now;
		std::vector<std::string> &Log;
	};

	struct Outcome {
		std::vector<std::string> Log;
		net::LossStatistics Up;
		net::LossStatistics Down;
		bool Joined = false;
		uint64_t Applied = 0;
	};

	// Twenty seconds of forty moving entities, some made and destroyed, over
	// `profile`. Both directions of the profile are on the client's end.
	Outcome Run(net::WireMode wire, const net::NetworkProfile &profile, uint32_t seed) {
		RegisterTypes();
		Outcome outcome;
		double now = 0.0;
		auto ends = net::MakeLoopbackTransport(2);
		REQUIRE(ends.size() == 2);

		net::LossSettings conditions = net::SettingsFor(profile, net::LinkEnd::Client, seed);
		conditions.Now = [&now] { return now; };
		Witness serverEnd(std::move(ends[0]), 'd', now, outcome.Log);
		net::LossyTransport clientEnd(
			std::make_unique<Witness>(std::move(ends[1]), 'u', now, outcome.Log), conditions
		);

		replication::ListenerSettings serving;
		serving.Wire = wire;
		serving.Quic.Connection.Tls.Seed.fill(std::byte{7});
		serving.Quic.Connection.Tls.HasSeed = true;
		serving.Quic.Connection.ScheduleSeed = 1;
		replication::Listener server(serverEnd, serving);
		server.Authority().Replicate(core::Name("endtoend_test.Spot"));

		replication::ConnectorSettings joining;
		joining.Quic.Connection.ScheduleSeed = 2;
		replication::Connector client(clientEnd, serverEnd.Local(), now, joining);

		ecs::Store world("server");
		ecs::Store replica("client");
		world.Observe<Spot>();
		std::vector<ecs::Entity> entities;
		for (int index = 0; index < 40; index++) {
			entities.push_back(world.Create());
			world.Set(entities.back(), Spot{static_cast<float>(index), 0.0f});
		}

		for (uint64_t tick = 1; tick <= 600; tick++) {
			now = static_cast<double>(tick) / 30.0;
			for (size_t index = 0; index < entities.size(); index++)
				world.Set(entities[index], Spot{static_cast<float>(tick), static_cast<float>(index)});
			if (tick % 20 == 0) {
				world.Destroy(entities.front());
				entities.erase(entities.begin());
				entities.push_back(world.Create());
				world.Set(entities.back(), Spot{0.0f, static_cast<float>(tick)});
			}
			server.Poll(now);
			server.Publish(world, tick, now);
			server.Advance(now);
			world.ClearChanges();
			client.Poll(replica, now);
			client.Advance(now);

			std::string held = std::to_string(client.Applied()) + ":";
			replica.EachEntity([&](ecs::Entity entity) {
				const Spot *spot = replica.Get<Spot>(entity);
				if (spot == nullptr) return;
				held += std::to_string(entity.Id) + "=" + std::to_string(spot->X) + "," +
						std::to_string(spot->Y) + " ";
			});
			outcome.Log.push_back(std::move(held));
		}
		outcome.Up = clientEnd.OutboundStats();
		outcome.Down = clientEnd.Stats();
		outcome.Joined = client.Joined();
		outcome.Applied = client.Applied();
		return outcome;
	}

	// The first line two runs disagree on, or the length when they agree.
	size_t Agreement(const std::vector<std::string> &left, const std::vector<std::string> &right) {
		size_t index = 0;
		while (index < left.size() && index < right.size() && left[index] == right[index])
			index++;
		return index;
	}
}

using namespace reproduction_test;

TEST_CASE("a client and a server under one seed and one profile run the same twice", "[replication][lab]") {
	const net::WireMode wire = GENERATE(net::WireMode::Datagram, net::WireMode::Quic);
	INFO("wire " << static_cast<int>(wire));
	for (const net::NetworkProfile &profile : net::PresetProfiles()) {
		INFO(profile.Name);
		const Outcome first = Run(wire, profile, 11);
		const Outcome second = Run(wire, profile, 11);
		const size_t agreed = Agreement(first.Log, second.Log);
		INFO("first difference at line " << agreed << " of " << first.Log.size());
		if (agreed < first.Log.size() && agreed < second.Log.size()) {
			INFO("one: " << first.Log[agreed].substr(0, 200));
			INFO("two: " << second.Log[agreed].substr(0, 200));
			CHECK(first.Log[agreed] == second.Log[agreed]);
		}
		CHECK(first.Log.size() == second.Log.size());
		CHECK(agreed == first.Log.size());
		CHECK(first.Joined);
		if (profile.Name == "extreme") {
			const Outcome other = Run(wire, profile, 12);
			CHECK(Agreement(first.Log, other.Log) < first.Log.size());
			CHECK(first.Down.Dropped > 0);
			CHECK(first.Up.Dropped > 0);
		}
	}
}
