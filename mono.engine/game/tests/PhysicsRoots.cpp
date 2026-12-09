// Workspace and every ViewportFrame whose PhysicsEnabled is true are physics
// roots, each with its own physics world. Here because only `game` links both
// the ViewportFrame class (gui) and the physics pipeline.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/Values.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>

TEST_SUITE_ID("engine.game.physicsroots")

namespace {
	using namespace engine;

	const ecs::PropertyDescriptor *PropertyOf(const ecs::Store &store, ecs::Entity instance, std::string_view name) {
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
	const world::WorldId restored = game::ReadWorldDocument(universe, document, core::Name("Restored"), error);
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
