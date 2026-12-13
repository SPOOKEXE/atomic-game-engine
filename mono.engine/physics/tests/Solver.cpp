#include <engine/core/HeapProfile.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Contacts.hpp>
#include <engine/physics/Integrate.hpp>
#include <engine/physics/NarrowPhase.hpp>
#include <engine/physics/Observation.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Solver.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/scene/content/SurfaceTable.hpp>
#include <engine/testing/Suite.hpp>

// Private: the impulse cache and the resting list are what several cases here
// assert on, and no module outside this one has any business reaching them.
#include "PipelineInternals.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <utility>

TEST_SUITE_ID("engine.physics.solver")
TEST_DEPENDS("engine.core.heapprofile")
TEST_TIER("fast")
// The manifolds it consumes, and the normal convention every impulse is applied
// along.
TEST_DEPENDS("engine.physics.narrowphase")
// The contact and event types it fills in.
TEST_DEPENDS("engine.physics.contacts")
// Friction and restitution come from a row of this, read once per body.
TEST_DEPENDS("engine.scene.surfacetable")
// Mass, damping and body kind, and the fact that there is no sleeping flag on
// the component any more.
TEST_DEPENDS("engine.scene.components")
// Sleeping takes a row's `Motion` away, which is an archetype move.
TEST_DEPENDS("engine.ecs.archetype")

using Catch::Approx;
using engine::core::CFrame;
using engine::core::HeapProfile;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::physics::BroadPhase;
using engine::physics::ContactEvent;
using engine::physics::ContactPhase;
using engine::physics::IntegrateMotion;
using engine::physics::NarrowPhase;
using engine::physics::PhysicsWorld;
using engine::physics::PipelineInternals;
using engine::physics::PreparePhysicsWorld;
using engine::physics::Publish;
using engine::physics::SLEEP_SETTLE_SECONDS;
using engine::physics::Solve;
using engine::physics::SyncBroadphase;
using engine::scene::BodyKind;
using engine::scene::Collider;
using engine::scene::Motion;
using engine::scene::RigidBody;
using engine::scene::ShapeKind;
using engine::scene::Simulated;
using engine::scene::Surface;
using engine::scene::SurfaceProperties;
using engine::scene::SurfaceTable;
using engine::scene::Transform;

namespace {
	constexpr float TICK = 1.0f / 60.0f;
	constexpr float GRAVITY = 9.81f;

	// How a body is described to `Place` below.
	struct Description {
		// Braced defaults on every member, including the two vectors that
		// would otherwise be default-constructed anyway: without them a
		// designated initialiser that skips one is a warning, and the `ci`
		// preset makes warnings fatal.
		Vector3 Position{};
		Vector3 Extent{0.5f, 0.5f, 0.5f};
		ShapeKind Shape = ShapeKind::Box;
		Vector3 Velocity{};
		float Mass = 1.0f;
		bool Anchored = false;
		bool Trigger = false;
		const char *Material = nullptr;
	};

	Entity Place(Store &store, const Description &description) {
		const Entity entity = store.Create();
		store.Set<Transform>(entity, Transform{CFrame{description.Position}});

		Collider collider;
		collider.Shape = description.Shape;
		collider.Extent = description.Extent;
		collider.Trigger = description.Trigger;
		store.Set<Collider>(entity, collider);

		if (description.Material != nullptr) {
			store.Set<Surface>(entity, Surface{Name(description.Material)});
		}

		// Presence rather than a flag, exactly as `MakePart` does: an anchored
		// body carries neither `Simulated` nor `Motion` and lands in a different
		// archetype. The `RigidBody` is on both, because what a part weighs is
		// not the world's decision about whether it may move it.
		//
		// The field here stays `Anchored` because that is what the scenes below
		// mean when they place a floor, and it is the Roblox word a reader
		// arrives with. The inversion is spelled once, here.
		RigidBody body;
		body.Mass = description.Mass;
		store.Set<RigidBody>(entity, body);

		if (!description.Anchored) {
			store.Set<Simulated>(entity, Simulated{});
			store.Set<Motion>(entity, Motion{description.Velocity, Vector3::Zero});
		}
		return entity;
	}

	// The whole tick, in the order `RegisterPhysicsSystems` composes it.
	//
	// Written out rather than driven through a `Scheduler` so that a case can
	// step gravity, or leave it out, without a system to hang it on. Gravity is
	// deliberately not part of this module - `RigidBody` has no gravity scale,
	// and a world with no down should not have one forced on it - so a scene
	// that wants weight applies it, which is what this does.
	void StepWorld(Store &store, float delta, bool gravity) {
		store.AskHooks(engine::core::HookConsumer::Host, engine::core::HookFamily::Physics);
		store.AdvanceTick(delta);
		if (gravity) {
			store.Each<Motion, const RigidBody>([delta](Entity, Motion &motion, const RigidBody &body) {
				if (body.Kind == BodyKind::Dynamic) {
					motion.Linear.Y -= GRAVITY * delta;
				}
			});
		}
		IntegrateMotion(store);
		SyncBroadphase(store);
		BroadPhase(store);
		NarrowPhase(store);
		Solve(store);
		Publish(store);
	}

	// How many speculative contacts the last step's narrow phase made.
	uint64_t SpeculativeCount(const Store &store) {
		return engine::physics::LastPhysicsValue(store, engine::physics::PhysicsField::SpeculativeManifolds)
			.value();
	}

