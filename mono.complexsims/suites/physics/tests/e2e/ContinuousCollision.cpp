// One goal: thin and fast things that meet inside a step do not pass through
// each other, whichever of the two moves, and the work stays bounded.
//
// One world holds every course at once, each on its own lane: a projectile at
// a 1 cm wall, a spinning plate at a 1 cm wall, a spinning bar that sweeps
// across a resting ball, a 1 cm lift that rises under one, a 1 cm shutter that
// races a projectile head on, a ball jammed between two close walls, and a ball
// through a doorway with a wall close behind it. It runs once for every mode, and the `Continuous` run once
// more on workers, which has to give the same bytes.

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Continuous.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

TEST_SUITE_ID("engine.physics.e2e.continuous_collision")
TEST_TIER("e2e")
TEST_DEPENDS("engine.physics.continuous-segments")
TEST_DEPENDS("engine.physics.wormholes")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Phase;
using engine::ecs::Scheduler;
using engine::ecs::Store;
using engine::physics::PhysicsWorld;
using engine::scene::BodyKind;
using engine::scene::CollisionDetection;
using engine::scene::Motion;
using engine::scene::ShapeKind;

namespace {
	constexpr float STEP = 1.0f / 60.0f;
	constexpr int STEPS = 30;
	constexpr float HALF_WALL = 0.005f;
	constexpr float LANE = 30.0f;
	constexpr float BALL = 0.05f;

	struct Course {
		Store World{"physics.e2e.continuous"};
		Scheduler Systems;
		CollisionDetection Mode;
		Entity Shot, Plate, Batted, Bar, Lifted, Lift, Met, Shutter, Jammed, Traveller;
		std::vector<Entity> Bodies;
		// The furthest the two that fly at a wall ever were past it.
		float ShotPast = -100.0f;
		float PlatePast = -100.0f;
		// Whether the lift ever was above the ball it carries.
		bool Dropped = false;
		// Whether the projectile ever was behind the shutter that meets it.
		bool Slipped = false;

		Entity
		Part(const Vector3 &at, const Vector3 &size, ShapeKind shape = ShapeKind::Box, float bounce = 0.5f) {
			engine::scene::PartDesc desc;
			desc.Frame = CFrame{at};
			desc.Size = size;
			desc.Shape = shape;
			const Entity part = engine::scene::MakePart(World, desc);
			engine::scene::PhysicsProperties made;
			made.Density = 1000.0f;
			made.Friction = 0.0f;
			made.Elasticity = bounce;
			made.Custom = true;
			World.Set(part, made);
			return part;
		}

		Entity Body(const Vector3 &at, const Vector3 &size, ShapeKind shape, const Motion &motion) {
			const Entity part = Part(at, size, shape);
			engine::scene::RigidBody body;
			body.Detection = Mode;
			World.Set(part, body);
			World.Set(part, motion);
			World.Set(part, engine::scene::Simulated{});
			Bodies.push_back(part);
			return part;
		}

		Entity Mover(const Vector3 &at, const Vector3 &size, const Motion &motion) {
			const Entity part = Body(at, size, ShapeKind::Box, motion);
			World.GetMutable<engine::scene::RigidBody>(part)->Kind = BodyKind::Kinematic;
			return part;
		}

		Entity Mouth(const Vector3 &at) {
			const Entity mouth = World.CreateInstance(engine::ecs::Classes::Find(Name("Wormhole")), "Mouth");
			World.Set(mouth, engine::scene::Transform{CFrame{at}});
			return mouth;
		}

		explicit Course(CollisionDetection mode) : Mode(mode) {
			engine::scene::RegisterSceneClasses();
			engine::physics::PreparePhysicsWorld(World);
			Systems.Add("test.previous", Phase::PreSimulation, engine::scene::CapturePreviousTransforms);
			engine::physics::RegisterPhysicsSystems(Systems);
			engine::physics::RegisterWormholeSystems(Systems);

			const Vector3 ball{2.0f * BALL, 2.0f * BALL, 2.0f * BALL};
			const Vector3 wall{2.0f * HALF_WALL, 10.0f, 10.0f};
			(void)Part({10.0f, 0.0f, 0.0f}, wall);
			(void)Part({10.0f, 0.0f, LANE}, wall);
			for (const float side : {-1.0f, 1.0f})
				(void)Part({side * 0.1f, 0.0f, 4.0f * LANE}, {0.02f, 4.0f, 4.0f}, ShapeKind::Box, 1.0f);
			(void)Part({0.0f, 0.0f, 5.0f * LANE + 1.0f}, {4.0f, 4.0f, 0.1f});
			const Entity mouth = Mouth({0.0f, 0.0f, 5.0f * LANE});
			const Entity out = Mouth({100.0f, 0.0f, 5.0f * LANE});
			REQUIRE(World.SetProperty(mouth, Name("Destination"), &out, sizeof(out)));
			auto &door = *World.GetMutable<engine::scene::Wormhole>(mouth);
			door.Shape = engine::scene::WormholeShape::Disc;
			door.Size = {0.6f, 0.6f, 0.03f};
			door.Depth = 0.15f;
			door.Softness = 0.05f;
			// A world's first step has no still index to sweep against yet.
			Systems.Tick(World, STEP);

			Shot = Body({0.0f, 0.0f, 0.0f}, ball, ShapeKind::Sphere, {{900.0f, 0.0f, 0.0f}, {}});
			Plate = Body(
				{0.0f, 0.0f, LANE},
				{0.5f, 0.02f, 0.5f},
				ShapeKind::Box,
				{{400.0f, 0.0f, 0.0f}, {20.0f, 7.0f, 45.0f}}
			);
			// Sweeps a quarter turn a step, so its tip passes the ball between two
			// poses that both miss it.
			Bar = Mover({0.0f, 0.0f, 2.0f * LANE}, {4.0f, 0.02f, 0.5f}, {{}, {0.0f, 0.0f, 90.0f}});
			Batted = Body({1.2f, 1.2f, 2.0f * LANE}, ball, ShapeKind::Sphere, {});
			Lift =
				Mover({0.0f, -0.5f, 3.0f * LANE}, {2.0f, 2.0f * HALF_WALL, 2.0f}, {{0.0f, 90.0f, 0.0f}, {}});
			Lifted = Body({0.0f, 0.0f, 3.0f * LANE}, ball, ShapeKind::Sphere, {});
			Shutter = Mover(
				{12.0f, 0.0f, 6.0f * LANE}, {2.0f * HALF_WALL, 2.0f, 2.0f}, {{-300.0f, 0.0f, 0.0f}, {}}
			);
			Met = Body({0.0f, 0.0f, 6.0f * LANE}, ball, ShapeKind::Sphere, {{900.0f, 0.0f, 0.0f}, {}});
			Jammed = Body({0.0f, 0.0f, 4.0f * LANE}, ball, ShapeKind::Sphere, {{900.0f, 0.0f, 0.0f}, {}});
			World.GetMutable<engine::scene::PhysicsProperties>(Jammed)->Elasticity = 1.0f;
			Traveller =
				Body({0.0f, 0.0f, 5.0f * LANE - 1.0f}, ball, ShapeKind::Sphere, {{0.0f, 0.0f, 400.0f}, {}});
		}

