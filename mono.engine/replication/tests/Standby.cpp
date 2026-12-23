// A second connection that is held ready, and becomes the only one.

#include "Noise.hpp"
#include "Wire.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/net/Transport.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/replication/Listener.hpp>
#include <engine/replication/Standby.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.replication.standby")
TEST_DEPENDS("engine.replication.quicwire")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::replication::ClientId;
using engine::replication::Connector;
using engine::replication::Input;
using engine::replication::Listener;
using engine::replication::Standby;

using namespace replication_wire;

namespace {
	std::vector<std::byte> Bytes(std::string_view text) {
		std::vector<std::byte> bytes;
		for (const char character : text)
			bytes.push_back(static_cast<std::byte>(character));
		return bytes;
	}

	// One host of the world, which sends it to nobody before it is opened.
	struct Host {
		std::unique_ptr<engine::net::Transport> Wire;
		Store World{"host"};
		std::unique_ptr<Listener> Server;
		std::vector<std::vector<std::byte>> Heard;
		std::vector<uint64_t> Used;
		ClientId Client;
		bool Open = false;

		explicit Host(std::unique_ptr<engine::net::Transport> wire) : Wire(std::move(wire)) {
			Server = std::make_unique<Listener>(*Wire);
			Server->Authority().Replicate(Name("endtoend_test.Spot"));
			Server->Authority().SetJoinReady([this](ClientId, const Store &) { return Open; });
			Server->SetWithheld([this](ClientId) { return !Open; });
			Server->OnUserMessage([this](ClientId client, std::span<const std::byte> message) {
				Client = client;
				Heard.emplace_back(message.begin(), message.end());
			});
		}
		void Tick(uint64_t tick, double now) {
			Server->Poll(now);
			Server->Publish(World, tick, now);
			for (const auto &submission : Server->Inputs())
				for (const auto &input : submission.Inputs)
					Used.push_back(input.Tick);
			Server->ClearInputs();
			Server->Advance(now);
		}
	};
}

TEST_CASE(
	"a client goes on at another host with the replica and the inputs it has", "[replication][shards]"
) {
	RegisterTypes();
	auto ends = engine::net::MakeLoopbackTransport(4);
	Host first(std::move(ends[0]));
	Host second(std::move(ends[1]));
	first.Open = true;
	// Both send the player, and each has something of its own.
	const Entity player = first.World.Create();
	const Entity left = first.World.Create();
	const Entity right{player.Id + 40};
	REQUIRE(second.World.CreateAt(right));
	first.World.Set(player, Spot{1.0f, 0.0f});
	first.World.Set(left, Spot{2.0f, 0.0f});
	REQUIRE(second.World.CreateAt(player));
	second.World.Set(player, Spot{3.0f, 0.0f});
	second.World.Set(right, Spot{4.0f, 0.0f});

	double now = 0.0;
	uint64_t tick = 0;
	auto wire = std::move(ends[2]);
	Store replica{"replica"};
	auto link = std::make_unique<Connector>(*wire, first.Wire->Local(), now);
	auto standby = std::make_unique<Standby>(
		std::move(ends[3]),
		second.Wire->Local(),
		now,
		engine::replication::ConnectorSettings{},
		Bytes("waits"),
		0.5
	);
	const auto run = [&](int ticks, bool claimed) {
		for (int step = 0; step < ticks; step++) {
			now += 1.0 / 60.0;
			tick++;
			link->Poll(replica, now);
			if (standby) standby->Pump(now, claimed ? &replica : nullptr);
			first.Tick(tick, now);
			second.Tick(tick, now);
			link->Advance(now);
		}
	};
	run(120, false);
	REQUIRE(link->Admitted());
	REQUIRE(standby->Ready());
	// It said so again and again, and was sent none of the world.
	CHECK(second.Heard.size() >= 2);
	CHECK(second.Heard.front() == Bytes("waits"));
	CHECK(replica.Alive(left));
	CHECK_FALSE(replica.Alive(right));

	// What the first host did not use goes to the second one, and nothing twice.
	for (uint64_t input = 1; input <= 6; input++)
		REQUIRE(link->Submit(input, Bytes("walk"), now));
	second.Open = true;
	REQUIRE(standby->Send(Bytes("claim"), now));
	run(2, true);
	REQUIRE_FALSE(standby->Failed());
	REQUIRE(second.Server->SendTo(second.Client, Bytes("yours"), now));
	run(20, true);
	const auto heard = standby->Take();
	REQUIRE(heard.size() == 1);
	CHECK(heard.front() == Bytes("yours"));
	auto opened = standby->Release();
	standby.reset();
	std::vector<Input> carried;
	for (uint64_t input = 4; input <= 6; input++)
		carried.push_back({input, Bytes("walk")});
	auto backwards = carried;
	std::swap(backwards.front(), backwards.back());
	CHECK_FALSE(opened.Link->ResumeInputs(backwards, 3));
	CHECK_FALSE(opened.Link->ResumeInputs(carried, 4));
	REQUIRE(opened.Link->ResumeInputs(carried, 3));
	CHECK_FALSE(opened.Link->ResumeInputs(carried, 3));
	link->Disconnect(now);
	link = std::move(opened.Link);
	wire = std::move(opened.Wire);
	REQUIRE(link->Submit(7, Bytes("walk"), now));
	run(40, true);
	CHECK(second.Used == std::vector<uint64_t>{4, 5, 6, 7});
	// It is the same instance, as the second host has it.
	CHECK(replica.Get<Spot>(player)->X == 3.0f);
	CHECK(replica.Alive(right));
	CHECK_FALSE(replica.Alive(left));
}

