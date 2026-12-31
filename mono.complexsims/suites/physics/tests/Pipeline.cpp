#include <engine/core/Bytes.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Query.hpp>
#include <engine/physics/WorkBudget.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/testing/Suite.hpp>

// Private: whether a read of the resource registered the type is a property of
// the lookup in `src/WorldResource.hpp`, and there is no public way to ask it.
#include "WorldResource.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

TEST_SUITE_ID("engine.physics.pipeline")
TEST_TIER("fast")
// The two systems this registers, and the order they have to run in.
TEST_DEPENDS("engine.physics.integrate")
TEST_DEPENDS("engine.physics.broadphase")
// Phases, and the fact that two systems in one phase have no order between
// them - which is why the steps are composed rather than registered separately.
TEST_DEPENDS("engine.ecs.scheduler")
// The resource is registered under an explicit name with its own writer, and a
// snapshot is what proves the name and the writer are both real.
TEST_DEPENDS("engine.ecs.snapshot")
// The components the systems iterate, and the names they are registered under.
TEST_DEPENDS("engine.scene.registration")

using Catch::Approx;
using engine::core::ByteWriter;
using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Components;
using engine::ecs::Entity;
using engine::ecs::Phase;
using engine::ecs::Scheduler;
using engine::ecs::Store;
using engine::physics::PhysicsWorld;
using engine::physics::PhysicsWorldRegistered;
using engine::physics::PreparedWorld;
using engine::physics::PreparedWorldMutable;
using engine::physics::PreparePhysicsWorld;
using engine::physics::RegisterPhysicsComponents;
using engine::physics::RegisterPhysicsSystems;
using engine::scene::BodyKind;
using engine::scene::Collider;
using engine::scene::Motion;
using engine::scene::RigidBody;
using engine::scene::Simulated;
using engine::scene::Transform;

namespace {
	constexpr float TICK = 1.0f / 60.0f;

	// Two boxes closing on each other along X, plus a floor that never moves.
	//
	// Deliberately built with no names: `Store::Save` writes the entity name
	// table, and two scenes meant to compare byte for byte must not differ by
	// what they were called.
	void BuildScene(Store &store) {
		PreparePhysicsWorld(store, 1.0f);

		const auto place = [&store](const Vector3 &position, const Vector3 &linear, bool moving) {
			const Entity entity = store.Create();
			store.Set<Transform>(entity, Transform{CFrame{position}});

			Collider collider;
			collider.Extent = Vector3{0.5f, 0.5f, 0.5f};
			store.Set<Collider>(entity, collider);

			if (moving) {
				store.Set<Motion>(entity, Motion{linear, Vector3{0.0f, 1.0f, 0.0f}});
			}
		};

		place(Vector3{-2.0f, 0.0f, 0.0f}, Vector3{1.0f, 0.0f, 0.0f}, true);
		place(Vector3{2.0f, 0.0f, 0.0f}, Vector3{-1.0f, 0.0f, 0.0f}, true);
		place(Vector3{0.0f, -0.6f, 0.0f}, Vector3::Zero, false);
	}
}

TEST_CASE("the resource is registered under an explicit name", "[physics][pipeline]") {
	// A resource is keyed by a component id too, so one that is never
	// registered is minted by the first `SetResource` under the compiler's
	// spelling of the type - a name that differs between compilers and reaches
	// a snapshot.
	RegisterPhysicsComponents();

	CHECK(Components::Find(Name("physics.PhysicsWorld")).IsValid());

	// And the scene components it iterates, which it registers first so that a
	// caller preparing physics alone cannot mint them under the wrong names.
	CHECK(Components::Find(Name("scene.Transform")).IsValid());
	CHECK(Components::Find(Name("scene.Collider")).IsValid());
	CHECK(Components::Find(Name("scene.Motion")).IsValid());

	// Idempotent: a host that tears a universe down and builds another calls
	// this again.
	RegisterPhysicsComponents();
	CHECK(Components::Find(Name("physics.PhysicsWorld")).IsValid());
}

TEST_CASE("reading an unprepared world registers nothing", "[physics][pipeline]") {
	// **The rule the explicit name exists to protect, checked from the side it
	// gets broken from.** `Store::Resource<T>()` registers `T` under the
	// compiler's spelling in order to tell a caller that it is missing. Do that
	// once - one query against a world nobody prepared - and the registration
	// below is a second name for one type, which `Components::Adopt` refuses by
	// aborting the process.
	//
	// It is order-dependent and therefore easy to mistake for a flake: it needs
	// the unprepared read to come before any registration, so in a shuffled
	// suite it fires on some seeds and not others. The deterministic
	// reproduction, against a build with the bug, is:
	//
	//     test_physics --order decl "a query against a world with no physics
	//     resource finds nothing,an overlap tests the shape and not the bound"
	//
	// Every read of the resource in this module goes through
	// `src/WorldResource.hpp` for this reason.
	Store store("pipeline.unprepared");

	const bool registeredBefore = PhysicsWorldRegistered();
	CHECK(PreparedWorld(store) == nullptr);
	CHECK(PreparedWorldMutable(store) == nullptr);
	CHECK(PhysicsWorldRegistered() == registeredBefore);

	// And the registration that the old behaviour aborted on goes through.
	RegisterPhysicsComponents();
	CHECK(Components::Find(Name(engine::physics::PHYSICS_WORLD_COMPONENT)).IsValid());

	// The compiler's spelling is registered under no circumstances, and this
	// is the line that catches the bug: an accidental registration takes that
	// name, not the explicit one, so the check three lines up stays true while
	// this one goes red. Asked through `TypeNameOf` so the case means the same
	// thing on every compiler.
	CHECK_FALSE(Components::Find(Name(engine::ecs::TypeNameOf<PhysicsWorld>())).IsValid());
}

