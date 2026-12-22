// What a client that only looks in is sent of a world that does not stream.

#include "../src/ViewerRegion.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>

TEST_SUITE_ID("server.viewerregion")
TEST_DEPENDS("engine.scene.portalinterest")

namespace {
	using namespace engine::scene;
	using engine::core::CFrame;
	using engine::core::Name;
	using engine::core::Vector3;
	using engine::ecs::Classes;
	using engine::ecs::Entity;
	using engine::ecs::Store;

	struct Yard {
		Store World{"Yard"};
		Entity Workspace;
		std::vector<Entity> Made;

		Yard() {
			RegisterSceneClasses();
			Workspace = InstallServices(World);
		}
		Entity Make(const char *klass, const std::string &name, Entity parent) {
			const Entity made = World.CreateInstance(Classes::Find(Name(klass)), name);
			REQUIRE(World.SetParent(made, parent));
			Made.push_back(made);
			return made;
		}
		Entity Part(const std::string &name, Vector3 at, Entity parent, Vector3 half = {1, 1, 1}) {
			const Entity made = Make("Part", name, parent);
			World.Set(made, Transform{CFrame{at}});
			World.Set(made, Bounds{half});
			return made;
		}
		void Door(Vector3 at) {
			const Entity mouth = Make("Wormhole", "Door", Workspace);
			const Entity standIn = Make("Wormhole", "Beyond", Workspace);
			World.Set(mouth, Transform{CFrame{at}});
			World.Set(standIn, Transform{CFrame{at + Vector3{900, 0, 0}}});
			World.GetMutable<Wormhole>(mouth)->Destination = standIn;
			World.GetMutable<Wormhole>(mouth)->DestinationWorld = Name("Elsewhere");
		}
		std::vector<std::string> SentTo(const server::ViewerRegion &region) {
			std::vector<Entity> sorted = Made;
			std::ranges::sort(sorted, {}, &Entity::Id);
			std::vector<uint8_t> accepted(sorted.size(), 1);
			region.Narrow(sorted, accepted);
			std::vector<std::string> names;
			for (size_t index = 0; index < sorted.size(); index++)
				if (accepted[index] != 0) names.emplace_back(World.InstanceNameOf(sorted[index]).Text());
			std::ranges::sort(names);
			return names;
		}
	};
	using Names = std::vector<std::string>;
}

TEST_CASE("a viewer is sent what stands around the door and nothing past it", "[server][wormhole][viewers]") {
	Yard yard;
	const Entity houses = yard.Make("Folder", "Houses", yard.Workspace);
	const Entity town = yard.Make("Folder", "Town", yard.Workspace);
	yard.Make("Folder", "Empty", yard.Workspace);
	const Entity close = yard.Part("Close", {100, 0, 0}, houses);
	const Entity away = yard.Part("Away", {300, 0, 0}, houses);
	yard.Make("Folder", "InClose", close);
	yard.Make("Folder", "InAway", yard.Make("Folder", "OnAway", away));
	yard.Part("Hall", {400, 0, 0}, town);
	// Its middle is far, its edge is under the door.
	yard.Part("Floor", {500, -2, 0}, yard.Workspace, {600, 1, 600});

	server::ViewerRegion region;
	region.Survey(yard.World);
	CHECK_FALSE(region.Cut());
	CHECK(yard.SentTo(region).size() == yard.Made.size());

	yard.Door({0, 0, 0});
	region = {};
	region.Survey(yard.World);
	CHECK(region.Cut());
	const Names near{"Beyond", "Close", "Door", "Empty", "Floor", "Houses", "InClose"};
	CHECK(yard.SentTo(region) == near);

	// What was sent is kept a little further out, what was not has to come in.
	const auto move = [&](Entity part, float x) {
		yard.World.GetMutable<Transform>(part)->Frame.Position.X = x;
	};
	move(close, 150);
	move(away, 150);
	region.Survey(yard.World);
	CHECK(yard.SentTo(region) == near);
	move(close, 170);
	move(away, 120);
	region.Survey(yard.World);
	CHECK(
		yard.SentTo(region) == Names{"Away", "Beyond", "Door", "Empty", "Floor", "Houses", "InAway", "OnAway"}
	);
}

TEST_CASE("a character at the edge is sent whole", "[server][wormhole][viewers]") {
	Yard yard;
	yard.Door({0, 0, 0});
	const Entity player = AddPlayer(yard.World, "Player1");
	const Entity body = LoadCharacter(yard.World, player, CFrame{Vector3{0, 4, 0}});
	REQUIRE(body != engine::ecs::NULL_ENTITY);
	std::vector<Entity> limbs;
	yard.World.EachDescendant(body, [&](Entity part) {
		yard.Made.push_back(part);
		if (yard.World.Has<Bounds>(part)) limbs.push_back(part);
	});
	REQUIRE(limbs.size() > 1);
	for (const Entity limb : limbs)
		yard.World.GetMutable<Transform>(limb)->Frame.Position = {400, 0, 0};

	server::ViewerRegion region;
	region.Survey(yard.World);
	CHECK(yard.SentTo(region) == Names{"Beyond", "Door"});
	yard.World.GetMutable<Transform>(limbs.front())->Frame.Position = {120, 0, 0};
	region.Survey(yard.World);
	CHECK(yard.SentTo(region).size() == yard.Made.size());
}