	const PhysicsWorld &WorldOf(const Store &store) {
		return *store.Resource<PhysicsWorld>();
	}

	Vector3 VelocityOf(const Store &store, Entity entity) {
		const Motion *motion = store.Get<Motion>(entity);
		return motion != nullptr ? motion->Linear : Vector3::Zero;
	}

	float HeightOf(const Store &store, Entity entity) {
		return store.Get<Transform>(entity)->Frame.Position.Y;
	}
}

TEST_CASE("a contact removes the closing velocity", "[physics][solver]") {
	// The smallest thing a solver has to do. Two boxes overlapping and closing
	// at a metre a second come out separating, or not closing, but never still
	// closing - the sign of the impulse is what decides which, and getting it
	// backwards accelerates them into each other.
	Store store("solver.closing");
	PreparePhysicsWorld(store, 1.0f);

	const Entity left = Place(
		store, Description{.Position = Vector3{-0.45f, 0.0f, 0.0f}, .Velocity = Vector3{1.0f, 0.0f, 0.0f}}
	);
	const Entity right = Place(
		store, Description{.Position = Vector3{0.45f, 0.0f, 0.0f}, .Velocity = Vector3{-1.0f, 0.0f, 0.0f}}
	);

	StepWorld(store, TICK, false);

	const float closing = (VelocityOf(store, right) - VelocityOf(store, left)).X;
	CHECK(closing == Approx(0.0f).margin(0.003f));
	CHECK(VelocityOf(store, left).X == Approx(0.0f).margin(0.003f));
	CHECK(VelocityOf(store, right).X == Approx(0.0f).margin(0.003f));
}

TEST_CASE("a blow changes momentum hands whole, however fast", "[physics][solver]") {
	// A ball strikes the first of two that touch, and none of them bounces, so
	// the three leave together with the striker's momentum shared by mass.
	const float speed = GENERATE(1.0f, 10.0f, 80.0f);
	const float mass = GENERATE(1.0f, 8.0f);
	CAPTURE(speed, mass);
	Store store("solver.blow");
	PreparePhysicsWorld(store, 1.0f);
	const auto ball = [&store](float x, float velocity, float weight) {
		return Place(
			store,
			Description{
				.Position = Vector3{x, 0.0f, 0.0f},
				.Extent = Vector3{0.5f, 0.0f, 0.0f},
				.Shape = ShapeKind::Sphere,
				.Velocity = Vector3{velocity, 0.0f, 0.0f},
				.Mass = weight,
			}
		);
	};
	const std::array balls{ball(-1.5f, speed, mass), ball(0.0f, 0.0f, 1.0f), ball(1.0f, 0.0f, 1.0f)};
	for (int tick = 0; tick < 60; tick++)
		StepWorld(store, TICK, false);
	const float shared = speed * mass / (mass + 2.0f);
	for (const Entity body : balls)
		CHECK(VelocityOf(store, body).X == Approx(shared).epsilon(0.02f));
	CHECK(
		VelocityOf(store, balls[0]).X * mass + VelocityOf(store, balls[1]).X +
			VelocityOf(store, balls[2]).X ==
		Approx(speed * mass).epsilon(0.005f)
	);
}

TEST_CASE("an unchanged solver body index reuses its allocations", "[physics][solver][memory]") {
	ENGINE_HEAP_SCOPE("solvertest-index-reuse");
	Store store("solver.index.reuse");
	PreparePhysicsWorld(store, 1.0f);
	Place(store, Description{.Position = Vector3{-0.45f, 0.0f, 0.0f}});
	Place(store, Description{.Position = Vector3{0.45f, 0.0f, 0.0f}});
	store.AdvanceTick(TICK);
	SyncBroadphase(store);
	BroadPhase(store);
	NarrowPhase(store);
	for (int step = 0; step < 4; step++) {
		Solve(store);
	}
	auto &world = *store.ResourceMutable<PhysicsWorld>();
	REQUIRE(world.Bodies().size() == 2);
	CHECK(PipelineInternals::BodyIndexByOwner(world).size() == 2);
	if (!HeapProfile::IsCompiledIn()) {
		return;
	}

	uint32_t indexNode = 0;
	for (uint32_t node = 1; node < HeapProfile::NodeCount(); node++) {
		if (HeapProfile::Path(node).ends_with(
				"solvertest-index-reuse;physics.solve;physics.solve-gather;physics.solve-gather-index"
			)) {
			indexNode = node;
			break;
		}
	}
	REQUIRE(indexNode != 0);
	const auto before = HeapProfile::Node(indexNode);
	for (int step = 0; step < 8; step++) {
		Solve(store);
	}
	const auto after = HeapProfile::Node(indexNode);
	CHECK(after.TotalBlocks == before.TotalBlocks);
	CHECK(after.TotalBytes == before.TotalBytes);
}

