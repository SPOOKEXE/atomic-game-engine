// A crate sliding into a wall beside a sleeping stack, 1,000 km out.

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/ContactReport.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.physics.e2e.worldorigin")
TEST_TIER("e2e")
TEST_DEPENDS("engine.physics.solver")

using namespace engine;
using core::Name;
using core::Vector3;
using ecs::Entity;

namespace {
	constexpr float ORIGIN_TICK = 1.0f / 60.0f;
	constexpr double FAR = 1'000'000.0;

	// How the scene is placed.
	enum class Placing {
		// Around zero.
		Near,
		// 1,000 km out, with an origin that follows the crate.
		Following,
		// 1,000 km out in plain float, with no origin.
		Plain,
	};

	struct OriginWorld {
		ecs::Store Store{"Origin"};
		ecs::Scheduler Systems;
		Placing How;
		Entity Crate;
		std::vector<Entity> Stack;
		uint32_t Lease = 0;
		size_t Began = 0;
		size_t Ended = 0;

		explicit OriginWorld(Placing how) : How(how) {
			scene::RegisterSceneComponents();
			scene::RegisterSceneClasses();
			const Entity workspace = scene::InstallServices(Store);
			if (how == Placing::Following) {
				// The crate's own start is a whole number of 4 m steps out.
				world::WorldOrigin origin;
				origin.Step = 4.0f;
				origin.Steps = {static_cast<int64_t>(FAR / 4.0), 0, 0};
				origin.RebaseDistance = 4.0f;
				REQUIRE(world::IsValid(origin));
				Store.SetResource(origin);
			}
			physics::PreparePhysicsWorld(Store);
			scene::PrepareGravity(Store);
			scene::RegisterWorldOriginSystem(Systems);
			scene::RegisterGravitySystem(Systems);
			physics::RegisterPhysicsSystems(Systems);
			(void)Part(workspace, {10.0, 0.5, 0.0}, {80.0f, 1.0f, 40.0f}, true);
			(void)Part(workspace, {30.0, 3.0, 0.0}, {1.0f, 4.0f, 10.0f}, true);
			for (int level = 0; level < 3; level++)
				Stack.push_back(Part(workspace, {-4.0, 2.0 + 2.0 * level, 8.0}, {2, 2, 2}, false));
			Crate = Part(workspace, {0.0, 2.0, 0.0}, {2, 2, 2}, false);
			scene::StreamingLease lease;
			lease.HalfExtent = {8.0f, 8.0f, 8.0f};
			Lease = scene::TakeStreamingLease(Store, lease, 600.0f);
			REQUIRE(Lease != 0);
		}

		template <class T> void Set(Entity instance, std::string_view property, const T &value) {
			REQUIRE(Store.SetProperty(instance, Name(property), &value, sizeof(T)));
		}
		// The position in this world of a place `x` metres along from the
		// scene's own zero.
		Vector3 Local(double x, double y, double z) const {
			const double out = How == Placing::Near ? 0.0 : FAR;
			if (How == Placing::Plain)
				return {static_cast<float>(out + x), static_cast<float>(y), static_cast<float>(z)};
			return world::LocalPositionOf(Store, world::WorldPoint{out + x, y, z});
		}
		Entity Part(Entity parent, const world::WorldPoint &at, const Vector3 &size, bool anchored) {
			const Entity part = Store.CreateInstance(ecs::Classes::Find(Name("Part")), "part");
			REQUIRE(Store.SetParent(part, parent));
			Set(part, "Size", size);
			Set(part, "Position", Local(at.X, at.Y, at.Z));
			Set(part, "Anchored", anchored);
			return part;
		}
		// Where something is from the scene's own zero, in double.
		world::WorldPoint Place(Entity entity) const {
			const Vector3 at = Store.Get<scene::Transform>(entity)->Frame.Position;
			const world::WorldPoint point = world::WorldPointOf(Store, at);
			return {point.X - (How == Placing::Near ? 0.0 : FAR), point.Y, point.Z};
		}
		bool StackAsleep() const {
			const auto *world = Store.Resource<physics::PhysicsWorld>();
			return std::all_of(Stack.begin(), Stack.end(), [&](Entity part) {
				return world->Sleeping(part);
			});
		}
		void Tick() {
			// Somebody watches the crate.
			auto *leases = Store.ResourceMutable<scene::StreamingLeases>();
			for (scene::StreamingLease &lease : leases->Leases)
				lease.Centre = Store.Get<scene::Transform>(Crate)->Frame.Position;
			Systems.Tick(Store, ORIGIN_TICK);
			for (const physics::ContactReport &report : Store.Resource<physics::PhysicsWorld>()->Reports()) {
				Began += report.Kind == physics::ContactReportKind::Began;
				Ended += report.Kind == physics::ContactReportKind::Ended;
			}
		}
		void Launch() {
			REQUIRE(physics::SetLinearVelocity(Store, Crate, {18.0f, 0.0f, 0.0f}));
		}
	};