TEST_CASE("preparing a world installs the resource and the change tracking", "[physics][pipeline]") {
	Store store("pipeline.prepare");
	PreparePhysicsWorld(store);

	REQUIRE(store.HasResource<PhysicsWorld>());

	// Without these two, `Store::Changed` is always false and the sync decides
	// static geometry never moved - an index describing where the world used to
	// be, with nothing to say it.
	CHECK(store.Observed<Transform>());
	CHECK(store.Observed<Collider>());

	// The default cell size, which is the grid's own measured one rather than a
	// second number this module chose.
	CHECK(store.Resource<PhysicsWorld>()->CellSize() == Approx(engine::spatial::HashGrid::DEFAULT_CELL_SIZE));
}

TEST_CASE("the systems land in the phases the plan names", "[physics][pipeline]") {
	Store store("pipeline.phases");
	BuildScene(store);

	Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	REQUIRE(scheduler.SystemCount() == 8);

	scheduler.Tick(store, TICK);

	const auto &timings = scheduler.Timings();
	REQUIRE(timings.size() == 8);

	// **World membership before anything reads it**, so storage is skipped
	// from the first walk - see `scene/WorldMembership.hpp`.
	CHECK(timings[0].Name == "scene.world-membership");
	CHECK(timings[0].RunPhase == Phase::PreSimulation);
	// Before the simulation, or a body asleep on a wall hangs there a tick after it lets go.
	CHECK(timings[1].Name == "physics.turned-gravity");
	CHECK(timings[1].RunPhase == Phase::PreSimulation);
	// **The bake next, and in its own phase.** A mesh a script built this tick
	// has no collision shape until something makes one, and the broad phase
	// indexes the collider that names it in the very next phase - see
	// `scene::RefreshEditableMeshCollision`.
	CHECK(timings[2].Name == "physics.editable-mesh");
	CHECK(timings[2].RunPhase == Phase::PreSimulation);
	CHECK(timings[3].Name == "physics.simulation");
	CHECK(timings[3].RunPhase == Phase::Simulation);
	CHECK(timings[4].Name == "physics.contacts");
	CHECK(timings[4].RunPhase == Phase::PostSimulation);
	// Pieces come off once the tick's last step is solved.
	CHECK(timings[5].Name == "physics.destruction");
	CHECK(timings[5].RunPhase == Phase::PostSimulation);
	// And once more after everything, so a late reparent is read from the
	// change records rather than paid for with a full walk next tick.
	CHECK(timings[6].Name == "scene.world-membership.late");
	CHECK(timings[6].RunPhase == Phase::Replication);
	CHECK(timings[7].Name == "physics.query-record");
	CHECK(timings[7].RunPhase == Phase::Replication);
}

TEST_CASE("a scheduled tick integrates before it indexes", "[physics][pipeline]") {
	// The reason the steps are composed into one system rather than registered
	// as two in the same phase: the boxes handed to the index have to describe
	// where things ended the tick. If the order inverted, the pair list would
	// lag the world by exactly one tick - which looks like tuning and is not.
	Store store("pipeline.order");
	BuildScene(store);

	Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);

	// Two seconds of closing at one metre per second each, from four metres
	// apart, so the two boxes are overlapping well before the end.
	for (int tick = 0; tick < 120; tick++) {
		scheduler.Tick(store, TICK);
	}

	const PhysicsWorld &world = *store.Resource<PhysicsWorld>();
	CHECK(world.DynamicColliders() == 2);
	CHECK(world.StaticColliders() == 1);

	// Both boxes on the floor, and each other.
	CHECK(world.Pairs().size() == 3);

	// And the index is not a tick behind: the pair list agrees with where the
	// transforms are *now*, which is what the composition buys.
	store.Each<const Transform, const Motion>([](Entity, const Transform &transform, const Motion &) {
		CHECK(transform.Frame.Position.X == Approx(0.0f).margin(0.02));
	});
}