TEST_CASE("the solver body index follows changing full entity owners", "[physics][solver]") {
	Store store("solver.index.owners");
	PreparePhysicsWorld(store, 1.0f);
	const Entity floor = Place(
		store,
		Description{
			.Position = Vector3{0.0f, -0.5f, 0.0f}, .Extent = Vector3{4.0f, 0.5f, 4.0f}, .Anchored = true
		}
	);
	const Entity earlier = Place(store, Description{.Position = Vector3{-1.0f, 0.4f, 0.0f}});
	const Entity later = Place(store, Description{.Position = Vector3{1.0f, 0.4f, 0.0f}});
	auto &world = *store.ResourceMutable<PhysicsWorld>();
	auto &index = PipelineInternals::BodyIndexByOwner(world);
	const auto solve = [&] {
		store.AdvanceTick(TICK);
		SyncBroadphase(store);
		BroadPhase(store);
		NarrowPhase(store);
		Solve(store);
	};
	const auto checkIndex = [&] {
		const auto bodies = world.Bodies();
		REQUIRE(index.size() == bodies.size());
		for (size_t at = 0; at < bodies.size(); at++) {
			REQUIRE(index.contains(bodies[at].Owner.Id));
			CHECK(index.at(bodies[at].Owner.Id) == at);
			if (at > 0) {
				CHECK(bodies[at - 1].Owner.Id < bodies[at].Owner.Id);
			}
		}
	};
	const auto publishAndCheck = [&](Entity entity) {
		const float correction = world.Bodies()[index.at(entity.Id)].CorrectionLinear.Y;
		REQUIRE(correction > 0.0f);
		const float expected = HeightOf(store, entity) + correction * TICK;
		Publish(store);
		CHECK(HeightOf(store, entity) == Approx(expected));
	};
	solve();
	checkIndex();
	REQUIRE(index.size() == 3);
	CHECK(index.at(floor.Id) == 0);
	CHECK(index.at(earlier.Id) == 1);
	CHECK(index.at(later.Id) == 2);
	const size_t buckets = index.bucket_count();

	SECTION("a surviving owner changes index when an earlier owner leaves and returns") {
		store.Set<Transform>(earlier, Transform{CFrame{Vector3{-50.0f, 0.4f, 0.0f}}});
		solve();
		checkIndex();
		REQUIRE(index.size() == 2);
		CHECK_FALSE(index.contains(earlier.Id));
		REQUIRE(index.at(later.Id) == 1);
		publishAndCheck(later);
		CHECK(HeightOf(store, earlier) == Approx(0.4f));

		store.Set<Transform>(earlier, Transform{CFrame{Vector3{-1.0f, 0.4f, 0.0f}}});
		solve();
		checkIndex();
		CHECK(index.size() == 3);
		CHECK(index.at(earlier.Id) == 1);
		CHECK(index.at(later.Id) == 2);
		publishAndCheck(earlier);
	}
	SECTION("a recreated owner replaces the destroyed full entity key") {
		store.Destroy(earlier);
		REQUIRE_FALSE(store.Alive(earlier));
		const Entity replacement = Place(store, Description{.Position = Vector3{-1.0f, 0.4f, 0.0f}});
		REQUIRE(replacement != earlier);
		REQUIRE(store.Alive(replacement));
		solve();
		checkIndex();
		CHECK(index.size() == 3);
		CHECK_FALSE(index.contains(earlier.Id));
		CHECK(index.contains(replacement.Id));
		publishAndCheck(replacement);
		CHECK_FALSE(store.Alive(earlier));
	}
	SECTION("an empty contact set clears keys and retains buckets for refill") {
		store.Set<Transform>(earlier, Transform{CFrame{Vector3{-50.0f, 0.4f, 0.0f}}});
		store.Set<Transform>(later, Transform{CFrame{Vector3{50.0f, 0.4f, 0.0f}}});
		solve();
		checkIndex();
		CHECK(world.Bodies().empty());
		CHECK(index.empty());
		CHECK(index.bucket_count() == buckets);
		Publish(store);
		CHECK(HeightOf(store, earlier) == Approx(0.4f));
		CHECK(HeightOf(store, later) == Approx(0.4f));

		store.Set<Transform>(later, Transform{CFrame{Vector3{1.0f, 0.4f, 0.0f}}});
		solve();
		checkIndex();
		CHECK(index.size() == 2);
		CHECK(index.contains(later.Id));
		CHECK(index.bucket_count() == buckets);
		publishAndCheck(later);
		CHECK(HeightOf(store, earlier) == Approx(0.4f));
	}
}

TEST_CASE("a body about to touch keeps its speed and is stopped at the surface", "[physics][solver]") {
	Store store("solver.speculative");
	PreparePhysicsWorld(store, 1.0f);

	const Entity wall = Place(
		store,
		Description{
			.Position = Vector3{0.1f, 0.0f, 0.0f},
			.Extent = Vector3{0.05f, 2.0f, 2.0f},
			.Anchored = true,
		}
	);
	const Entity mover = Place(
		store,
		Description{
			.Position = Vector3{-0.6515f, 0.0f, 0.0f},
			.Velocity = Vector3{12.0f, 0.0f, 0.0f},
		}
	);

	StepWorld(store, TICK, false);
	PhysicsWorld &world = *store.ResourceMutable<PhysicsWorld>();
	REQUIRE(SpeculativeCount(store) == 1);
	CHECK(world.Manifolds().empty());
	CHECK(world.Events().empty());
	// Nothing touched yet: no impulse is reported and no speed taken off.
	for (const auto &impulse : world.Impulses())
		CHECK(impulse.Normal == 0.0f);
	CHECK(VelocityOf(store, mover).X == Approx(12.0f));

	// The next step would carry it four times the wall's thickness. It ends at
	// the near face, and only that real touch becomes public.
	StepWorld(store, TICK, false);
	CHECK_FALSE(world.Manifolds().empty());
	REQUIRE(world.Events().size() == 1);
	CHECK(world.Events()[0].Phase == ContactPhase::Began);
	CHECK(store.Get<Transform>(mover)->Frame.Position.X <= -0.449f);
	CHECK(std::abs(VelocityOf(store, mover).X) < 0.2f);
	CHECK_FALSE(store.Has<Motion>(wall));
}