	double Apart(const world::WorldPoint &left, const world::WorldPoint &right) {
		const double x = left.X - right.X, y = left.Y - right.Y, z = left.Z - right.Z;
		return std::sqrt(x * x + y * y + z * z);
	}
}

TEST_CASE("a crate 1,000 km out slides and collides as it does at the origin", "[physics][world-origin]") {
	OriginWorld near(Placing::Near);
	OriginWorld following(Placing::Following);
	OriginWorld plain(Placing::Plain);
	OriginWorld *worlds[] = {&near, &following, &plain};

	// The stack and the crate settle, then the crate is pushed at the wall.
	for (int tick = 0; tick < 240; tick++)
		for (OriginWorld *world : worlds)
			world->Tick();
	CHECK(near.StackAsleep());
	CHECK(following.StackAsleep());
	CHECK(world::WorldOriginOf(following.Store).Shifts == 0);
	for (OriginWorld *world : worlds)
		world->Launch();

	double drift = 0.0, plainDrift = 0.0;
	bool slept = true;
	for (int tick = 0; tick < 180; tick++) {
		for (OriginWorld *world : worlds)
			world->Tick();
		drift = std::max(drift, Apart(near.Place(near.Crate), following.Place(following.Crate)));
		plainDrift = std::max(plainDrift, Apart(near.Place(near.Crate), plain.Place(plain.Crate)));
		for (size_t part = 0; part < near.Stack.size(); part++)
			drift =
				std::max(drift, Apart(near.Place(near.Stack[part]), following.Place(following.Stack[part])));
		slept = slept && following.StackAsleep();
	}
	const world::WorldOrigin origin = world::WorldOriginOf(following.Store);
	INFO("drift " << drift << " m, plain float " << plainDrift << " m, shifts " << origin.Shifts);

	// It crossed the field and hit the wall, through several shifts, with the
	// origin ending near it.
	CHECK(near.Place(near.Crate).X > 20.0);
	CHECK(origin.Shifts >= 4);
	CHECK(std::abs(following.Store.Get<scene::Transform>(following.Crate)->Frame.Position.X) <= 4.0f);
	// The same path to a millimetre, the stack asleep through every shift, and
	// the same contacts begun and ended.
	CHECK(drift < 1e-3);
	CHECK(slept);
	CHECK(following.Began == near.Began);
	CHECK(following.Ended == near.Ended);
	// Plain float that far out cannot hold the path, so the check above can
	// tell.
	CHECK(plainDrift > 1e-2);

	// A shift no float can carry exactly, or past the last step, is refused
	// with nothing moved.
	const Vector3 before = following.Store.Get<scene::Transform>(following.Crate)->Frame.Position;
	CHECK_FALSE(world::ShiftWorldOrigin(following.Store, {world::MAXIMUM_SHIFT_STEPS + 1, 0, 0}));
	CHECK_FALSE(world::ShiftWorldOrigin(following.Store, {0, 0, world::MAXIMUM_ORIGIN_STEPS}));
	CHECK(following.Store.Get<scene::Transform>(following.Crate)->Frame.Position == before);
	CHECK(world::WorldOriginOf(following.Store).Shifts == origin.Shifts);
}
