// Who a world is made around: the camera and the players' characters in it.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/portals/Wormhole.hpp>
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

TEST_CASE("an eye sees out of mouths as far as the way through them goes", "[scene][streaming][wormhole]") {
	RegisterSceneComponents();
	RegisterWormholeComponents();
	Store store("viewers.mouths");
	const auto mouth = [&](const Vector3 &position) {
		const Entity entity = store.Create();
		store.Set(entity, Transform{CFrame(position)});
		store.Set(entity, Wormhole{.Destination = {}, .Size = {2.0f, 2.0f, 2.0f}});
		return entity;
	};
	const auto join = [&](Entity from, Entity to) {
		Wormhole joined = *store.Get<Wormhole>(from);
		joined.Destination = to;
		store.Set(from, joined);
	};
	const Vector3 eye{0.0f, 0.0f, 0.0f};
	CHECK(ViewsThroughMouths(store, eye, 1000.0f).empty());
	// Thirty metres off, and out of it a kilometre away. There the next one is twenty metres on.
	const Entity nearby = mouth({30.0f, 0.0f, 0.0f}), far = mouth({1000.0f, 0.0f, 0.0f});
	const Entity next = mouth({1000.0f, 0.0f, 20.0f}), last = mouth({0.0f, 0.0f, -5000.0f});
	join(nearby, far);
	join(next, last);

	const auto views = ViewsThroughMouths(store, eye, 500.0f);
	REQUIRE(views.size() == 2);
	CHECK(views[0].Place == Vector3{1000.0f, 0.0f, 0.0f});
	CHECK(views[1].Place == Vector3{0.0f, 0.0f, -5000.0f});
	// What the way is short of by going through the rims and not the middles.
	const float wide = 30.0f - views[0].Gone;
	CHECK(wide >= 4.0f);
	CHECK(wide < 6.0f);
	CHECK(views[1].Gone == views[0].Gone + 20.0f - wide);

	// Nothing is past where a range ends, nor behind a mouth that is shut or leads to another world.
	CHECK(ViewsThroughMouths(store, eye, views[1].Gone).size() == 1);
	CHECK(ViewsThroughMouths(store, eye, views[0].Gone).empty());
	Wormhole changed = *store.Get<Wormhole>(next);
	changed.DestinationWorld = engine::core::Name("viewers.elsewhere");
	store.Set(next, changed);
	CHECK(ViewsThroughMouths(store, eye, 500.0f).size() == 1);
	// In the mouth there is no way left, and from the other side it leads back.
	const auto inside = ViewsThroughMouths(store, {30.0f, 0.0f, 1.0f}, 500.0f);
	REQUIRE(inside.size() == 1);
	CHECK(inside[0].Gone == 0.0f);
	const auto back = ViewsThroughMouths(store, {1000.0f, 0.0f, -10.0f}, 500.0f);
	REQUIRE(back.size() == 1);
	CHECK(back[0].Place == Vector3{30.0f, 0.0f, 0.0f});
}