TEST_CASE("speculative contacts do not brake separating or trigger pairs", "[physics][solver]") {
	const auto speculativeCount = [](const char *name, bool trigger) {
		Store store(name);
		PreparePhysicsWorld(store, 1.0f);
		Place(
			store,
			Description{
				.Position = Vector3{0.1f, 0.0f, 0.0f},
				.Extent = Vector3{0.05f, 2.0f, 2.0f},
				.Anchored = true,
				.Trigger = trigger,
			}
		);
		const Entity mover = Place(
			store,
			Description{
				.Position = Vector3{-0.6515f, 0.0f, 0.0f},
				.Velocity = trigger ? Vector3{12.0f, 0.0f, 0.0f} : Vector3{-12.0f, 0.0f, 0.0f},
			}
		);
		StepWorld(store, TICK, false);
		return std::pair{
			SpeculativeCount(store),
			VelocityOf(store, mover).X,
		};
	};

	const auto separating = speculativeCount("solver.speculative.separating", false);
	CHECK(separating.first == 0);
	CHECK(separating.second == Approx(-12.0f));

	const auto trigger = speculativeCount("solver.speculative.trigger", true);
	CHECK(trigger.first == 0);
	CHECK(trigger.second == Approx(12.0f));
}

TEST_CASE("a pair about to touch is not braked and does not pass into one another", "[physics][solver]") {
	Store store("solver.speculative.dynamic-pair");
	PreparePhysicsWorld(store, 1.0f);

	const Entity left = Place(
		store,
		Description{
			.Position = Vector3{-0.5174f, 0.0f, 0.0f},
			.Velocity = Vector3{1.0f, 0.0f, 0.0f},
		}
	);
	const Entity right = Place(
		store,
		Description{
			.Position = Vector3{0.5174f, 0.0f, 0.0f},
			.Velocity = Vector3{-1.0f, 0.0f, 0.0f},
		}
	);

	StepWorld(store, TICK, false);
	PhysicsWorld &world = *store.ResourceMutable<PhysicsWorld>();
	REQUIRE(SpeculativeCount(store) == 1);
	CHECK(world.Manifolds().empty());
	CHECK(world.Events().empty());
	CHECK((VelocityOf(store, right) - VelocityOf(store, left)).X == Approx(-2.0f));

	StepWorld(store, TICK, false);
	CHECK(std::abs((VelocityOf(store, right) - VelocityOf(store, left)).X) < 0.2f);
	const float apart =
		store.Get<Transform>(right)->Frame.Position.X - store.Get<Transform>(left)->Frame.Position.X;
	CHECK(apart > 0.999f);
}

TEST_CASE("a body crushed between two fixed ones stays finite and gets free", "[physics][solver]") {
	// No velocity keeps a plate out of both slabs, so its rows can never be
	// satisfied. A minute of that must leave no load that flings it when one
	// slab goes away.
	Store store("solver.crushed");
	PreparePhysicsWorld(store, 1.0f);
	const auto slab = [&store](float x) {
		return Place(
			store,
			Description{
				.Position = Vector3{x, 0.0f, 0.0f}, .Extent = Vector3{0.5f, 2.0f, 2.0f}, .Anchored = true
			}
		);
	};
	slab(-0.55f);
	const Entity right = slab(0.55f);
	const Entity plate = Place(store, Description{.Extent = Vector3{0.1f, 0.9f, 1.8f}});
	// Turned a little every step, as a scripted part would be, so it never rests.
	for (int tick = 0; tick < 3600; tick++) {
		Transform &turned = *store.GetMutable<Transform>(right);
		turned.Frame = turned.Frame * CFrame::Angles(0.0f, 0.0f, 0.002f);
		StepWorld(store, TICK, false);
		REQUIRE(std::isfinite(store.Get<Transform>(plate)->Frame.Position.X));
		REQUIRE(std::isfinite(VelocityOf(store, plate).Magnitude()));
	}
	store.Destroy(right);
	float fastest = 0.0f;
	for (int tick = 0; tick < 30; tick++) {
		StepWorld(store, TICK, false);
		fastest = std::max(fastest, VelocityOf(store, plate).Magnitude());
	}
	CHECK(fastest < 1.0f);
}

TEST_CASE("dynamic speculative discovery does not depend on creation order", "[physics][solver]") {
	const auto count = [](const char *name, bool stationaryFirst) {
		Store store(name);
		PreparePhysicsWorld(store, 1.0f);
		const Description stationary{.Position = Vector3{0.0f, 0.0f, 0.0f}};
		const Description moving{
			.Position = Vector3{-1.0177f, 0.0f, 0.0f},
			.Velocity = Vector3{1.0f, 0.0f, 0.0f},
		};
		if (stationaryFirst) {
			Place(store, stationary);
			Place(store, moving);
		} else {
			Place(store, moving);
			Place(store, stationary);
		}
		StepWorld(store, TICK, false);
		return SpeculativeCount(store);
	};

	CHECK(count("solver.speculative.order.stationary-first", true) == 1);
	CHECK(count("solver.speculative.order.moving-first", false) == 1);
}

