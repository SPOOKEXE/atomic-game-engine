// Who a world is made around: the camera and the players' characters in it.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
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