TEST_CASE("a kinematic body keeps its script placement through a physics tick", "[physics][pipeline]") {
	// The Magic projectile has this shape. It is in the dynamic index so moving
	// it never invalidates static terrain, but a contact must not make physics
	// correct a placement owned by script.
	Store store("pipeline.kinematic-placement");
	PreparePhysicsWorld(store, 1.0f);

	const CFrame placement{Vector3{3.0f, 2.0f, -1.0f}};
	const Entity projectile = store.Create();
	store.Set<Transform>(projectile, Transform{placement});
	Collider projectileCollider;
	projectileCollider.Extent = Vector3{0.5f, 0.5f, 0.5f};
	store.Set<Collider>(projectile, projectileCollider);
	store.Set<RigidBody>(projectile, RigidBody{.Kind = BodyKind::Kinematic});
	store.Set<Simulated>(projectile, Simulated{});
	store.Set<Motion>(projectile, Motion{});

	const Entity terrain = store.Create();
	store.Set<Transform>(terrain, Transform{CFrame{Vector3{3.0f, 1.4f, -1.0f}}});
	Collider terrainCollider;
	terrainCollider.Extent = Vector3{0.5f, 0.5f, 0.5f};
	store.Set<Collider>(terrain, terrainCollider);

	Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	scheduler.Tick(store, TICK);

	const Vector3 &after = store.Get<Transform>(projectile)->Frame.Position;
	CHECK(after.X == Approx(placement.Position.X));
	CHECK(after.Y == Approx(placement.Position.Y));
	CHECK(after.Z == Approx(placement.Position.Z));
	CHECK(store.Resource<PhysicsWorld>()->DynamicColliders() == 1);
	CHECK(store.Resource<PhysicsWorld>()->StaticColliders() == 1);
}

TEST_CASE("two runs of one scene tick to identical bytes", "[physics][pipeline]") {
	// Same binary, same platform, same result. A snapshot rather than a
	// field-by-field comparison, because the snapshot
	// is what `just determinism` compares and it also catches a component whose
	// padding reached the file uninitialised.
	const auto run = [](int ticks) {
		Store store("pipeline.determinism");
		BuildScene(store);

		Scheduler scheduler;
		RegisterPhysicsSystems(scheduler);
		for (int tick = 0; tick < ticks; tick++) {
			scheduler.Tick(store, TICK);
		}

		ByteWriter writer;
		REQUIRE(store.Save(writer));

		const std::span<const std::byte> bytes = writer.Bytes();
		return std::vector<std::byte>(bytes.begin(), bytes.end());
	};

	const std::vector<std::byte> first = run(2);
	const std::vector<std::byte> second = run(2);

	REQUIRE_FALSE(first.empty());
	CHECK(first == second);

	// And a different number of ticks is a different world, so the comparison
	// above is comparing something rather than two copies of an empty buffer.
	CHECK_FALSE(run(3) == first);
}

TEST_CASE("a snapshot carries the cell size and nothing derived", "[physics][pipeline]") {
	// The grids, the proxies and the pair list are all functions of `Transform`
	// and `Collider`, which the same snapshot already carries. Writing them
	// would be a second copy of one fact, and it would tie the format to a
	// grid's internal layout.
	Store store("pipeline.snapshot");
	BuildScene(store);

	Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	scheduler.Tick(store, TICK);
	REQUIRE(store.Resource<PhysicsWorld>()->StaticColliders() == 1);

	ByteWriter writer;
	REQUIRE(store.Save(writer));

	Store restored("pipeline.snapshot");
	engine::core::ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));

	const PhysicsWorld &world = *restored.Resource<PhysicsWorld>();
	CHECK(world.CellSize() == Approx(1.0f));

	// Restored stale, so the first sync after a load rebuilds rather than
	// querying an index describing the world the snapshot was taken from.
	CHECK(world.StaticDirty());
	CHECK(world.StaticColliders() == 0);
	CHECK(world.Pairs().empty());
}