TEST_CASE("the speculative skin uses true diagonal distance", "[physics][solver]") {
	Store store("solver.speculative.diagonal");
	PreparePhysicsWorld(store, 1.0f);
	Place(store, Description{});
	const Entity mover = Place(
		store,
		Description{
			.Position = Vector3{1.0016667f, 1.0015f, 0.0f},
			.Velocity = Vector3{-0.01f, 0.0f, 0.0f},
		}
	);

	StepWorld(store, TICK, false);
	CHECK(SpeculativeCount(store) == 0);
	CHECK(VelocityOf(store, mover).X == Approx(-0.01f));
}

TEST_CASE("a ball caught just above the surface still bounces at its full speed", "[physics][solver]") {
	Store store("solver.speculative.restitution");
	PreparePhysicsWorld(store, 1.0f);
	SurfaceTable table;
	table.Set(Name("elastic"), SurfaceProperties{0.0f, 1.0f});
	store.SetResource(table);
	Place(
		store,
		Description{
			.Position = Vector3{0.0f, -0.5f, 0.0f},
			.Extent = Vector3{4.0f, 0.5f, 4.0f},
			.Anchored = true,
			.Material = "elastic",
		}
	);
	const Entity ball = Place(
		store,
		Description{
			.Position = Vector3{0.0f, 0.56817f, 0.0f},
			.Extent = Vector3{0.5f, 0.0f, 0.0f},
			.Shape = ShapeKind::Sphere,
			.Velocity = Vector3{0.0f, -4.0f, 0.0f},
			.Material = "elastic",
		}
	);

	StepWorld(store, TICK, false);
	REQUIRE(SpeculativeCount(store) == 1);
	CHECK(VelocityOf(store, ball).Y == Approx(-4.0f));
	StepWorld(store, TICK, false);
	CHECK(VelocityOf(store, ball).Y > 3.5f);
}

TEST_CASE("an anchored body is not moved by a contact", "[physics][solver]") {
	// A body with no `RigidBody` is not a static body - it is not a body at all
	// - and an infinite mass is how that is expressed. A solver that gave it a
	// finite one would push the floor out from under everything.
	Store store("solver.anchored");
	PreparePhysicsWorld(store, 1.0f);

	const Entity floor = Place(
		store,
		Description{
			.Position = Vector3{0.0f, -0.45f, 0.0f}, .Extent = Vector3{4.0f, 0.5f, 4.0f}, .Anchored = true
		}
	);
	const Entity crate = Place(
		store, Description{.Position = Vector3{0.0f, 0.4f, 0.0f}, .Velocity = Vector3{0.0f, -2.0f, 0.0f}}
	);

	const float before = HeightOf(store, floor);
	StepWorld(store, TICK, false);

	CHECK(HeightOf(store, floor) == Approx(before));

	// Stopped, to within what sixteen sweeps of float arithmetic leave
	// behind. Zero exactly would be asserting that the solver converged
	// completely, which a fixed iteration count never promises.
	CHECK(VelocityOf(store, crate).Y > -0.01f);
	CHECK_FALSE(store.Has<Motion>(floor));
}

TEST_CASE("a trigger produces an event and no impulse", "[physics][solver]") {
	// **The two halves have to be checked together.** A trigger that stopped
	// producing events would look like an empty region, and one that quietly
	// pushed would look like a physics bug a long way from the trigger.
	Store store("solver.trigger");
	PreparePhysicsWorld(store, 1.0f);

	const Entity region = Place(
		store,
		Description{
			.Position = Vector3::Zero, .Extent = Vector3{1.0f, 1.0f, 1.0f}, .Anchored = true, .Trigger = true
		}
	);
	const Entity walker = Place(
		store, Description{.Position = Vector3{0.5f, 0.0f, 0.0f}, .Velocity = Vector3{1.0f, 0.0f, 0.0f}}
	);

	StepWorld(store, TICK, false);

	const auto events = WorldOf(store).Events();
	REQUIRE(events.size() == 1);
	CHECK(events[0].Phase == ContactPhase::Began);
	CHECK((events[0].A == region || events[0].B == region));

	// Straight through, at exactly the speed it arrived with.
	CHECK(VelocityOf(store, walker).X == Approx(1.0f));
	CHECK(VelocityOf(store, walker).Y == Approx(0.0f));

	// And the manifold is reported, so a listener that wants the geometry can
	// still have it.
	CHECK(WorldOf(store).Manifolds().size() == 1);
}

TEST_CASE("contact events say began, persisted and ended", "[physics][solver]") {
	Store store("solver.events");
	PreparePhysicsWorld(store, 1.0f);

	const Entity left = Place(store, Description{.Position = Vector3{-0.4f, 0.0f, 0.0f}});
	const Entity right = Place(store, Description{.Position = Vector3{0.4f, 0.0f, 0.0f}});

	StepWorld(store, TICK, false);
	REQUIRE(WorldOf(store).Events().size() == 1);
	CHECK(WorldOf(store).Events()[0].Phase == ContactPhase::Began);

	StepWorld(store, TICK, false);
	REQUIRE(WorldOf(store).Events().size() == 1);
	CHECK(WorldOf(store).Events()[0].Phase == ContactPhase::Persisted);

	// Pull them apart, which needs the transforms marked so the index notices.
	store.Set<Transform>(left, Transform{CFrame{Vector3{-20.0f, 0.0f, 0.0f}}});
	store.Set<Transform>(right, Transform{CFrame{Vector3{20.0f, 0.0f, 0.0f}}});
	StepWorld(store, TICK, false);

	REQUIRE(WorldOf(store).Events().size() == 1);
	CHECK(WorldOf(store).Events()[0].Phase == ContactPhase::Ended);
	CHECK(WorldOf(store).Events()[0].A == left);
	CHECK(WorldOf(store).Events()[0].B == right);

	// And nothing at all once they have been apart for a tick, because an event
	// is a transition and not a state.
	StepWorld(store, TICK, false);
	CHECK(WorldOf(store).Events().empty());
}

