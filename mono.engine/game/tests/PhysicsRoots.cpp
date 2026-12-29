// Workspace and every ViewportFrame whose PhysicsEnabled is true are physics
// roots, each with its own physics world. Here because only `game` links both
// the ViewportFrame class (gui) and the physics pipeline.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/Values.hpp>
#include <engine/physics/Observation.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <random>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.game.physicsroots")

namespace {
	using namespace engine;

	const ecs::PropertyDescriptor *
	PropertyOf(const ecs::Store &store, ecs::Entity instance, std::string_view name) {
		for (const auto &descriptor : ecs::Classes::Describe(store.ClassOf(instance)).Properties)
			if (descriptor.Name.Text() == name) return &descriptor;
		return nullptr;
	}

	bool SetPhysicsEnabled(ecs::Store &store, ecs::Entity frame, bool enabled) {
		const ecs::PropertyDescriptor *descriptor = PropertyOf(store, frame, "PhysicsEnabled");
		if (descriptor == nullptr) return false;
		game::PropertyValue value;
		value.Type = ecs::PropertyType::Bool;
		value.Bool = enabled;
		return game::WriteProperty(store, frame, *descriptor, value);
	}

	bool PhysicsEnabled(ecs::Store &store, ecs::Entity frame) {
		const ecs::PropertyDescriptor *descriptor = PropertyOf(store, frame, "PhysicsEnabled");
		REQUIRE(descriptor != nullptr);
		game::PropertyValue value;
		REQUIRE(game::ReadProperty(store, frame, *descriptor, value));
		return value.Bool;
	}

	ecs::Entity StarterGui(const ecs::Store &store) {
		return scene::ServiceOf(store, ecs::Classes::Find(core::Name("StarterGui")));
	}

	ecs::Entity ViewportFrame(ecs::Store &store, ecs::Entity parent, std::string_view name = "View") {
		const ecs::Entity frame = store.CreateInstance(ecs::Classes::Find(core::Name("ViewportFrame")), name);
		REQUIRE(store.SetParent(frame, parent));
		return frame;
	}
}

TEST_CASE("a ViewportFrame is a physics root exactly while PhysicsEnabled is true", "[game][physics-roots]") {
	game::RegisterGameClasses();
	ecs::Store store("roots.membership");
	const ecs::Entity workspace = scene::InstallServices(store);
	const ecs::Entity gui = StarterGui(store);
	REQUIRE(gui != ecs::NULL_ENTITY);
	const ecs::Entity frame = ViewportFrame(store, gui);
	const ecs::Entity model = store.CreateInstance(ecs::Classes::Find(core::Name("Model")), "Model");
	REQUIRE(store.SetParent(model, frame));
	const ecs::Entity part = store.CreateInstance(scene::PartClass(), "Part");
	REQUIRE(store.SetParent(part, model));
	const ecs::Entity floor = store.CreateInstance(scene::PartClass(), "Floor");
	REQUIRE(store.SetParent(floor, workspace));

	scene::SyncWorldMembership(store);
	CHECK(store.Has<scene::PhysicsRoot>(workspace));
	CHECK_FALSE(store.Has<scene::PhysicsRoot>(frame));
	CHECK_FALSE(PhysicsEnabled(store, frame));
	CHECK(scene::PhysicsInert(store, part));
	CHECK(scene::PhysicsRootOf(store, part) == ecs::NULL_ENTITY);
	CHECK(scene::PhysicsRootOf(store, floor) == workspace);
	CHECK_FALSE(store.Has<scene::PhysicsRootMember>(floor));

	REQUIRE(SetPhysicsEnabled(store, frame, true));
	CHECK(PhysicsEnabled(store, frame));
	scene::SyncWorldMembership(store);
	CHECK(store.Has<scene::PhysicsRoot>(frame));
	CHECK_FALSE(store.Has<scene::PhysicsRootMember>(frame));
	CHECK(scene::PhysicsRootOf(store, model) == frame);
	CHECK(scene::PhysicsRootOf(store, part) == frame);
	CHECK_FALSE(scene::PhysicsInert(store, part));
	// Still storage as far as Workspace is concerned.
	CHECK(store.Has<scene::OutsideWorld>(part));

	// A part moved out of the frame leaves its world, and one moved in joins it.
	REQUIRE(store.SetParent(part, gui));
	scene::SyncWorldMembership(store);
	CHECK_FALSE(store.Has<scene::PhysicsRootMember>(part));
	CHECK(scene::PhysicsInert(store, part));
	REQUIRE(store.SetParent(part, model));
	scene::SyncWorldMembership(store);
	CHECK(scene::PhysicsRootOf(store, part) == frame);

	// The nearest enabled frame wins.
	const ecs::Entity inner = ViewportFrame(store, model);
	const ecs::Entity nested = store.CreateInstance(scene::PartClass(), "Nested");
	REQUIRE(store.SetParent(nested, inner));
	scene::SyncWorldMembership(store);
	CHECK(scene::PhysicsRootOf(store, nested) == frame);
	REQUIRE(SetPhysicsEnabled(store, inner, true));
	scene::SyncWorldMembership(store);
	CHECK(scene::PhysicsRootOf(store, nested) == inner);
	CHECK(scene::PhysicsRootOf(store, inner) == frame);

	REQUIRE(SetPhysicsEnabled(store, frame, false));
	REQUIRE(SetPhysicsEnabled(store, inner, false));
	scene::SyncWorldMembership(store);
	CHECK_FALSE(store.Has<scene::PhysicsRoot>(frame));
	CHECK(scene::PhysicsInert(store, part));
	CHECK(scene::PhysicsInert(store, nested));
	CHECK(store.Query<const scene::PhysicsRootMember>().Count() == 0);
}