TEST_CASE("a part authored the way a script authors one falls", "[physics][pipeline]") {
	// **The case `D00039` was about, and the one every other case here skips.**
	// Everything above builds its scene by writing components directly, which
	// proves the pipeline and proves nothing about the path a game takes: a
	// script says `Instance.new("Part")` and `part.Anchored = false`, and what
	// that produces is the class table's business rather than this module's.
	//
	// The module was complete, tested, benchmarked and connected to nothing for
	// four versions. Nobody noticed because every world this engine shipped was
	// anchored throughout - so this asserts the join rather than either side.
	engine::scene::RegisterSceneClasses();
	RegisterPhysicsComponents();

	Store store("pipeline.authored");

	const engine::ecs::ClassId partClass = engine::ecs::Classes::Find(Name("Part"));
	REQUIRE(partClass.IsValid());

	// The floor, anchored - which is what an author writes and is why every
	// existing example simulates nothing.
	const Entity floor = store.CreateInstance(partClass);
	REQUIRE(floor != engine::ecs::NULL_ENTITY);
	{
		const bool anchored = true;
		REQUIRE(store.SetProperty(floor, Name("Anchored"), &anchored, sizeof(anchored)));

		const engine::core::Vector3 size{40.0f, 1.0f, 40.0f};
		REQUIRE(store.SetProperty(floor, Name("Size"), &size, sizeof(size)));

		const engine::core::CFrame at{engine::core::Vector3{0.0f, -0.5f, 0.0f}};
		REQUIRE(store.SetProperty(floor, Name("CFrame"), &at, sizeof(at)));
	}

	// And a block above it, unanchored. **Setting this false is what gives a
	// part a rigid body** - `scene::Part` refuses one to an anchored part - so
	// this single line is the difference between a scene that simulates and
	// every scene this repository shipped before v0.13.
	const Entity block = store.CreateInstance(partClass);
	REQUIRE(block != engine::ecs::NULL_ENTITY);
	{
		const bool anchored = false;
		REQUIRE(store.SetProperty(block, Name("Anchored"), &anchored, sizeof(anchored)));

		const engine::core::Vector3 size{2.0f, 2.0f, 2.0f};
		REQUIRE(store.SetProperty(block, Name("Size"), &size, sizeof(size)));

		const engine::core::CFrame at{engine::core::Vector3{0.0f, 12.0f, 0.0f}};
		REQUIRE(store.SetProperty(block, Name("CFrame"), &at, sizeof(at)));
	}

	// The calls a host makes, which until v0.13 no host made.
	PreparePhysicsWorld(store);

	Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);

	// **And the weight, which is a separate feature.** This module deliberately
	// has no gravity - a top-down game should not have to switch one off - so
	// the pipeline alone integrates every body at zero acceleration for ever.
	// That is not a hypothetical: this case failed exactly that way when it was
	// first written against the pipeline alone, which is how the missing half
	// was found.
	engine::scene::PrepareGravity(store);
	engine::scene::RegisterGravitySystem(scheduler);

	const auto heightOf = [&store](Entity instance) {
		const Transform *transform = store.Get<Transform>(instance);
		return transform == nullptr ? 0.0f : transform->Frame.Position.Y;
	};

	const float started = heightOf(block);
	CHECK(started == Approx(12.0f).margin(0.001));

	for (int tick = 0; tick < 240; tick++) {
		scheduler.Tick(store, TICK);
	}

	// **It fell**, which is the whole claim. A block that is still at twelve
	// metres after four seconds is a world whose bodies are not being
	// integrated - the state this engine was in until something called the two
	// functions above.
	CHECK(heightOf(block) < started - 1.0f);

	// **And it stopped**, which is the other half and is the harder one. A
	// block that has fallen through the floor is not simulation working, it is
	// the narrow phase missing - and it looks identical to success in any test
	// that only asserts the fall.
	CHECK(heightOf(block) > -2.0f);

	// The anchored floor did not move, because an anchored part carries the
	// `scene::Anchored` tag and so is never a body the solver may push. If this
	// ever fails, "anchored" has stopped meaning what every example in this
	// repository relies on it meaning.
	CHECK(heightOf(floor) == Approx(-0.5f).margin(0.001));

	// **The world's own index is deliberately not asserted here.** The counts
	// move as a body comes to rest, and what this case is about is the join
	// between the class table and the pipeline rather than the pipeline's
	// bookkeeping - which the cases above already pin against a scene they
	// build themselves. Asserting an internal from here would be a second
	// opinion about something this file is not the authority on.
	CHECK(store.Resource<PhysicsWorld>() != nullptr);
}

TEST_CASE("a block lands on generated terrain and rests there", "[physics][pipeline][terrain]") {
	// The ground is streamed chunks of editable mesh and nothing else, so
	// resting proves a chunk is baked and collided on the authority. A chunk
	// is minted in the predicted range, so its id is above the block's and the
	// pair is solved with the mesh second.
	engine::scene::RegisterSceneClasses();
	RegisterPhysicsComponents();
	Store store("pipeline.terrain");

	engine::scene::Terrain &recipe = engine::scene::TerrainOf(store);
	recipe.Generator = Name("Flat");
	recipe.ChunkExtent = 32.0f;
	recipe.ChunkResolution = 4;
	recipe.ViewDistance = 16.0f;
	recipe.Enabled = true;

	const Entity eye = store.Create();
	store.Set(eye, Transform{CFrame{Vector3{0.0f, 5.0f, 0.0f}}});
	store.SetResource(engine::scene::ActiveCamera{eye});

	const Entity block = store.CreateInstance(engine::ecs::Classes::Find(Name("Part")));
	REQUIRE(block != engine::ecs::NULL_ENTITY);
	REQUIRE(store.SetParent(block, engine::scene::WorkspaceOf(store)));
	const bool anchored = false;
	REQUIRE(store.SetProperty(block, Name("Anchored"), &anchored, sizeof(anchored)));
	const Vector3 size{2.0f, 2.0f, 2.0f};
	REQUIRE(store.SetProperty(block, Name("Size"), &size, sizeof(size)));
	const CFrame at{Vector3{3.0f, 6.0f, 3.0f}};
	REQUIRE(store.SetProperty(block, Name("CFrame"), &at, sizeof(at)));

	PreparePhysicsWorld(store);
	Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	engine::scene::RegisterTerrainSystem(scheduler);
	engine::scene::PrepareGravity(store);
	engine::scene::RegisterGravitySystem(scheduler);

	for (int tick = 0; tick < 180; tick++)
		scheduler.Tick(store, TICK);

	CHECK(store.Query<const engine::scene::TerrainChunk>().Count() == 4);
	CHECK(store.Get<Transform>(block)->Frame.Position.Y == Approx(1.0f).margin(0.1));

	// The ground still holds the block up in a world restored from a snapshot,
	// and in one whose snapshot is older than the mark that says so.
	for (const bool marked : {true, false}) {
		CAPTURE(marked);
		if (!marked) {
			std::vector<Entity> chunks;
			store.Each<const engine::scene::TerrainChunk>(
				[&](Entity chunk, const engine::scene::TerrainChunk &) { chunks.push_back(chunk); }
			);
			for (const Entity chunk : chunks)
				store.Remove<engine::scene::HostDerived>(chunk);
		}
		ByteWriter writer;
		REQUIRE(store.Save(writer));
		Store restored("pipeline.terrain.restored");
		engine::core::ByteReader reader(writer.Bytes());
		REQUIRE(restored.Load(reader));
		PreparePhysicsWorld(restored);
		restored.SetResource(engine::scene::ActiveCamera{eye});
		REQUIRE(restored.Alive(block));
		for (int tick = 0; tick < 60; tick++)
			scheduler.Tick(restored, TICK);
		CHECK(restored.Query<const engine::scene::TerrainChunk>().Count() == 4);
		CHECK(restored.Get<Transform>(block)->Frame.Position.Y == Approx(1.0f).margin(0.1));
		const engine::core::Ray down{Vector3{-6.0f, 5.0f, -6.0f}, -Vector3::YAxis};
		const auto ground = engine::physics::Raycast(restored, down, 20.0f);
		REQUIRE(ground.has_value());
		CHECK(restored.Has<engine::scene::TerrainChunk>(ground->Owner));
	}
}