TEST_CASE("CanTouch off silences contact events and still solves the contact", "[physics][solver]") {
	Store store("solver.cantouch");
	PreparePhysicsWorld(store, 1.0f);

	const Entity left = Place(store, Description{.Position = Vector3{-0.4f, 0.0f, 0.0f}});
	const Entity right = Place(store, Description{.Position = Vector3{0.4f, 0.0f, 0.0f}});

	StepWorld(store, TICK, false);
	REQUIRE(WorldOf(store).Events().size() == 1);
	CHECK(WorldOf(store).Events()[0].Phase == ContactPhase::Began);

	// Switched off mid-contact: the touch ends once, then nothing is reported.
	store.GetMutable<Collider>(left)->TouchDisabled = true;
	StepWorld(store, TICK, false);
	REQUIRE(WorldOf(store).Events().size() == 1);
	CHECK(WorldOf(store).Events()[0].Phase == ContactPhase::Ended);
	StepWorld(store, TICK, false);
	CHECK(WorldOf(store).Events().empty());

	// The overlap is still pushed apart.
	CHECK_FALSE(WorldOf(store).Manifolds().empty());
	const float gap =
		store.Get<Transform>(right)->Frame.Position.X - store.Get<Transform>(left)->Frame.Position.X;
	CHECK(gap > 0.8f);
}

TEST_CASE("a trigger that cannot touch makes no manifold", "[physics][solver]") {
	Store store("solver.cantouch.trigger");
	PreparePhysicsWorld(store, 1.0f);

	const Entity region = Place(
		store,
		Description{
			.Position = Vector3::Zero, .Extent = Vector3{1.0f, 1.0f, 1.0f}, .Anchored = true, .Trigger = true
		}
	);
	store.GetMutable<Collider>(region)->TouchDisabled = true;
	const Entity walker = Place(
		store, Description{.Position = Vector3{0.5f, 0.0f, 0.0f}, .Velocity = Vector3{1.0f, 0.0f, 0.0f}}
	);

	StepWorld(store, TICK, false);
	CHECK(WorldOf(store).Events().empty());
	CHECK(WorldOf(store).Manifolds().empty());
	CHECK(VelocityOf(store, walker).X == Approx(1.0f));
}

TEST_CASE("the surface table decides friction and restitution", "[physics][solver]") {
	// `Surface` names a row and the row holds the floats - the resource case
	// out of `ecs/AGENTS.md`. A body whose material nobody registered takes the
	// defaults rather than a silent zero, and a bouncy one bounces.
	const auto drop = [](const char *name, float restitution) {
		Store store(name);
		PreparePhysicsWorld(store, 2.0f);

		SurfaceTable table;
		table.Set(Name("rubber"), SurfaceProperties{0.5f, restitution});
		store.SetResource(table);

		Place(
			store,
			Description{
				.Position = Vector3{0.0f, -0.5f, 0.0f},
				.Extent = Vector3{4.0f, 0.5f, 4.0f},
				.Anchored = true,
				.Material = "rubber",
			}
		);
		const Entity ball = Place(
			store,
			Description{
				.Position = Vector3{0.0f, 0.45f, 0.0f},
				.Extent = Vector3{0.5f, 0.0f, 0.0f},
				.Shape = ShapeKind::Sphere,
				.Velocity = Vector3{0.0f, -4.0f, 0.0f},
				.Material = "rubber",
			}
		);

		StepWorld(store, TICK, false);
		return VelocityOf(store, ball).Y;
	};

	// Dead stop: the closing speed is removed and nothing is given back.
	CHECK(drop("solver.dead", 0.0f) == Approx(0.0f).margin(0.05));

	// Eight tenths of four metres a second, back the other way.
	CHECK(drop("solver.bouncy", 0.8f) == Approx(3.2f).margin(0.3));
}

TEST_CASE("friction resists sliding across a contact", "[physics][solver]") {
	const auto slide = [](const char *name, float friction) {
		Store store(name);
		PreparePhysicsWorld(store, 2.0f);

		SurfaceTable table;
		table.Set(Name("ground"), SurfaceProperties{friction, 0.0f});
		store.SetResource(table);

		Place(
			store,
			Description{
				.Position = Vector3{0.0f, -0.5f, 0.0f},
				.Extent = Vector3{8.0f, 0.5f, 8.0f},
				.Anchored = true,
				.Material = "ground",
			}
		);
		const Entity crate = Place(
			store,
			Description{
				.Position = Vector3{0.0f, 0.49f, 0.0f},
				.Velocity = Vector3{3.0f, 0.0f, 0.0f},
				.Material = "ground",
			}
		);

		for (int tick = 0; tick < 60; tick++) {
			StepWorld(store, TICK, true);
		}
		return VelocityOf(store, crate).X;
	};

	const float slippery = slide("solver.slippery", 0.0f);
	const float grippy = slide("solver.grippy", 0.9f);

	CHECK(slippery == Approx(3.0f).margin(0.1));
	CHECK(grippy < slippery);
	CHECK(grippy < 1.0f);
}