TEST_CASE(
	"messages held for one host are heard at the next, and none is lost or turned", "[replication][shards]"
) {
	RegisterTypes();
	auto ends = engine::net::MakeLoopbackTransport(4);
	Host first(std::move(ends[0]));
	Host second(std::move(ends[1]));
	// Open from the start: this is about the messages and not the claim.
	first.Open = true;
	second.Open = true;
	const Entity here = first.World.Create();
	first.World.Set(here, Spot{1.0f, 0.0f});
	REQUIRE(second.World.CreateAt(here));
	second.World.Set(here, Spot{2.0f, 0.0f});

	double now = 0.0;
	uint64_t tick = 0;
	Store replica{"replica"};
	Connector old(*ends[2], first.Wire->Local(), now);
	std::vector<std::vector<std::byte>> heard;
	const auto hear = [&heard](std::span<const std::byte> bytes) {
		heard.emplace_back(bytes.begin(), bytes.end());
	};
	old.OnUserMessage(hear);
	const auto tickOld = [&] {
		now += 1.0 / 60.0;
		old.Poll(replica, now);
		first.Tick(++tick, now);
		old.Advance(now);
	};
	for (int step = 0; step < 240 && !old.Joined(); step++)
		tickOld();
	REQUIRE(old.Joined());
	REQUIRE(first.Server->Links().size() == 1);
	const ClientId client = first.Server->Links().front().Client;

	// More than one tick has room for, so what is said after it has to wait.
	for (int index = 0; index < 30000; index++)
		first.World.Set(first.World.Create(), Spot{static_cast<float>(index), 0.0f});
	std::vector<std::vector<std::byte>> said;
	for (int number = 0; number < 3; number++) {
		tickOld();
		said.push_back(Bytes("said" + std::to_string(number)));
		REQUIRE(first.Server->SendAfterWorld(client, said.back(), now));
		first.Server->Advance(now);
	}
	// The rest of the world does not come, and what was said does.
	for (int step = 0; step < 60; step++) {
		now += 1.0 / 60.0;
		old.Poll(replica, now);
		old.Advance(now);
		first.Server->Poll(now);
		first.Server->Advance(now);
	}
	CHECK(heard.empty());
	auto held = old.TakeHeld();
	REQUIRE(held == said);
	CHECK(old.TakeHeld().empty());

	Connector next(*ends[3], second.Wire->Local(), now);
	next.OnUserMessage(hear);
	Store fresh{"fresh"};
	const auto tickNew = [&] {
		now += 1.0 / 60.0;
		next.Poll(fresh, now);
		second.Tick(++tick, now);
		next.Advance(now);
	};
	next.Resume(std::move(held), now);
	for (int step = 0; step < 240 && !next.Joined(); step++)
		tickNew();
	REQUIRE(next.Joined());
	REQUIRE(second.Server->Links().size() == 1);
	const ClientId there = second.Server->Links().front().Client;
	said.push_back(Bytes("there"));
	REQUIRE(second.Server->SendAfterWorld(there, said.back(), now));
	for (int step = 0; step < 60; step++)
		tickNew();
	CHECK(heard == said);
	CHECK(next.Live());
	CHECK(next.ReplicaStats().Held == 0);
}

TEST_CASE("a standby that is sent a world before it has one is of no use", "[replication][shards]") {
	RegisterTypes();
	auto ends = engine::net::MakeLoopbackTransport(2);
	Host host(std::move(ends[0]));
	host.Open = true;
	host.World.Set(host.World.Create(), Spot{1.0f, 0.0f});
	Standby standby(std::move(ends[1]), host.Wire->Local(), 0.0, {}, Bytes("waits"), 0.5);
	double now = 0.0;
	for (uint64_t tick = 1; tick <= 120; tick++) {
		now += 1.0 / 60.0;
		standby.Pump(now);
		host.Tick(tick, now);
	}
	CHECK(standby.Failed());
	CHECK_FALSE(standby.Ready());
}