TEST_CASE("PhysicsEnabled survives a world document", "[game][physics-roots]") {
	game::RegisterGameClasses();
	world::Universe universe;
	world::WorldSettings settings;
	settings.Name = core::Name("Roots");
	const world::WorldId original = universe.Create(settings);
	universe.Enter(original, [&](ecs::Store &store) {
		scene::InstallServices(store);
		const ecs::Entity on = ViewportFrame(store, StarterGui(store), "On");
		REQUIRE(SetPhysicsEnabled(store, on, true));
		ViewportFrame(store, StarterGui(store), "Off");
	});
	std::string error;
	const std::string document = game::WriteWorldDocument(universe, original, error);
	INFO(error);
	REQUIRE_FALSE(document.empty());
	const world::WorldId restored =
		game::ReadWorldDocument(universe, document, core::Name("Restored"), error);
	INFO(error);
	REQUIRE(restored.IsValid());
	universe.Enter(restored, [&](ecs::Store &store) {
		const ecs::Entity on = store.FindFirstChild(StarterGui(store), "On");
		const ecs::Entity off = store.FindFirstChild(StarterGui(store), "Off");
		REQUIRE(on != ecs::NULL_ENTITY);
		REQUIRE(off != ecs::NULL_ENTITY);
		CHECK(PhysicsEnabled(store, on));
		CHECK_FALSE(PhysicsEnabled(store, off));
		scene::SyncWorldMembership(store);
		CHECK(store.Has<scene::PhysicsRoot>(on));
		CHECK_FALSE(store.Has<scene::PhysicsRoot>(off));
	});
}

namespace {
	// A world stepping physics and gravity the way a host does.
	struct Simulation {
		ecs::Store Store{"roots.step"};
		ecs::Scheduler Systems;
		ecs::Entity Workspace;
		ecs::Entity Gui;

		Simulation() {
			game::RegisterGameClasses();
			physics::RegisterPhysicsComponents();
			Workspace = scene::InstallServices(Store);
			Gui = StarterGui(Store);
			physics::PreparePhysicsWorld(Store);
			scene::PrepareGravity(Store);
			scene::RegisterGravitySystem(Systems);
			physics::RegisterPhysicsSystems(Systems);
		}

		void Run(int ticks) {
			for (int tick = 0; tick < ticks; ++tick)
				Systems.Tick(Store, 1.0f / 60.0f);
		}

		ecs::Entity
		Part(ecs::Entity parent, const core::Vector3 &at, const core::Vector3 &size, bool simulated) {
			scene::PartDesc desc;
			desc.Frame = core::CFrame(at);
			desc.Size = size;
			desc.Simulated = simulated;
			const ecs::Entity part = scene::MakePart(Store, desc);
			REQUIRE(part != ecs::NULL_ENTITY);
			REQUIRE(Store.SetParent(part, parent));
			return part;
		}

		float Height(ecs::Entity part) const {
			return Store.Get<scene::Transform>(part)->Frame.Position.Y;
		}
	};
}