TEST_CASE("parts stored outside Workspace are neither indexed nor moved", "[physics][pipeline]") {
	// Roblox simulates only Workspace. A game that keeps its maps in
	// ServerStorage had every stored part in the static index, colliding where
	// nothing was drawn and rebuilt over whenever one anchored part appeared.
	engine::scene::RegisterSceneClasses();
	Store store("pipeline.storage");
	engine::scene::InstallServices(store);
	PreparePhysicsWorld(store);
	const Entity workspace = engine::scene::WorkspaceOf(store);
	const Entity storage = engine::scene::ServiceOf(store, engine::ecs::Classes::Find(Name("ServerStorage")));
	REQUIRE(storage != engine::ecs::NULL_ENTITY);

	const auto place = [&store](Entity parent, const Vector3 &position, bool moving) {
		const Entity entity = store.CreateInstance(engine::scene::PartClass(), "Part");
		store.Set<Transform>(entity, Transform{CFrame{position}});
		Collider collider;
		collider.Extent = Vector3{0.5f, 0.5f, 0.5f};
		store.Set<Collider>(entity, collider);
		if (moving) {
			store.Set<Motion>(entity, Motion{Vector3{0.0f, -5.0f, 0.0f}, Vector3::Zero});
			store.Set(entity, engine::scene::Simulated{});
		}
		REQUIRE(store.SetParent(entity, parent));
		return entity;
	};
	place(workspace, Vector3{0.0f, 0.0f, 0.0f}, false);
	place(storage, Vector3{10.0f, 0.0f, 0.0f}, false);
	const Entity stored = place(storage, Vector3{20.0f, 5.0f, 0.0f}, true);

	Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	engine::scene::RegisterGravitySystem(scheduler);
	for (int tick = 0; tick < 10; tick++)
		scheduler.Tick(store, TICK);

	const PhysicsWorld &world = *store.Resource<PhysicsWorld>();
	CHECK(world.StaticColliders() == 1);
	CHECK(world.DynamicColliders() == 0);
	CHECK(store.Get<Transform>(stored)->Frame.Position.Y == Approx(5.0f));
	// Gravity adds nothing to a body it never moves, so it does not leave
	// storage carrying the speed of ten ticks of falling.
	CHECK(store.Get<Motion>(stored)->Linear.Y == Approx(-5.0f));

	// Brought into the world, it simulates from the next tick.
	REQUIRE(store.SetParent(stored, workspace));
	for (int tick = 0; tick < 10; tick++)
		scheduler.Tick(store, TICK);
	CHECK_FALSE(store.Has<engine::scene::OutsideWorld>(stored));
	CHECK(world.DynamicColliders() == 1);
	CHECK(store.Get<Transform>(stored)->Frame.Position.Y < 5.0f);
}

