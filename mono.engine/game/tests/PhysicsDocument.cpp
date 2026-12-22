// A world's contact policy in its document: groups, pairs, surfaces and rules.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/scene/BreakGroup.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/materials/SurfaceTable.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.game.physicsdocument")

using namespace engine::scene;
using engine::core::Name;
using engine::ecs::Store;
using engine::world::Universe;
using engine::world::WorldId;

namespace {
	std::string TextOf(const std::filesystem::path &path) {
		std::ifstream file(path, std::ios::binary);
		return {std::istreambuf_iterator<char>(file), {}};
	}

	// Loads `path` and calls `body` with the world named `Start`.
	template <class Body> void WithLoaded(const std::filesystem::path &path, Body &&body) {
		Universe loaded;
		engine::game::GameInfo info;
		std::string error;
		REQUIRE(engine::game::LoadGame(loaded, path, info, error));
		const WorldId world = loaded.Find(Name("Start"));
		REQUIRE(world.IsValid());
		loaded.Enter(world, body);
	}
}

TEST_CASE("contact policy is saved by name and loads without the rows it cannot read", "[game][physics]") {
	engine::game::RegisterGameClasses();
	const auto path = std::filesystem::temp_directory_path() / "engine-game-physicsdocument.agame";
	std::string error;

	Universe source;
	engine::world::WorldSettings settings;
	settings.Name = Name("Start");
	const WorldId start = source.Create(settings);
	REQUIRE(engine::game::SaveGame(source, Name("Plain"), path, error));
	CHECK(TextOf(path).find("<Physics>") == std::string::npos);

	SurfaceTable surfaces;
	source.Enter(start, [&](Store &store) {
		// `Removed` shifts the indexes, so a file that carried them would put the
		// part in the wrong group.
		RegisterCollisionGroup(store, "Removed");
		RegisterCollisionGroup(store, "Players");
		RegisterCollisionGroup(store, "Projectiles");
		RemoveCollisionGroup(store, "Removed");
		SetCollisionGroupsCollidable(store, "Players", "Projectiles", false);
		const auto part = store.CreateInstance(PartClass(), "Arrow");
		const Name group("Projectiles");
		REQUIRE(store.SetProperty(part, Name("CollisionGroup"), &group, sizeof(group)));
		// A character's limbs stand in no group at all.
		Collider *limb = store.GetMutable<Collider>(store.CreateInstance(PartClass(), "Limb"));
		REQUIRE(limb != nullptr);
		limb->Layer = engine::spatial::LayerMask::None();
		limb->Mask = engine::spatial::LayerMask::None();

		SurfaceProperties belt{.Friction = 0.7f, .Restitution = 0.125f, .StaticFriction = 0.9f};
		belt.RollingResistance = 0.01f;
		belt.FrictionCombine = {CombineMode::Multiply, 3};
		belt.SurfaceVelocity = {0.0f, 0.0f, -2.5f};
		REQUIRE(surfaces.Set(Name("Belt"), belt));
		REQUIRE(surfaces.SetRule({.Second = Name("Belt"), .OneWay = true}));
		REQUIRE(surfaces.SetRule(
			{.Match = ContactMatch::Group, .First = Name("Players"), .Second = group, .Enabled = false}
		));
		store.SetResource(surfaces);
	});
	REQUIRE(engine::game::SaveGame(source, Name("Policy"), path, error));

	const auto check = [&](Store &store) {
		const auto &groups = CollisionGroupsOf(store);
		CHECK(groups.Names() == std::vector<Name>{Name("Default"), Name("Players"), Name("Projectiles")});
		CHECK_FALSE(groups.Collidable(Name("Players"), Name("Projectiles")));
		const Collider *arrow = store.Get<Collider>(store.FindFirstRoot("Arrow"));
		REQUIRE(arrow != nullptr);
		CHECK(CollisionGroupOf(store, *arrow) == Name("Projectiles"));
		CHECK(arrow->Mask == groups.MaskFor(groups.IndexOf(Name("Projectiles"))));
		const Collider *limb = store.Get<Collider>(store.FindFirstRoot("Limb"));
		REQUIRE(limb != nullptr);
		CHECK(limb->Layer == engine::spatial::LayerMask::None());
		CHECK(limb->Mask == engine::spatial::LayerMask::None());
		REQUIRE(store.Resource<SurfaceTable>() != nullptr);
		CHECK(*store.Resource<SurfaceTable>() == surfaces);
	};
	WithLoaded(path, check);

	// A row from another build, or one edited out of range, costs that row only.
	std::string text = TextOf(path);
	const size_t block = text.find("<Physics>") + std::string("<Physics>").size();
	REQUIRE(block != std::string::npos);
	text.insert(
		block,
		"<Surface Name=\"Broken\" Friction=\"nan\"/><Surface Name=\"Wild\" Restitution=\"9\"/>"
		"<ContactRule Match=\"Colour\" Second=\"Belt\"/><CollisionGroup Name=\"\"/><Unknown/>"
	);
	std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
	WithLoaded(path, check);
	std::filesystem::remove(path);
}