TEST_CASE("a ViewportFrame simulates its own parts only while PhysicsEnabled", "[game][physics-roots]") {
	Simulation world;
	const ecs::Entity frame = ViewportFrame(world.Store, world.Gui);
	// The frame's floor is at y = 0, Workspace's at y = 5, and both crates
	// start at y = 10 over the same ground.
	world.Part(frame, {0, -0.5f, 0}, {20, 1, 20}, false);
	const ecs::Entity crate = world.Part(frame, {0, 10, 0}, {2, 2, 2}, true);
	const ecs::Entity ledge = world.Part(world.Workspace, {0, 4.5f, 0}, {20, 1, 20}, false);
	const ecs::Entity twin = world.Part(world.Workspace, {0, 10, 0}, {2, 2, 2}, true);

	// PhysicsEnabled false: the frame's crate is storage and stays put.
	world.Run(60);
	CHECK(world.Height(crate) == 10.0f);
	CHECK(world.Height(twin) < 10.0f);

	// True: it falls through Workspace's ledge, which is another world, and
	// lands on the frame's own floor.
	REQUIRE(SetPhysicsEnabled(world.Store, frame, true));
	world.Run(240);
	CHECK(world.Height(crate) == Catch::Approx(1.0f).margin(0.1f));
	CHECK(world.Height(twin) == Catch::Approx(6.0f).margin(0.1f));
	CHECK(world.Height(ledge) == 4.5f);

	// Each world holds only its own floor and crate. The settled crate
	// sleeps, and a sleeping body sits in the static index.
	const physics::PhysicsWorld *workspace = physics::PhysicsWorldOfRoot(world.Store, world.Workspace);
	const physics::PhysicsWorld *own = physics::PhysicsWorldOfRoot(world.Store, frame);
	REQUIRE(workspace != nullptr);
	REQUIRE(own != nullptr);
	CHECK(workspace != own);
	CHECK(own->StaticColliders() + own->DynamicColliders() == 2);
	CHECK(workspace->StaticColliders() + workspace->DynamicColliders() == 2);

	// False again: the frame's world is dropped and the crate freezes where it is.
	REQUIRE(scene::PivotTo(world.Store, crate, core::CFrame(core::Vector3{0, 10, 0})));
	REQUIRE(SetPhysicsEnabled(world.Store, frame, false));
	world.Run(30);
	CHECK(physics::PhysicsWorldOfRoot(world.Store, frame) == nullptr);
	CHECK(world.Height(crate) == 10.0f);

	// True once more starts a fresh world, and the crate falls again.
	REQUIRE(SetPhysicsEnabled(world.Store, frame, true));
	world.Run(240);
	CHECK(world.Height(crate) == Catch::Approx(1.0f).margin(0.1f));

	// The crate slept on the frame's floor. Moved into Workspace, where
	// nothing is under it, it wakes and falls.
	REQUIRE(world.Store.SetParent(crate, world.Workspace));
	world.Run(30);
	CHECK(world.Height(crate) < 0.0f);
}

TEST_CASE("two physics roots step without touching each other's state", "[game][physics-roots]") {
	// The same frame and crate, stepped alone and then beside a second frame
	// whose crowded pile sits at the same coordinates.
	const auto trajectory = [](bool crowded) {
		Simulation world;
		const ecs::Entity frame = ViewportFrame(world.Store, world.Gui);
		REQUIRE(SetPhysicsEnabled(world.Store, frame, true));
		world.Part(frame, {0, -0.5f, 0}, {20, 1, 20}, false);
		const ecs::Entity crate = world.Part(frame, {0, 6, 0}, {2, 2, 2}, true);
		if (crowded) {
			const ecs::Entity other = ViewportFrame(world.Store, world.Gui);
			REQUIRE(SetPhysicsEnabled(world.Store, other, true));
			world.Part(other, {0, 2, 0}, {20, 1, 20}, false);
			for (int index = 0; index < 8; ++index)
				world.Part(other, {0, 4.0f + 2.5f * static_cast<float>(index), 0}, {2, 2, 2}, true);
		}
		std::vector<core::Vector3> path;
		for (int tick = 0; tick < 180; ++tick) {
			world.Run(1);
			path.push_back(world.Store.Get<scene::Transform>(crate)->Frame.Position);
		}
		return path;
	};
	const std::vector<core::Vector3> alone = trajectory(false);
	const std::vector<core::Vector3> beside = trajectory(true);
	REQUIRE(alone.size() == beside.size());
	for (size_t tick = 0; tick < alone.size(); ++tick) {
		INFO("tick " << tick);
		CHECK(alone[tick] == beside[tick]);
	}
	CHECK(alone.back().Y == Catch::Approx(1.0f).margin(0.1f));
}