		const Vector3 &At(Entity part) const {
			return World.Get<engine::scene::Transform>(part)->Frame.Position;
		}

		void Run() {
			for (int step = 0; step < STEPS; step++) {
				Systems.Tick(World, STEP);
				ShotPast = std::max(ShotPast, At(Shot).X - 10.0f);
				PlatePast = std::max(PlatePast, At(Plate).X - 10.0f);
				Dropped = Dropped || At(Lifted).Y < At(Lift).Y;
				Slipped = Slipped || At(Met).X > At(Shutter).X;
			}
		}

		std::vector<uint8_t> Bytes() const {
			std::vector<uint8_t> bytes;
			const auto add = [&bytes](const auto &value) {
				const auto *from = reinterpret_cast<const uint8_t *>(&value);
				bytes.insert(bytes.end(), from, from + sizeof(value));
			};
			for (const Entity body : Bodies) {
				const CFrame &frame = World.Get<engine::scene::Transform>(body)->Frame;
				add(frame.Position);
				add(frame.Rotation());
				if (const Motion *motion = World.Get<Motion>(body)) {
					add(motion->Linear);
					add(motion->Angular);
				}
			}
			return bytes;
		}
	};
}

TEST_CASE("fast and thin things meet inside a step in every course", "[physics][ccd][e2e]") {
	for (const CollisionDetection mode :
		 {CollisionDetection::Discrete, CollisionDetection::Swept, CollisionDetection::Continuous}) {
		INFO("mode " << int(mode));
		Course course(mode);
		course.Run();
		const PhysicsWorld &physics = *course.World.Resource<PhysicsWorld>();

		// A mover is swept whatever it meets, so no mode passes one.
		CHECK_FALSE(course.Dropped);
		CHECK_FALSE(course.Slipped);

		// The control: with nothing checked between two steps these all pass
		// through.
		const bool checked = mode != CollisionDetection::Discrete;
		CHECK((course.ShotPast < 0.0f) == checked);
		CHECK((course.PlatePast < 0.0f) == checked);
		CHECK((std::abs(course.At(course.Jammed).X) < 0.1f) == checked);
		if (!checked) {
			CHECK(physics.ImpactSegments() == 0);
			continue;
		}

		CHECK(course.At(course.Traveller).X > 50.0f);
		CHECK(course.At(course.Traveller).Z > 5.0f * LANE + 1.0f);
		if (mode == CollisionDetection::Swept) {
			CHECK(physics.ImpactSegments() == 0);
			continue;
		}
		CHECK(course.World.Get<Motion>(course.Lifted)->Linear.Y > 85.0f);
		// Turned round at the shutter's speed and half of what they closed at.
		CHECK(course.World.Get<Motion>(course.Met)->Linear.X < -850.0f);
		CHECK(course.World.Get<Motion>(course.Batted)->Linear.Magnitude() > 50.0f);

		// The jammed ball asks for hundreds of impacts and gets its share a step.
		CHECK(physics.ImpactClamps() >= 1);
		CHECK(
			physics.ImpactSegments() <=
			uint64_t(STEPS) * course.Bodies.size() * engine::physics::CONTINUOUS_SEGMENTS
		);

		const unsigned workers = engine::parallel::Jobs::WorkerCount();
		for (const unsigned count : {0u, 5u}) {
			engine::parallel::Jobs::Stop();
			if (count != 0) engine::parallel::Jobs::Start(count);
			Course again(mode);
			again.Run();
			CHECK(again.Bytes() == course.Bytes());
		}
		engine::parallel::Jobs::Stop();
		if (workers != 0) engine::parallel::Jobs::Start(workers);
	}
}