TEST_CASE("a half broken wall is saved as it stands and breaks no further when it loads", "[game][physics]") {
	engine::game::RegisterGameClasses();
	const auto path = std::filesystem::temp_directory_path() / "engine-game-brokenwall.agame";
	std::string error;
	Universe source;
	engine::world::WorldSettings settings;
	settings.Name = Name("Start");
	const WorldId start = source.Create(settings);

	const auto count = [](Store &store, engine::ecs::Entity group) {
		std::array<size_t, 4> counts{};
		store.EachDescendant(group, [&](engine::ecs::Entity instance) {
			if (const auto *weld = store.Get<WeldConstraint>(instance))
				counts[weld->Enabled ? 2 : 3]++;
			else if (store.Has<Collider>(instance))
				counts[store.Has<Simulated>(instance) ? 1 : 0]++;
		});
		return counts;
	};

	std::array<size_t, 4> saved{};
	source.Enter(start, [&](Store &store) {
		InstallServices(store);
		const auto workspace = WorkspaceOf(store);
		const auto box = [&](engine::core::Vector3 at, engine::core::Vector3 size) {
			const auto part =
				MakePart(store, {.Frame = engine::core::CFrame{at}, .Size = size, .Simulated = false});
			REQUIRE(store.SetParent(part, workspace));
			return part;
		};
		const auto floor = box({0, -0.5f, 0}, {40, 1, 40});
		const auto whole = box({0, 2, 0}, {4, 4, 0.5f});
		store.Set(whole, BreakLimits{.Impulse = 12.0f, .Stress = 300.0f, .StressSeconds = 0.5f});
		const auto group = store.CreateInstance(engine::ecs::Classes::Find(Name("BreakGroup")), "Wall");
		REQUIRE(store.SetParent(group, workspace));
		store.Set(group, BreakGroup{.DebrisLifetime = 4.0f, .MaximumDebris = 5, .Automatic = false});
		REQUIRE(BakePieces(store, group, whole, {4, 4, 1}, floor) == 16);
		std::vector<engine::ecs::Entity> pieces;
		store.EachDescendant(group, [&](engine::ecs::Entity instance) {
			if (store.Has<Collider>(instance)) pieces.push_back(instance);
		});
		REQUIRE(BreakPieces(store, group, std::span(pieces).first(3)).Released == 3);
		saved = count(store, group);
		CHECK(saved[0] == 13);
	});
	REQUIRE(engine::game::SaveGame(source, Name("Wall"), path, error));

	WithLoaded(path, [&](Store &store) {
		const auto group = store.FindFirstChild(WorkspaceOf(store), "Wall");
		REQUIRE(store.Alive(group));
		const BreakGroup *policy = store.Get<BreakGroup>(group);
		REQUIRE(policy != nullptr);
		CHECK(policy->DebrisLifetime == 4.0f);
		CHECK(policy->MaximumDebris == 5);
		CHECK_FALSE(policy->Automatic);
		CHECK(count(store, group) == saved);
		size_t limited = 0;
		store.EachDescendant(group, [&](engine::ecs::Entity instance) {
			const BreakLimits *limits = store.Get<BreakLimits>(instance);
			limited += limits != nullptr && *limits == BreakLimits{12.0f, 300.0f, 0.5f} ? 1 : 0;
		});
		CHECK(limited == 16);
		// Looking again for what nothing holds up finds nothing new.
		CHECK(BreakPieces(store, group, {}).Released == 0);
		CHECK(count(store, group) == saved);
	});
	std::filesystem::remove(path);
}
