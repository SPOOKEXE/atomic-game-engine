#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Controls.hpp>

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scene.characterstate")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::scene::CharacterState;
using engine::scene::CharacterStateCursor;

TEST_CASE("a replica reports the character states it adopts", "[scene][characterstate]") {
	// What arrives is the row, never the log the authority's step wrote.
	engine::scene::RegisterSceneClasses();
	Store store("state-replica");
	const Entity mob = store.Create();
	store.Set(mob, engine::scene::Humanoid{});
	store.SetAdoptOnly(true);

	CharacterStateCursor cursor;
	CHECK(engine::scene::TakeCharacterStateEvents(store, cursor).empty());

	store.SetAdoptOnly(false);
	CharacterState dead;
	dead.Name = Name("Dead");
	store.Set(mob, dead);
	store.SetAdoptOnly(true);

	const auto events = engine::scene::TakeCharacterStateEvents(store, cursor);
	REQUIRE(events.size() == 1);
	CHECK(events[0].Humanoid == mob);
	CHECK(events[0].From == Name("Idle"));
	CHECK(events[0].To == Name("Dead"));
	CHECK(engine::scene::TakeCharacterStateEvents(store, cursor).empty());

	// A late joiner is not told of a death it never saw.
	CharacterStateCursor late;
	CHECK(engine::scene::TakeCharacterStateEvents(store, late).empty());
}