TEST_CASE(
	"an authority collides with the local parts every host derives, and no others", "[physics][pipeline]"
) {
	// A trunk grown from a replicated recipe is a local part, as a chunk of
	// generated ground is. The clients stand the same one, so an authority that
	// left it out would let a body through what its clients see it stopped by.
	engine::scene::RegisterSceneClasses();
	Store store("pipeline.derived");
	engine::scene::InstallServices(store);
	PreparePhysicsWorld(store);
	const Entity workspace = engine::scene::WorkspaceOf(store);

	const auto place = [&](const Vector3 &position) {
		const Entity entity = store.CreateInstance(engine::scene::PartClass(), "Part");
		store.Set<Transform>(entity, Transform{CFrame{position}});
		Collider collider;
		collider.Extent = Vector3{0.5f, 0.5f, 0.5f};
		store.Set<Collider>(entity, collider);
		return entity;
	};
	const auto body = [&](const Vector3 &position) {
		const Entity entity = place(position);
		store.Set<Motion>(entity, Motion{});
		store.Set(entity, Simulated{});
		REQUIRE(store.SetParent(entity, workspace));
		return entity;
	};
	const Entity derived = place(Vector3{0.0f, 0.0f, 0.0f});
	store.Set(derived, engine::ecs::ClientLocal{});
	store.Set(derived, engine::scene::HostDerived{});
	REQUIRE(store.SetParent(derived, workspace));
	const Entity local = place(Vector3{10.0f, 0.0f, 0.0f});
	store.Set(local, engine::ecs::ClientLocal{});
	REQUIRE(store.SetParent(local, workspace));
	const Entity held = body(Vector3{0.0f, 2.0f, 0.0f});
	const Entity falls = body(Vector3{10.0f, 2.0f, 0.0f});

	Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	engine::scene::PrepareGravity(store);
	engine::scene::RegisterGravitySystem(scheduler);
	scheduler.Tick(store, TICK);
	// Now, because a body that has come to rest is indexed with the still ones.
	CHECK(store.Resource<PhysicsWorld>()->StaticColliders() == 1);
	for (int tick = 0; tick < 120; tick++)
		scheduler.Tick(store, TICK);

	CHECK(store.Get<Transform>(held)->Frame.Position.Y == Approx(1.0f).margin(0.05));
	CHECK(store.Get<Transform>(falls)->Frame.Position.Y < -2.0f);

	// A ray agrees with the bodies about both.
	const auto across = [&store](float x) {
		const engine::core::Ray ray{Vector3{x, 0.0f, -5.0f}, Vector3::ZAxis};
		return engine::physics::Raycast(store, ray, 10.0f);
	};
	const auto hit = across(0.0f);
	REQUIRE(hit.has_value());
	CHECK(hit->Owner == derived);
	CHECK_FALSE(across(10.0f).has_value());
}

// Streamed ground is hundreds of a client's own parts, and a tick has to know how many
// there are to index the rest.
TEST_CASE("a client's own parts are counted when they change and not every tick", "[physics][pipeline]") {
	engine::scene::RegisterSceneClasses();
	Store store("physics.pipeline.local-count");
	engine::scene::InstallServices(store);
	PreparePhysicsWorld(store);
	const Entity workspace = engine::scene::WorkspaceOf(store);
	int placed = 0;
	const auto place = [&](Entity parent) {
		const Entity entity = store.CreateInstance(engine::scene::PartClass(), "Part");
		store.Set<Transform>(entity, Transform{CFrame{Vector3{float(placed++) * 4.0f, 0.0f, 0.0f}}});
		Collider collider;
		collider.Extent = Vector3{0.5f, 0.5f, 0.5f};
		store.Set<Collider>(entity, collider);
		REQUIRE(store.SetParent(entity, parent));
		return entity;
	};
	std::vector<Entity> locals;
	for (int index = 0; index < 40; index++) {
		locals.push_back(place(workspace));
		store.Set(locals.back(), engine::ecs::ClientLocal{});
	}
	const Entity shared = place(workspace);
	const Entity body = place(workspace);
	store.Set<Motion>(body, Motion{});
	store.Set(body, Simulated{});

	Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	const auto walked = [&] {
		using engine::core::FrameGraph;
		FrameGraph::SetEnabled(true);
		FrameGraph::BeginFrame();
		scheduler.Tick(store, TICK);
		FrameGraph::EndFrame();
		double count = 0.0;
		for (const engine::core::FrameCount &row : FrameGraph::Counts())
			if (row.Name == "local colliders walked") count += row.Value;
		FrameGraph::SetEnabled(false);
		return count;
	};
	const auto still = [&] { return store.Resource<PhysicsWorld>()->StaticColliders(); };

	CHECK(walked() >= 40.0);
	(void)walked();
	CHECK(still() == 1);
	// A shared part that moves changes nothing about whose it is.
	for (int tick = 0; tick < 5; tick++) {
		store.GetMutable<Transform>(body)->Frame.Position.X += 0.1f;
		store.GetMutable<Transform>(shared)->Frame.Position.Z += 0.1f;
		CHECK(walked() == 0.0);
		CHECK(still() == 1);
	}

	// Each way a part may come to be shared or stop being so.
	const Entity below = place(locals[0]);
	CHECK(walked() >= 41.0);
	CHECK(still() == 1);
	REQUIRE(store.SetParent(below, workspace));
	(void)walked();
	CHECK(still() == 2);
	store.Set(locals[1], engine::scene::HostDerived{});
	(void)walked();
	CHECK(still() == 3);
	store.Remove<engine::ecs::ClientLocal>(locals[2]);
	(void)walked();
	CHECK(still() == 4);
	store.Remove<Collider>(locals[3]);
	(void)walked();
	CHECK(still() == 4);
	store.DestroyInstance(locals[4]);
	(void)walked();
	CHECK(still() == 4);
	CHECK(walked() == 0.0);
}

