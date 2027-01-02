#include "Wire.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Protocol.hpp>
#include <engine/replication/SnapshotBuffer.hpp>
#include <engine/replication/Submission.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Wire.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.replication.worldorigin")

using namespace engine;
using core::Name;
using ecs::Entity;

TEST_CASE("a replica moves with its authority's origin", "[replication][world-origin]") {
	scene::RegisterSceneComponents();
	replication_wire::Wire wire;
	wire.Authority_.Replicate(Name("scene.Transform"), replication::ChangeDetection::Observed);
	wire.Authority_.Replicate(Name("world.WorldOrigin"), replication::ChangeDetection::Observed, true);
	wire.Server.Observe<scene::Transform>();
	wire.Server.Observe<world::WorldOrigin>();
	world::WorldOrigin origin;
	origin.Step = 16.0f;
	wire.Server.SetResource(origin);
	std::vector<Entity> parts;
	for (const float x : {3.0f, 20.0f, 40.5f}) {
		parts.push_back(wire.Server.Create());
		wire.Server.Set(parts.back(), scene::Transform{core::CFrame(core::Vector3{x, 1.0f, -2.0f})});
	}
	REQUIRE(wire.Join());
	REQUIRE(world::WorldOriginOf(wire.Client).Step == 16.0f);
	// Something only the client holds, which no delta will ever resend.
	const Entity local = wire.Client.CreatePredicted();
	wire.Client.Set(local, scene::Transform{core::CFrame(core::Vector3{5.0f, 0.0f, 0.0f})});

	REQUIRE(world::ShiftWorldOrigin(wire.Server, {2, 0, -1}));
	for (int tick = 0; tick < 64 && world::WorldOriginOf(wire.Client).Steps[0] != 2; tick++)
		wire.Tick();
	const world::WorldOrigin followed = world::WorldOriginOf(wire.Client);
	CHECK(followed.Steps == std::array<int64_t, 3>{2, 0, -1});
	for (const Entity part : parts) {
		REQUIRE(wire.Client.Get<scene::Transform>(part) != nullptr);
		// Positions cross quantised.
		const core::Vector3 apart = wire.Client.Get<scene::Transform>(part)->Frame.Position -
									wire.Server.Get<scene::Transform>(part)->Frame.Position;
		CHECK(apart.Magnitude() < 0.01f);
	}
	CHECK(
		wire.Server.Get<scene::Transform>(parts.front())->Frame.Position == core::Vector3{-29.0f, 1.0f, 14.0f}
	);
	CHECK(wire.Client.Get<scene::Transform>(local)->Frame.Position == core::Vector3{-27.0f, 0.0f, 16.0f});

	// An origin whose step is not a power of two is malformed, and nothing
	// moves.
	core::ByteWriter bytes;
	for (const int64_t axis : {int64_t{9}, int64_t{0}, int64_t{0}})
		bytes.WriteInt64(axis);
	bytes.WriteFloat(12.0f);
	bytes.WriteFloat(0.0f);
	bytes.WriteFloat(0.0f);
	bytes.WriteUInt32(0);
	replication::Delta delta;
	delta.Tick = wire.Tick_ + 10;
	delta.Origin = replication::OriginOf(wire.Client);
	delta.Components.push_back({Name("world.WorldOrigin"), {ecs::NULL_ENTITY}, bytes.TakeBytes()});
	core::ByteWriter message;
	replication::WriteMessage(message, delta);
	CHECK(wire.Replica_.Receive(wire.Client, message.Bytes()) == replication::ApplyStatus::Malformed);
	CHECK(world::WorldOriginOf(wire.Client).Steps == followed.Steps);
	CHECK(wire.Client.Get<scene::Transform>(local)->Frame.Position == core::Vector3{-27.0f, 0.0f, 16.0f});
}