TEST_CASE("every physics root records its own stages", "[game][physics-roots]") {
	Simulation world;
	const ecs::Entity frame = ViewportFrame(world.Store, world.Gui);
	world.Part(frame, {0, -0.5f, 0}, {20, 1, 20}, false);
	world.Part(frame, {0, 5, 0}, {2, 2, 2}, true);
	world.Part(world.Workspace, {0, -0.5f, 0}, {20, 1, 20}, false);
	for (int crate = 0; crate < 3; crate++)
		world.Part(world.Workspace, {static_cast<float>(crate) * 4.0f, 5, 0}, {2, 2, 2}, true);
	REQUIRE(SetPhysicsEnabled(world.Store, frame, true));
	world.Store.AskHooks(core::HookConsumer::Host, core::HookFamily::Physics);
	world.Run(2);

	std::array<size_t, physics::PHYSICS_OBSERVATION_BOUNDARY_COUNT> workspace{};
	std::array<size_t, physics::PHYSICS_OBSERVATION_BOUNDARY_COUNT> own{};
	for (const auto &record : physics::CopyPhysicsObservationRecords(world.Store)) {
		REQUIRE((record.Root == 0 || record.Root == frame.Id));
		(record.Root == 0 ? workspace : own)[static_cast<size_t>(record.Boundary)]++;
	}
	for (size_t at = 0; at < workspace.size(); at++) {
		CAPTURE(physics::PhysicsObservationHooks()[at]);
		CHECK(workspace[at] == 2);
		// Queries of every root count together, in Workspace's record.
		CHECK(own[at] == (at == static_cast<size_t>(physics::PhysicsObservationBoundary::Queries) ? 0 : 2));
	}
	CHECK(physics::LastPhysicsValue(world.Store, physics::PhysicsField::MovingBodies) == 3);
	CHECK(physics::LastPhysicsValue(world.Store, physics::PhysicsField::MovingBodies, frame.Id) == 1);
	CHECK(physics::LastPhysicsValue(world.Store, physics::PhysicsField::StaticProxies, frame.Id) == 1);
}

TEST_CASE("a raycast hits only the colliders of the root it asks", "[game][physics-roots]") {
	Simulation world;
	const ecs::Entity frame = ViewportFrame(world.Store, world.Gui);
	REQUIRE(SetPhysicsEnabled(world.Store, frame, true));
	const ecs::Entity inside = world.Part(frame, {0, 2, 0}, {4, 1, 4}, false);
	const ecs::Entity floor = world.Part(world.Workspace, {0, -2, 0}, {4, 1, 4}, false);
	world.Run(2);

	const core::Ray down{{0, 10, 0}, {0, -1, 0}};
	const auto workspace = physics::Raycast(world.Store, down, 100.0f);
	REQUIRE(workspace.has_value());
	CHECK(workspace->Owner == floor);

	physics::PhysicsQueryParams own;
	own.Root = frame;
	const auto framed = physics::Raycast(world.Store, down, 100.0f, own);
	REQUIRE(framed.has_value());
	CHECK(framed->Owner == inside);

	std::array<ecs::Entity, 4> found{};
	const auto overlap =
		physics::OverlapBox(world.Store, core::AABB::FromCentre({0, 0, 0}, {5, 5, 5}), {}, found);
	REQUIRE(overlap.Written == 1);
	CHECK(found[0] == floor);

	const auto framedOverlap = physics::OverlapBox(
		world.Store, core::AABB::FromCentre({0, 0, 0}, {5, 5, 5}), {.Root = frame}, found
	);
	REQUIRE(framedOverlap.Written == 1);
	CHECK(found[0] == inside);
}