// A script slides a thousand still parts, some go, and some come to be a viewer's own.
// Workers look for those that no longer belong. Which bodies a tick simulates hangs on
// what it was charged, so the charges have to agree as well.
TEST_CASE("many still parts written at once come out alike on any number of workers", "[physics][pipeline]") {
	engine::scene::RegisterSceneClasses();
	constexpr size_t SIDE = 40;
	const auto spot = [](size_t at) {
		return Vector3{static_cast<float>(at % SIDE) * 1.5f, 0.0f, static_cast<float>(at / SIDE) * 1.5f};
	};
	struct Seen {
		uint64_t Work = 0, Built = 0;
		size_t Still = 0, Loose = 0;
		std::vector<Vector3> Bodies;
		bool operator==(const Seen &) const = default;
	};
	const auto run = [&](unsigned workers) {
		engine::parallel::Jobs::Stop();
		if (workers != 0) engine::parallel::Jobs::Start(workers);
		Store store("physics.pipeline.many-still");
		engine::scene::InstallServices(store);
		PreparePhysicsWorld(store);
		const Entity workspace = engine::scene::WorkspaceOf(store);
		const auto place = [&](const Vector3 &position) {
			const Entity entity = store.CreateInstance(engine::scene::PartClass(), "Part");
			store.Set<Transform>(entity, Transform{CFrame{position}});
			Collider collider;
			collider.Extent = Vector3{0.7f, 0.5f, 0.7f};
			store.Set<Collider>(entity, collider);
			REQUIRE(store.SetParent(entity, workspace));
			return entity;
		};
		std::vector<Entity> ground, bodies;
		for (size_t at = 0; at < SIDE * SIDE; at++)
			ground.push_back(place(spot(at)));
		for (size_t at = 0; at < 60; at++) {
			bodies.push_back(place(spot(at * 26) + Vector3{0.2f, 1.1f, 0.1f}));
			store.Set<Motion>(bodies.back(), Motion{});
			store.Set(bodies.back(), Simulated{});
		}
		// A viewer's own part, so that every collider is asked whose it is.
		const Entity mine = place(Vector3{-20.0f, 0.0f, 0.0f});
		store.Set(mine, engine::ecs::ClientLocal{});
		const Entity folder = store.CreateInstance(engine::scene::PartClass(), "Folder");
		REQUIRE(store.SetParent(folder, workspace));

		Scheduler scheduler;
		RegisterPhysicsSystems(scheduler);
		engine::scene::PrepareGravity(store);
		engine::scene::RegisterGravitySystem(scheduler);
		std::vector<Seen> ticks;
		for (int tick = 0; tick < 40; tick++) {
			for (size_t at = 0; at < ground.size() && tick % 4 != 3; at++) {
				const size_t what = (at * 31 + static_cast<size_t>(tick)) % 97;
				Entity &part = ground[at];
				if (what == 0) {
					store.DestroyInstance(part);
					part = place(spot(at));
				} else if (what == 1) {
					Collider collider = *store.Get<Collider>(part);
					collider.TouchDisabled = !collider.TouchDisabled;
					store.Set<Collider>(part, collider);
				} else if (what == 2 && tick % 8 == 0) {
					if (store.Has<engine::ecs::ClientLocal>(part))
						store.Remove<engine::ecs::ClientLocal>(part);
					else
						store.Set(part, engine::ecs::ClientLocal{});
				} else if (what < 60) {
					// Within its cells, as a rule.
					const Vector3 slid{0.0f, 0.002f * static_cast<float>(what % 5), 0.0f};
					store.Set<Transform>(part, Transform{CFrame{spot(at) + slid}});
				} else if (what == 60) {
					store.Set<Transform>(part, Transform{CFrame{spot(at) + Vector3{0.0f, -3.0f, 0.0f}}});
				}
			}
			// Nothing is written but the tree, so all are asked whether they belong.
			if (tick % 4 == 3)
				REQUIRE(store.SetParent(ground[static_cast<size_t>(tick)], tick % 8 == 3 ? folder : mine));
			PhysicsWorld &world = *PreparedWorldMutable(store);
			scheduler.Tick(store, TICK);
			Seen seen;
			seen.Work = engine::physics::PhysicsWorkBudgetOf(store)->Used;
			seen.Built = world.StaticRebuilds();
			seen.Still = world.StaticColliders();
			seen.Loose = world.LooseColliders();
			for (const Entity body : bodies)
				seen.Bodies.push_back(store.Get<Transform>(body)->Frame.Position);
			ticks.push_back(std::move(seen));
			store.ClearChanges();
		}
		return ticks;
	};
	const unsigned before = engine::parallel::Jobs::WorkerCount();
	const std::vector<Seen> alone = run(0);
	CHECK(std::ranges::any_of(alone, [](const Seen &seen) { return seen.Loose != 0; }));
	CHECK(alone.back().Still < alone.front().Still);
	// Parts that went, or became a viewer's own, are followed without a new grid.
	CHECK(alone.back().Built == 1);
	for (const unsigned workers : {1u, 5u}) {
		const std::vector<Seen> together = run(workers);
		for (size_t tick = 0; tick < alone.size(); tick++) {
			INFO(workers << " workers, tick " << tick);
			REQUIRE(together[tick] == alone[tick]);
		}
	}
	engine::parallel::Jobs::Stop();
	if (before != 0) engine::parallel::Jobs::Start(before);
}

