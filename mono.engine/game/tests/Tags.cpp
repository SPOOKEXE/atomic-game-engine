// `CollectionService` tags in a game file.
//
// A tag is a bit inside one world and a name everywhere else, so a document
// carries the names and the reader registers them again in the world it
// builds. What fails silently without this is a saved place that reopens with
// every tag gone.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.game.tags")
TEST_DEPENDS("engine.scene.tagging")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;

TEST_CASE("tags travel through a document by name", "[game][tags]") {
	engine::game::RegisterGameClasses();
	Store source("tags source");
	const Entity folder = source.CreateInstance(engine::ecs::Classes::Find(Name("Folder")), "Doors");
	const Entity part = source.CreateInstance(engine::scene::PartClass(), "Gate");
	REQUIRE(source.SetParent(part, folder));

	// Registered in this order so the second world numbers them differently
	// from the first: only the names may cross.
	REQUIRE(engine::scene::AddTag(source, part, Name("zeta")));
	REQUIRE(engine::scene::AddTag(source, part, Name("alpha")));
	REQUIRE(engine::scene::AddTag(source, folder, Name("group")));

	const std::string document = engine::game::WriteInstanceDocument(source, folder);
	REQUIRE_FALSE(document.empty());
	CHECK(document.find("<Tag>alpha</Tag>") < document.find("<Tag>zeta</Tag>"));

	Store target("tags target");
	REQUIRE(
		engine::scene::AddTag(
			target, target.CreateInstance(engine::scene::PartClass(), "Other"), Name("other")
		)
	);
	std::string error;
	const Entity copy = engine::game::ReadInstanceDocument(target, document, NULL_ENTITY, error);
	INFO(error);
	REQUIRE(target.Alive(copy));
	const Entity gate = target.FindFirstChild(copy, "Gate");
	REQUIRE(gate != NULL_ENTITY);

	CHECK(engine::scene::HasTag(target, copy, Name("group")));
	CHECK(engine::scene::HasTag(target, gate, Name("alpha")));
	CHECK(engine::scene::HasTag(target, gate, Name("zeta")));
	CHECK_FALSE(engine::scene::HasTag(target, gate, Name("group")));
	CHECK(engine::scene::TagsOf(target).Find(Name("other")) == 1u);
}