TEST_CASE("a wall of a physics root is found where a script put it after the step", "[game][physics-roots]") {
	Simulation world;
	const ecs::Entity frame = ViewportFrame(world.Store, world.Gui);
	REQUIRE(SetPhysicsEnabled(world.Store, frame, true));
	const ecs::Entity wall = world.Part(frame, {0, 0, 0}, {4, 4, 4}, false);
	const ecs::Entity spare = world.Part(frame, {-40, 0, 0}, {4, 4, 4}, false);
	const ecs::Entity other = ViewportFrame(world.Store, world.Gui);
	REQUIRE(SetPhysicsEnabled(world.Store, other, true));
	const ecs::Entity beside = world.Part(other, {0, 0, 0}, {4, 4, 4}, false);
	const auto found = [&](ecs::Entity root, float x) {
		const auto hit = physics::Raycast(world.Store, {{x, 50, 0}, {0, -1, 0}}, 100.0f, {.Root = root});
		return hit ? hit->Owner : ecs::NULL_ENTITY;
	};
	world.Run(3);
	REQUIRE(found(frame, 0) == wall);

	// As a script's heartbeat and the host run: after the step, with the change
	// marks cleared before the next one.
	const auto put = [&](ecs::Entity part, float x) {
		world.Store.Set(part, scene::Transform{core::CFrame{core::Vector3{x, 0, 0}}});
		world.Store.ClearChanges();
		world.Run(1);
	};
	put(wall, 20);
	CHECK(found(frame, 20) == wall);
	CHECK(found(frame, 0) == ecs::NULL_ENTITY);
	CHECK(found(other, 0) == beside);

	// One wall gone and one come in the same gap leaves the count as it was.
	world.Store.Destroy(spare);
	const ecs::Entity fresh = world.Part(frame, {40, 0, 0}, {4, 4, 4}, false);
	world.Store.ClearChanges();
	world.Run(1);
	CHECK(found(frame, 40) == fresh);
	CHECK(found(frame, -40) == ecs::NULL_ENTITY);

	// Given to the other frame and back in the gap, it belongs where it is.
	const auto give = [&](ecs::Entity to) {
		REQUIRE(world.Store.SetParent(wall, to));
		world.Store.ClearChanges();
		world.Run(1);
	};
	give(other);
	CHECK(found(other, 20) == wall);
	CHECK(found(frame, 20) == ecs::NULL_ENTITY);
	give(frame);
	CHECK(found(other, 20) == ecs::NULL_ENTITY);
	CHECK(found(frame, 20) == wall);

	// A frame switched off and on again has missed nothing.
	REQUIRE(SetPhysicsEnabled(world.Store, frame, false));
	REQUIRE(SetPhysicsEnabled(world.Store, other, false));
	put(wall, 60);
	REQUIRE(SetPhysicsEnabled(world.Store, frame, true));
	world.Run(2);
	CHECK(found(frame, 60) == wall);
	put(wall, 80);
	CHECK(found(frame, 80) == wall);
	CHECK(found(frame, 60) == ecs::NULL_ENTITY);
}

TEST_CASE("a weld or joint between two physics roots is refused", "[game][physics-roots]") {
	Simulation world;
	const ecs::Entity frame = ViewportFrame(world.Store, world.Gui);
	REQUIRE(SetPhysicsEnabled(world.Store, frame, true));
	const ecs::Entity hook = world.Part(world.Workspace, {0, 10, 0}, {1, 1, 1}, false);
	const ecs::Entity crate = world.Part(frame, {0, 8, 0}, {1, 1, 1}, true);
	const ecs::Entity swing = world.Part(frame, {4, 8, 0}, {1, 1, 1}, true);

	const ecs::Entity weld =
		world.Store.CreateInstance(ecs::Classes::Find(core::Name("WeldConstraint")), "CrossWeld");
	REQUIRE(world.Store.SetParent(weld, crate));
	world.Store.Set(weld, scene::WeldConstraint{hook, crate});

	const auto attach = [&](ecs::Entity part) {
		const ecs::Entity attachment = world.Store.CreateInstance(scene::AttachmentClass(), "Attachment");
		REQUIRE(world.Store.SetParent(attachment, part));
		world.Store.Set(attachment, scene::Attachment{core::CFrame(), {}});
		return attachment;
	};
	const ecs::Entity rope =
		world.Store.CreateInstance(ecs::Classes::Find(core::Name("RopeConstraint")), "CrossRope");
	REQUIRE(world.Store.SetParent(rope, swing));
	scene::Constraint joint = *world.Store.Get<scene::Constraint>(rope);
	joint.Attachment0 = attach(hook);
	joint.Attachment1 = attach(swing);
	joint.LinearUpper[0] = 5.0f;
	world.Store.Set(rope, joint);

	// Held, the crate would stay at y = 8 and the rope would stop the swing
	// at y = 7. Refused, both fall freely in their own world.
	world.Run(60);
	CHECK(world.Height(crate) < 5.0f);
	CHECK(world.Height(swing) < 5.0f);
	const physics::PhysicsWorld *own = physics::PhysicsWorldOfRoot(world.Store, frame);
	REQUIRE(own != nullptr);
	CHECK(own->RigidAssemblyRoot(crate) == ecs::NULL_ENTITY);
}