TEST_CASE("a position and the origin it is relative to arrive together", "[replication][world-origin]") {
	scene::RegisterSceneComponents();
	// Few rows a tick, many of them lost, so positions of one tick land on
	// several, and the origin's own row seldom comes with them.
	replication::AuthoritySettings narrow;
	narrow.ChunkBytes = 400;
	narrow.BytesPerTick = 800;
	narrow.ChunksPerTick = 1;
	net::LossSettings lossy;
	lossy.Inbound.LossChance = 0.3f;
	replication_wire::Wire wire({}, narrow, lossy);
	wire.Authority_.Replicate(Name("scene.Transform"), replication::ChangeDetection::Observed);
	wire.Authority_.Replicate(Name("world.WorldOrigin"), replication::ChangeDetection::Observed, true);
	wire.Server.Observe<scene::Transform>();
	wire.Server.Observe<world::WorldOrigin>();
	world::WorldOrigin origin;
	origin.Step = 16.0f;
	wire.Server.SetResource(origin);
	std::vector<std::pair<Entity, core::Vector3>> parts;
	for (int index = 0; index < 120; index++) {
		const core::Vector3 at{static_cast<float>(index) * 1.25f, 2.0f, static_cast<float>(index % 7)};
		parts.emplace_back(wire.Server.Create(), at);
		wire.Server.Set(parts.back().first, scene::Transform{core::CFrame(at)});
	}

	// Nothing moves but the origin, so whatever has arrived, a part is in its
	// place or is not there yet. The join is split by moves too.
	const auto worst = [&] {
		double most = 0.0;
		for (const auto &[part, at] : parts) {
			const auto *held = wire.Client.Get<scene::Transform>(part);
			if (held == nullptr) continue;
			const world::WorldPoint point = world::WorldPointOf(wire.Client, held->Frame.Position);
			most = std::max(
				{most, std::abs(point.X - at.X), std::abs(point.Y - at.Y), std::abs(point.Z - at.Z)}
			);
		}
		return most;
	};
	const std::array<std::array<int64_t, 3>, 4> moves{{{3, 0, -1}, {-5, 1, 0}, {40, 0, 2}, {-38, -1, -1}}};
	size_t moved = 0;
	double apart = 0.0;
	for (int tick = 0; tick < 400; tick++) {
		if (tick < 300 && tick % 3 == 1) REQUIRE(world::ShiftWorldOrigin(wire.Server, moves[moved++ % 4]));
		wire.Tick();
		apart = std::max(apart, worst());
	}
	CHECK(wire.Replica_.Joined());
	// A position crosses to three centimetres.
	CHECK(apart < 0.04);
	CHECK(world::WorldOriginOf(wire.Client).Steps == world::WorldOriginOf(wire.Server).Steps);
	for (const auto &[part, at] : parts)
		CHECK(wire.Client.Get<scene::Transform>(part) != nullptr);
}