// Lumps of bodies thrown at each other pass through every stage that shares its work
// out: fast pairs join into sets, predictions are ordered, islands are linked, and what
// moved is marked.
TEST_CASE("a crowd of fast bodies steps alike on any number of workers", "[physics][pipeline]") {
	constexpr size_t LUMPS = 96, SIDE = 3;
	struct Seen {
		std::vector<std::array<float, 13>> Frames;
		std::vector<uint64_t> Marked, Moving;
		size_t Contacts = 0;
		uint64_t Work = 0;
		bool operator==(const Seen &) const = default;
	};
	const auto run = [&](unsigned workers) {
		engine::parallel::Jobs::Stop();
		if (workers != 0) engine::parallel::Jobs::Start(workers);
		Store store("physics.pipeline.fast-crowd");
		PreparePhysicsWorld(store);
		// Published to clients, so a server watches it.
		store.Observe<Motion>();
		const auto place = [&](const Vector3 &at, const Vector3 &half) {
			const Entity entity = store.Create();
			store.Set<Transform>(entity, Transform{CFrame{at}});
			Collider collider;
			collider.Extent = half;
			store.Set<Collider>(entity, collider);
			return entity;
		};
		place(Vector3{0.0f, -1.0f, 0.0f}, Vector3{400.0f, 1.0f, 400.0f});
		std::vector<Entity> bodies;
		for (size_t lump = 0; lump < LUMPS; lump++) {
			const Vector3 middle{
				static_cast<float>(lump / 2 % 16) * 9.0f + static_cast<float>(lump % 2) * 4.0f,
				2.0f,
				static_cast<float>(lump / 32) * 9.0f
			};
			// Every fifth lump stands on the floor and is never thrown.
			const float speed = lump % 10 == 4 ? 0.0f : 90.0f;
			for (size_t at = 0; at < SIDE * SIDE * SIDE; at++) {
				const Vector3 offset{
					static_cast<float>(at % SIDE) * 0.55f,
					static_cast<float>(at / SIDE % SIDE) * 0.55f,
					static_cast<float>(at / (SIDE * SIDE)) * 0.55f
				};
				const Entity body = place(middle + offset, Vector3{0.25f, 0.25f, 0.25f});
				const Vector3 toward{
					lump % 2 == 0 ? speed : -speed, static_cast<float>(at % 4) * -3.0f, 0.0f
				};
				store.Set<Motion>(
					body, Motion{speed == 0.0f ? Vector3{} : toward, Vector3{0.0f, speed * 0.1f, 0.0f}}
				);
				store.Set<RigidBody>(body, RigidBody{});
				store.Set(body, Simulated{});
				bodies.push_back(body);
			}
		}
		Scheduler scheduler;
		RegisterPhysicsSystems(scheduler);
		std::vector<Seen> ticks;
		for (int tick = 0; tick < 9; tick++) {
			store.ClearChanges();
			scheduler.Tick(store, TICK);
			Seen seen;
			for (const Entity body : bodies) {
				const CFrame &frame = store.Get<Transform>(body)->Frame;
				const auto turn = frame.Rotation();
				const Motion &motion = *store.Get<Motion>(body);
				seen.Frames.push_back(
					{frame.Position.X,
					 frame.Position.Y,
					 frame.Position.Z,
					 turn.x,
					 turn.y,
					 turn.z,
					 turn.w,
					 motion.Linear.X,
					 motion.Linear.Y,
					 motion.Linear.Z,
					 motion.Angular.X,
					 motion.Angular.Y,
					 motion.Angular.Z}
				);
			}
			store.EachChanged<const Transform>([&](Entity entity, const Transform &) {
				seen.Marked.push_back(entity.Id);
			});
			store.EachChanged<const Motion>([&](Entity entity, const Motion &) {
				seen.Moving.push_back(entity.Id);
			});
			seen.Contacts = PreparedWorld(store)->Manifolds().size();
			seen.Work = engine::physics::PhysicsWorkBudgetOf(store)->Used;
			ticks.push_back(std::move(seen));
		}
		return ticks;
	};
	const unsigned before = engine::parallel::Jobs::WorkerCount();
	const std::vector<Seen> alone = run(0);
	CHECK(alone.back().Contacts > 1'000);
	CHECK(alone.back().Moving.size() > LUMPS);
	for (const unsigned workers : {1u, 5u}) {
		const std::vector<Seen> together = run(workers);
		for (size_t tick = 0; tick < alone.size(); tick++) {
			INFO(workers << " workers, tick " << tick);
			REQUIRE((together[tick] == alone[tick]));
		}
	}
	engine::parallel::Jobs::Stop();
	if (before != 0) engine::parallel::Jobs::Start(before);
}