// The markers of every row against its ancestry, after edits of every sort that
// can move them. The sync reads only what was listed, so a listing it missed
// shows up as one row that disagrees.
TEST_CASE("world markers follow random tree edits", "[game][physics-roots]") {
	game::RegisterGameClasses();
	ecs::Store store("roots.random");
	const ecs::Entity workspace = scene::InstallServices(store);
	const ecs::Entity gui = StarterGui(store);
	const ecs::ClassId viewportClass = ecs::Classes::Find(core::Name("ViewportFrame"));
	const ecs::ClassId folderClass = ecs::Classes::Find(core::Name("Folder"));
	const std::array<ecs::ClassId, 3> classes{scene::PartClass(), folderClass, viewportClass};
	const auto enabled = [&](ecs::Entity row) {
		return store.IsA(row, viewportClass) && PhysicsEnabled(store, row);
	};
	std::vector<ecs::Entity> made;
	std::mt19937 random(24);
	const auto below = [&random](size_t end) { return static_cast<size_t>(random() % end); };
	const auto anyone = [&] { return made[below(made.size())]; };
	const auto somewhere = [&] {
		const size_t pick = below(8);
		if (pick == 0) return ecs::NULL_ENTITY;
		if (pick < 3) return workspace;
		return pick < 4 || made.empty() ? gui : anyone();
	};

	for (int round = 0; round < 400; round++) {
		for (size_t edit = below(6) + 1; edit > 0; edit--) {
			const size_t kind = made.size() < 30 ? 0 : below(7);
			if (kind <= 1) {
				const ecs::Entity row = store.CreateInstance(classes[below(classes.size())], "Row");
				(void)store.SetParent(row, somewhere());
				made.push_back(row);
			} else if (kind <= 3) {
				// A row under itself is refused, and then nothing moved.
				(void)store.SetParent(anyone(), somewhere());
			} else if (kind == 4 && below(4) == 0) {
				(void)store.DestroyInstance(anyone());
				std::erase_if(made, [&store](ecs::Entity row) { return !store.Alive(row); });
			} else if (kind == 5) {
				const ecs::Entity row = anyone();
				if (store.IsA(row, viewportClass)) REQUIRE(SetPhysicsEnabled(store, row, below(2) == 0));
			} else if (const ecs::Entity row = anyone(); !store.IsA(row, scene::PartClass())) {
				store.Set(
					row, ecs::InstanceClass{store.IsA(row, viewportClass) ? folderClass : viewportClass}
				);
			}
			// A host may clear between a write and the sync that needs it.
			if (below(3) == 0) store.ClearChanges();
		}
		scene::SyncWorldMembership(store);

		size_t wrong = 0;
		for (const ecs::Entity row : made) {
			bool inside = false;
			bool viewport = store.IsA(row, viewportClass);
			ecs::Entity root = ecs::NULL_ENTITY;
			for (ecs::Entity at = store.ParentOf(row); at != ecs::NULL_ENTITY; at = store.ParentOf(at)) {
				inside = inside || at == workspace;
				viewport = viewport || store.IsA(at, viewportClass);
				if (root == ecs::NULL_ENTITY && enabled(at)) root = at;
			}
			const auto *member = store.Get<scene::PhysicsRootMember>(row);
			const bool right = store.Has<scene::InsideWorld>(row) == inside &&
							   store.Has<scene::OutsideWorld>(row) == !inside &&
							   store.Has<scene::Unpresented>(row) == !(inside || viewport) &&
							   store.Has<scene::PhysicsRoot>(row) == enabled(row) &&
							   (member == nullptr ? ecs::NULL_ENTITY : member->Root) == root;
			wrong += right ? 0 : 1;
		}
		INFO("round " << round);
		REQUIRE(wrong == 0);
	}
}