TEST_CASE("what is far from the origin arrives where it is", "[replication][world-origin]") {
	scene::RegisterSceneComponents();
	const float loss = GENERATE(0.0f, 0.3f);
	const bool poses = GENERATE(true, false);
	CAPTURE(loss, poses);
	net::LossSettings lossy;
	lossy.Inbound.LossChance = loss;
	replication_wire::Wire wire({}, {}, lossy);
	wire.Replica_.SetAcceptPoses(poses);
	wire.Authority_.Replicate(Name("scene.Transform"), replication::ChangeDetection::Observed);
	wire.Authority_.Replicate(Name("world.WorldOrigin"), replication::ChangeDetection::Observed, true);
	wire.Server.Observe<scene::Transform>();
	wire.Server.Observe<world::WorldOrigin>();
	const auto add = [&](const core::Vector3 &at) {
		const Entity part = wire.Server.Create();
		wire.Server.Set(part, scene::Transform{core::CFrame(at)});
		return part;
	};
	// Two that are out there before anybody joins, and one that stays near.
	const Entity still = add({3000.25f, -2500.5f, 7.0f});
	const Entity corner = add({-60'000.0f, 12.0f, 2049.0f});
	const Entity near = add({10.0f, 1.0f, 0.0f});
	const Entity walker = add({1990.0f, 1.0f, -30.0f});
	REQUIRE(wire.Join());

	const auto held = [&](Entity part) { return wire.Client.Get<scene::Transform>(part)->Frame.Position; };
	const auto truth = [&](Entity part) { return wire.Server.Get<scene::Transform>(part)->Frame.Position; };
	REQUIRE(wire.Client.Get<scene::Transform>(still) != nullptr);
	CHECK(held(still) == core::Vector3{3000.25f, -2500.5f, 7.0f});
	CHECK(held(corner) == core::Vector3{-60'000.0f, 12.0f, 2049.0f});

	// Over the edge of the grid and home again, twice, with another in step
	// beside the origin. Nothing the client shows is ever off the walked line.
	const float slack = scene::WIRE_POSITION_ERROR_METRES;
	float worst = 0.0f;
	float farthest = 0.0f;
	const auto walk = [&](int tick) {
		const float x = 2000.0f + 1100.0f * std::sin(static_cast<float>(tick) * 0.05f);
		wire.Server.Set(walker, scene::Transform{core::CFrame(core::Vector3{x, 1.0f, -30.0f})});
		wire.Server.Set(near, scene::Transform{core::CFrame(core::Vector3{x - 2000.0f, 1.0f, 0.0f})});
	};
	for (int tick = 0; tick < 250; tick++) {
		walk(tick);
		wire.Tick();
		if (loss == 0.0f && tick > 4) worst = std::max(worst, std::abs(held(walker).X - truth(walker).X));
		worst = std::max(worst, std::abs(held(walker).Z + 30.0f));
		farthest = std::max(farthest, held(walker).X);
	}
	CHECK(worst <= slack);
	CHECK(farthest > 3050.0f);
	// It stops out there, and the last place sent is the one held.
	walk(32);
	for (int tick = 0; tick < 60; tick++)
		wire.Tick();
	CHECK(truth(walker).X > 3000.0f);
	CHECK(held(walker) == truth(walker));
	CHECK(std::abs(held(near).X - truth(near).X) <= slack);

	// The origin goes out to it, and what was near is the far one.
	REQUIRE(world::ShiftWorldOrigin(wire.Server, {4, 0, 0}));
	for (int tick = 0; tick < 60; tick++)
		wire.Tick();
	CHECK(truth(near).X < -scene::WIRE_POSITION_HALF_EXTENT_METRES);
	for (const Entity part : {still, corner, near, walker})
		CHECK((held(part) - truth(part)).Magnitude() <= 2.0f * slack);
}

TEST_CASE("a claim from before the origin moved is where its sender meant", "[replication][world-origin]") {
	scene::RegisterSceneComponents();
	const std::array<Name, 2> state{Name("scene.Transform"), Name("scene.Motion")};
	ecs::Store owner("replication.origin.owner");
	ecs::Store server("replication.origin.server");
	const Entity body = server.Create();
	owner.CreateAt(body);
	world::WorldOrigin origin;
	origin.Step = 16.0f;
	server.SetResource(origin);
	owner.SetResource(origin);
	server.Set(body, scene::Transform{});
	owner.Set(body, scene::Transform{core::CFrame(core::Vector3{4.0f, 1.0f, 0.0f})});
	owner.Set(body, scene::Motion{});
	replication::Authority authority;
	for (const Name name : state)
		authority.Replicate(name);
	authority.SetOwnership([](replication::ClientId, Entity, const ecs::Store &) { return true; });
	const replication::ClientId client = authority.Admit();
	const auto claim = [&](uint64_t tick, const std::function<void(replication::Delta &)> &edit = {}) {
		replication::Delta delta = replication::BuildSubmission(owner, tick, std::array{body}, state);
		if (edit) edit(delta);
		core::ByteWriter writer;
		replication::WriteMessage(writer, delta);
		return authority.Receive(client, writer.Bytes()) &&
			   authority.ApplySubmitted(client, server) == replication::ApplyStatus::Ok;
	};
	const auto place = [&] {
		return world::WorldPointOf(server, server.Get<scene::Transform>(body)->Frame.Position);
	};

	// The server has moved and the owner has not heard.
	REQUIRE(world::ShiftWorldOrigin(server, {10, 0, -2}));
	REQUIRE(claim(1));
	CHECK(std::abs(place().X - 4.0) < 0.01);
	CHECK(std::abs(place().Z) < 0.01);
	// It hears, and the next claim is in the server's own terms.
	REQUIRE(world::ShiftWorldOrigin(owner, {10, 0, -2}));
	REQUIRE(claim(2));
	CHECK(std::abs(place().X - 4.0) < 0.01);
	CHECK(std::abs(place().Z) < 0.01);

	// A claim from 3 km away is 3 km away.
	const core::Vector3 home = owner.Get<scene::Transform>(body)->Frame.Position;
	owner.Set(body, scene::Transform{core::CFrame(home + core::Vector3{3000.0f, 0.0f, 0.0f})});
	REQUIRE(claim(3));
	CHECK(std::abs(place().X - 3004.0) < 0.01);
	owner.Set(body, scene::Transform{core::CFrame(home)});
	REQUIRE(claim(4));

	// Steps of another size name a world that is not this one.
	const uint64_t refused = authority.Stats().Refused;
	REQUIRE(claim(5, [](replication::Delta &delta) { delta.Origin.Step = 32.0f; }));
	CHECK(authority.Stats().Refused == refused + 1);
	CHECK(std::abs(place().X - 4.0) < 0.01);

	// An origin no world has is not a message.
	for (const float step : {12.0f, 0.0f, std::numeric_limits<float>::quiet_NaN()})
		CHECK_FALSE(claim(6, [step](replication::Delta &delta) { delta.Origin.Step = step; }));
	CHECK_FALSE(claim(6, [](replication::Delta &delta) {
		delta.Origin.Steps[1] = std::numeric_limits<int64_t>::min();
	}));
}

TEST_CASE(
	"what is drawn between two ticks does not cross the distance the origin moved",
	"[replication][world-origin]"
) {
	replication::RegisterReplicationComponents();
	ecs::Store store("replication.origin.buffer");
	world::WorldOrigin origin;
	origin.Step = 16.0f;
	store.SetResource(origin);
	replication::InterpolationSettings settings;
	settings.DelayTicks = 1.0;
	store.SetResource(replication::SnapshotBuffer(settings));
	const Entity part = store.Create();
	float drawn = 0.0f;
	for (uint64_t tick = 1; tick <= 20; tick++) {
		if (tick == 10) REQUIRE(world::ShiftWorldOrigin(store, {1, 0, 0}));
		auto *buffer = store.ResourceMutable<replication::SnapshotBuffer>();
		const float moved = tick >= 10 ? -16.0f : 0.0f;
		buffer->RecordTick(tick);
		buffer->Record(
			tick, part, core::CFrame(core::Vector3{0.1f * static_cast<float>(tick) + moved, 0.0f, 0.0f})
		);
		for (int frame = 0; frame < 2; frame++) {
			buffer->Advance(1.0 / 120.0);
			const auto pose = buffer->Sample(part);
			REQUIRE(pose);
			// In the world it goes forward and never jumps.
			const float at = pose->Position.X - moved;
			CHECK(at >= drawn - 1e-3f);
			CHECK(at < 0.1f * static_cast<float>(tick) + 0.2f);
			drawn = at;
		}
	}
	CHECK(drawn > 1.5f);
}