// --- the warm start ----------------------------------------------------------

TEST_CASE("the impulse cache survives from one tick to the next", "[physics][solver]") {
	// A warm start is a reuse structure rather than an optimisation bolted on,
	// and this is what makes that true: a
	// resting contact is found under the same `(entityA, entityB, feature)` key
	// next tick and starts from the impulse it settled on.
	Store store("solver.warmstart");
	PreparePhysicsWorld(store, 2.0f);

	Place(
		store,
		Description{
			.Position = Vector3{0.0f, -0.5f, 0.0f}, .Extent = Vector3{4.0f, 0.5f, 4.0f}, .Anchored = true
		}
	);
	Place(store, Description{.Position = Vector3{0.0f, 0.499f, 0.0f}});

	StepWorld(store, TICK, true);
	PhysicsWorld &world = *store.ResourceMutable<PhysicsWorld>();
	const size_t cached = PipelineInternals::ImpulseCache(world).size();
	REQUIRE(cached > 0);

	// Sorted, because next tick's warm start binary-searches it. A cache built
	// out of order answers "not found" for contacts that are in it, which is a
	// warm start that silently stopped warming.
	const auto &impulses = PipelineInternals::ImpulseCache(world);
	CHECK(world.Impulses().data() == impulses.data());
	CHECK(world.Impulses().size() == impulses.size());
	for (size_t index = 1; index < impulses.size(); index++) {
		CHECK(impulses[index - 1] < impulses[index]);
	}

	// The same keys next tick, so the lookup finds them.
	StepWorld(store, TICK, true);
	CHECK(PipelineInternals::ImpulseCache(world).size() == cached);

	bool anyHolding = false;
	for (const auto &impulse : PipelineInternals::ImpulseCache(world)) {
		anyHolding = anyHolding || impulse.Normal > 0.0f;
	}
	CHECK(anyHolding);
}

TEST_CASE("a tower stands up because of the warm start", "[physics][solver]") {
	// **The case that fails when the warm start is deleted**, which the weaker
	// version of it did not: a single box on a floor settles at sixteen
	// iterations with or without last tick's impulses, so watching one box sink
	// measured nothing. A tower is where it bites - the bottom contact carries
	// five boxes, and finding that impulse from zero every tick takes more
	// sweeps than there are.
	//
	// The comparison is against the same scene with the cache emptied each
	// tick, so deleting the warm start makes the two sides equally wrong and the
	// assertion below false. A fixed number to compare against would have gone
	// stale the first time the iteration count moved.
	const auto tower = [](const char *name, bool warmStart) {
		Store store(name);
		PreparePhysicsWorld(store, 4.0f);
		Place(
			store,
			Description{
				.Position = Vector3{0.0f, -1.0f, 0.0f}, .Extent = Vector3{8.0f, 1.0f, 8.0f}, .Anchored = true
			}
		);

		Entity boxes[6];
		for (int index = 0; index < 6; index++) {
			boxes[index] = Place(
				store, Description{.Position = Vector3{0.0f, 0.5f + static_cast<float>(index) * 1.001f, 0.0f}}
			);
		}

		// The impulse the floor carries, which is the tower's weight only when
		// the sweeps start from last tick's answer. A cold tower stands too, so
		// standing alone does not tell the two apart; the load does. Read at
		// tick 20, before the tower can
		// sleep and take its contacts out of the solve.
		const auto floorLoad = [&boxes](const PhysicsWorld &world) {
			float floor = 0.0f;
			for (const auto &impulse : world.Impulses()) {
				const bool bottom = impulse.A == boxes[0] || impulse.B == boxes[0];
				const bool second = impulse.A == boxes[1] || impulse.B == boxes[1];
				floor += bottom && !second ? impulse.Normal : 0.0f;
			}
			return floor;
		};

		PhysicsWorld &world = *store.ResourceMutable<PhysicsWorld>();
		float load = 0.0f;
		for (int tick = 0; tick < 240; tick++) {
			if (!warmStart) {
				PipelineInternals::ImpulseCache(world).clear();
			}
			StepWorld(store, TICK, true);
			if (tick == 20) {
				load = floorLoad(world);
			}
		}

		float furthest = 0.0f;
		for (const Entity box : boxes) {
			const Vector3 position = store.Get<Transform>(box)->Frame.Position;
			const float sideways = std::sqrt(position.X * position.X + position.Z * position.Z);
			furthest = sideways > furthest ? sideways : furthest;
		}
		return std::pair{furthest, load};
	};

	const auto warm = tower("solver.tower.warm", true);
	const auto cold = tower("solver.tower.cold", false);
	INFO("warm drift " << warm.first << " floor " << warm.second);
	INFO("cold drift " << cold.first << " floor " << cold.second);

	const float weight = 6.0f * GRAVITY * TICK;
	CHECK(warm.first < 0.05f);
	CHECK(warm.second == Approx(weight).epsilon(0.01f));
	CHECK(std::abs(cold.second - weight) > 5.0f * std::abs(warm.second - weight));
}

// --- sleeping ----------------------------------------------------------------

