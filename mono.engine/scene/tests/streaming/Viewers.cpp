// Who a world is made around: the camera and the players' characters in it.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/Viewers.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <vector>

TEST_SUITE_ID("engine.scene.viewers")

using engine::core::CFrame;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using namespace engine::scene;

TEST_CASE("viewers are the camera, then every player's character in the world", "[scene][streaming]") {
	RegisterSceneComponents();
	Store store("viewers");
	CHECK(ViewerPositions(store).empty());

	const auto at = [&](const Vector3 &position) {
		const Entity entity = store.Create();
		store.Set(entity, Transform{CFrame(position)});
		return entity;
	};
	const auto character = [&](const Vector3 &position) {
		const Entity model = store.Create();
		store.Set(model, Character{.Root = at(position), .Humanoid = {}});
		return model;
	};
	const Entity player = character({1.0f, 2.0f, 3.0f});
	store.Set(player, RosterMember{});
	// Nobody looks out of a townsman, nor out of a character put away.
	character({4.0f, 0.0f, 0.0f});
	const Entity stored = character({5.0f, 0.0f, 0.0f});
	store.Set(stored, RosterMember{});
	store.Set(stored, OutsideWorld{});
	CHECK(ViewerPositions(store) == std::vector{Vector3{1.0f, 2.0f, 3.0f}});

	const Entity eye = at({0.0f, 9.0f, 0.0f});
	store.SetResource(ActiveCamera{eye});
	CHECK(ViewerPositions(store) == std::vector{Vector3{0.0f, 9.0f, 0.0f}, Vector3{1.0f, 2.0f, 3.0f}});
	store.Destroy(eye);
	CHECK(ViewerPositions(store).size() == 1);
}

TEST_CASE("a replica is made round its camera and its own player's character", "[scene][streaming]") {
	RegisterSceneComponents();
	RegisterSceneClasses();
	Store store("viewers.replica");
	InstallServices(store);
	std::vector<Entity> bodies;
	std::vector<Entity> players;
	for (const float along : {10.0f, 20.0f}) {
		players.push_back(AddPlayer(store, along < 15.0f ? "Ada" : "Bo", false, uint64_t(along)));
		REQUIRE(LoadCharacter(store, players.back()) != engine::ecs::NULL_ENTITY);
		const Entity model = CharacterOf(store, players.back());
		// Which players a character belongs to is the authority's roster to say.
		store.Remove<RosterMember>(model);
		bodies.push_back(store.Get<Character>(model)->Root);
		store.Set(bodies.back(), Transform{CFrame(Vector3{along, 0.0f, 0.0f})});
	}
	const Entity eye = store.Create();
	store.Set(eye, Transform{CFrame(Vector3{0.0f, 9.0f, 0.0f})});
	store.SetResource(ActiveCamera{eye});
	store.SetResource(LocalPlayer{players[1]});
	store.SetAdoptOnly(true);
	CHECK(ViewerPositions(store) == std::vector{Vector3{0.0f, 9.0f, 0.0f}, Vector3{20.0f, 0.0f, 0.0f}});
}
