#include "Wire.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Protocol.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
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
		// Positions cross quantised, to a millimetre or so.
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
	delta.Components.push_back({Name("world.WorldOrigin"), {ecs::NULL_ENTITY}, bytes.TakeBytes()});
	core::ByteWriter message;
	replication::WriteMessage(message, delta);
	CHECK(wire.Replica_.Receive(wire.Client, message.Bytes()) == replication::ApplyStatus::Malformed);
	CHECK(world::WorldOriginOf(wire.Client).Steps == followed.Steps);
	CHECK(wire.Client.Get<scene::Transform>(local)->Frame.Position == core::Vector3{-27.0f, 0.0f, 16.0f});
}