TEST_CASE("a settled body falls asleep and leaves the dynamic archetype", "[physics][solver]") {
	// **The archetype move.** A sleeping row the query never visits is what is
	// wanted; losing `Motion` is what delivers
	// that with the components that already exist, because `ecs::Store` has no
	// "without this component" term for a tag to be excluded by.
	Store store("solver.sleep");
	PreparePhysicsWorld(store, 2.0f);

	Place(
		store,
		Description{
			.Position = Vector3{0.0f, -0.5f, 0.0f}, .Extent = Vector3{4.0f, 0.5f, 4.0f}, .Anchored = true
		}
	);
	const Entity crate = Place(store, Description{.Position = Vector3{0.0f, 0.5f, 0.0f}});

	const int ticks = static_cast<int>(SLEEP_SETTLE_SECONDS / TICK) + 10;
	for (int tick = 0; tick < ticks; tick++) {
		StepWorld(store, TICK, true);
	}

	CHECK(WorldOf(store).Sleeping(crate));
	CHECK(WorldOf(store).SleepingBodies() == 1);
	CHECK_FALSE(store.Has<Motion>(crate));

	// And it is in the static index now, which is the whole benefit: the
	// dynamic query does not visit it.
	CHECK(WorldOf(store).DynamicColliders() == 0);
	CHECK(WorldOf(store).StaticColliders() == 2);

	// It also stays exactly where it fell asleep, forever.
	const float resting = HeightOf(store, crate);
	for (int tick = 0; tick < 120; tick++) {
		StepWorld(store, TICK, true);
	}
	CHECK(HeightOf(store, crate) == Approx(resting));
}

TEST_CASE("a moving neighbour wakes a sleeping body", "[physics][solver]") {
	// A body that could never wake would be a body that fell out of the
	// simulation. The waking pass is one sweep of the manifolds in pair order,
	// so a stack wakes one layer per tick - bounded and the same every run.
	Store store("solver.wake");
	PreparePhysicsWorld(store, 2.0f);

	Place(
		store,
		Description{
			.Position = Vector3{0.0f, -0.5f, 0.0f}, .Extent = Vector3{8.0f, 0.5f, 8.0f}, .Anchored = true
		}
	);
	const Entity crate = Place(store, Description{.Position = Vector3{0.0f, 0.5f, 0.0f}});

	const int ticks = static_cast<int>(SLEEP_SETTLE_SECONDS / TICK) + 10;
	for (int tick = 0; tick < ticks; tick++) {
		StepWorld(store, TICK, true);
	}
	REQUIRE(WorldOf(store).Sleeping(crate));

	// A second crate arrives at speed from the side.
	const Entity missile = Place(
		store, Description{.Position = Vector3{2.0f, 0.5f, 0.0f}, .Velocity = Vector3{-6.0f, 0.0f, 0.0f}}
	);
	for (int tick = 0; tick < 30; tick++) {
		StepWorld(store, TICK, true);
	}

	CHECK_FALSE(WorldOf(store).Sleeping(crate));
	CHECK(store.Has<Motion>(crate));
	CHECK(store.Alive(missile));
}

TEST_CASE("a sleeping contact is not reported as ended", "[physics][solver]") {
	// Falling asleep takes a body out of the dynamic index, and two anchored
	// colliders are never a pair - so the contact holding a resting box up
	// disappears from the broad phase the tick it sleeps. Reporting that as
	// `Ended` would tell a listener the box left the floor, which is the one
	// thing it definitely did not do.
	Store store("solver.sleepevents");
	PreparePhysicsWorld(store, 2.0f);

	Place(
		store,
		Description{
			.Position = Vector3{0.0f, -0.5f, 0.0f}, .Extent = Vector3{4.0f, 0.5f, 4.0f}, .Anchored = true
		}
	);
	const Entity crate = Place(store, Description{.Position = Vector3{0.0f, 0.5f, 0.0f}});

	const int ticks = static_cast<int>(SLEEP_SETTLE_SECONDS / TICK) + 30;
	bool sawEnded = false;
	for (int tick = 0; tick < ticks; tick++) {
		StepWorld(store, TICK, true);
		for (const ContactEvent &event : WorldOf(store).Events()) {
			sawEnded = sawEnded || event.Phase == ContactPhase::Ended;
		}
	}

	REQUIRE(WorldOf(store).Sleeping(crate));
	CHECK_FALSE(sawEnded);

	// And it keeps saying they are touching, because they are.
	REQUIRE(WorldOf(store).Events().size() == 1);
	CHECK(WorldOf(store).Events()[0].Phase == ContactPhase::Persisted);
}

TEST_CASE("a kinematic body never sleeps", "[physics][solver]") {
	// Taking a kinematic body's `Motion` away would stop whatever owns it from
	// moving it, which is a platform that silently stops.
	Store store("solver.kinematic");
	PreparePhysicsWorld(store, 2.0f);

	Place(
		store,
		Description{
			.Position = Vector3{0.0f, -0.5f, 0.0f}, .Extent = Vector3{4.0f, 0.5f, 4.0f}, .Anchored = true
		}
	);
	const Entity platform = Place(store, Description{.Position = Vector3{0.0f, 0.5f, 0.0f}});
	RigidBody body;
	body.Kind = BodyKind::Kinematic;
	store.Set<RigidBody>(platform, body);

	const int ticks = static_cast<int>(SLEEP_SETTLE_SECONDS / TICK) + 30;
	for (int tick = 0; tick < ticks; tick++) {
		StepWorld(store, TICK, false);
	}

	CHECK_FALSE(WorldOf(store).Sleeping(platform));
	CHECK(store.Has<Motion>(platform));
}
