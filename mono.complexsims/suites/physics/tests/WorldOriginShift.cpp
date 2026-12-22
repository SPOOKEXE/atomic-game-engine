// What physics holds in world space beside the bodies themselves, across a
// shift: the world end of a joint, and a body part way through a wormhole.
// Each runs twice, once with the origin moved in the middle.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <vector>

TEST_SUITE_ID("engine.physics.worldoriginshift")
TEST_DEPENDS("engine.physics.joints")

using namespace engine;
using core::CFrame;
using core::Name;
using core::Vector3;
using ecs::Entity;

namespace {
	// Where an entity is, whatever the origin.
	Vector3 PlaceOf(const ecs::Store &store, Entity entity) {
		const auto at = world::WorldPointOf(store, store.Get<scene::Transform>(entity)->Frame.Position);
		return {static_cast<float>(at.X), static_cast<float>(at.Y), static_cast<float>(at.Z)};
	}

	// Moves the origin by 48 m and back over, in the middle of something.
	constexpr std::array<int64_t, 3> ASIDE{3, 0, -2};

	void GiveOrigin(ecs::Store &store) {
		world::WorldOrigin origin;
		origin.Step = 16.0f;
		store.SetResource(origin);
	}

	// A ball thrown sideways on a rope whose other end is the world.
	std::vector<Vector3> SwingOnRope(bool moves) {
		ecs::Store store("physics.origin.rope");
		ecs::Scheduler systems;
		scene::RegisterSceneComponents();
		scene::RegisterSceneClasses();
		const Entity workspace = scene::InstallServices(store);
		physics::PreparePhysicsWorld(store, 4.0f);
		physics::RegisterPhysicsSystems(systems);
		scene::RegisterGravitySystem(systems);
		store.SetResource(scene::Gravity{});
		GiveOrigin(store);

		scene::PartDesc desc;
		desc.Frame = CFrame(Vector3{4.0f, 20.0f, 0.0f});
		desc.Size = {1.0f, 1.0f, 1.0f};
		desc.Simulated = true;
		const Entity ball = scene::MakePart(store, desc);
		REQUIRE(store.SetParent(ball, workspace));
		store.Set(ball, scene::Motion{{3.0f, 0.0f, 1.0f}, {}});
		const Entity end = store.CreateInstance(scene::AttachmentClass(), "End");
		REQUIRE(store.SetParent(end, ball));
		const Entity rope = store.CreateInstance(ecs::Classes::Find(Name("RopeConstraint")), "Rope");
		REQUIRE(store.SetParent(rope, workspace));
		scene::Constraint joint = *store.Get<scene::Constraint>(rope);
		joint.Attachment0 = end;
		joint.Attachment1 = ecs::NULL_ENTITY;
		joint.LinearUpper[0] = 3.0f;
		store.Set(rope, joint);

		std::vector<Vector3> path;
		for (int tick = 0; tick < 120; tick++) {
			if (moves && tick == 60) REQUIRE(world::ShiftWorldOrigin(store, ASIDE));
			systems.Tick(store, 1.0f / 60.0f);
			path.push_back(PlaceOf(store, ball));
		}
		return path;
	}

	// A ball through one mouth and out of the other.
	struct Passage {
		std::vector<Vector3> Path;
		bool MovedInside = false;
		bool Left = false;
	};

	Passage PassThroat(bool moves) {
		ecs::Store store("physics.origin.throat");
		ecs::Scheduler systems;
		scene::RegisterSceneClasses();
		physics::PreparePhysicsWorld(store);
		GiveOrigin(store);
		std::array<Entity, 2> mouths;
		for (size_t side = 0; side < 2; side++) {
			mouths[side] = store.CreateInstance(ecs::Classes::Find(Name("Wormhole")), "Mouth");
			store.Set(
				mouths[side], scene::Transform{CFrame(Vector3{100.0f * static_cast<float>(side), 0.0f, 0.0f})}
			);
		}
		REQUIRE(store.SetProperty(mouths[0], Name("Destination"), &mouths[1], sizeof(Entity)));
		auto &mouth = *store.GetMutable<scene::Wormhole>(mouths[0]);
		mouth.Size = {0.6f, 0.6f, 0.6f};
		mouth.Depth = 0.3f;
		mouth.Softness = 0.05f;
		systems.Add("test.previous", ecs::Phase::PreSimulation, scene::CapturePreviousTransforms);
		physics::RegisterPhysicsSystems(systems);
		physics::RegisterWormholeSystems(systems);

		scene::PartDesc desc;
		desc.Frame = CFrame(Vector3{0.0f, 0.0f, -2.0f});
		desc.Size = {0.2f, 0.2f, 0.2f};
		desc.Shape = scene::ShapeKind::Sphere;
		desc.Simulated = true;
		const Entity ball = scene::MakePart(store, desc);
		store.Set(ball, scene::Motion{{0.0f, 0.0f, 3.0f}, {}});

		Passage out;
		for (int tick = 0; tick < 150; tick++) {
			const bool inside = store.Has<scene::WormholeRider>(ball);
			if (moves && inside && !out.MovedInside) {
				REQUIRE(world::ShiftWorldOrigin(store, ASIDE));
				out.MovedInside = true;
			}
			systems.Tick(store, 1.0f / 60.0f);
			out.Path.push_back(PlaceOf(store, ball));
		}
		out.Left = !store.Has<scene::WormholeRider>(ball) && out.Path.back().X > 50.0f;
		return out;
	}

	float Apart(const std::vector<Vector3> &a, const std::vector<Vector3> &b) {
		REQUIRE(a.size() == b.size());
		float most = 0.0f;
		for (size_t index = 0; index < a.size(); index++)
			most = std::max(most, (a[index] - b[index]).Magnitude());
		return most;
	}
}

TEST_CASE("a joint pinned to the world stays pinned to its place across a shift", "[physics][world-origin]") {
	const std::vector<Vector3> still = SwingOnRope(false);
	const std::vector<Vector3> moved = SwingOnRope(true);
	// The rope is taut, so the far end is what holds it up.
	CHECK(still.back().Y > 16.0f);
	CHECK(Apart(still, moved) < 0.02f);
}

TEST_CASE("a body part way through a wormhole comes out where it would have", "[physics][world-origin]") {
	const Passage still = PassThroat(false);
	const Passage moved = PassThroat(true);
	REQUIRE(still.Left);
	REQUIRE(moved.MovedInside);
	CHECK(moved.Left);
	CHECK(Apart(still.Path, moved.Path) < 0.02f);
}
