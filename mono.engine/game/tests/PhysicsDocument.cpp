// A world's contact policy in its document: groups, pairs, surfaces and rules.

#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/content/SurfaceTable.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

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
