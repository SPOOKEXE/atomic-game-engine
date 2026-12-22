// Using a held tool: who may, when it is heard, and what the authority refuses.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/ToolActivation.hpp>
#include <engine/scene/characters/Tools.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.scene.tool_activation")
TEST_DEPENDS("engine.scene.tools")

using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using namespace engine::scene;

namespace {
	// One player holding one tool. `Local` makes that player this machine's.
	struct World {
		Store Store_{"tool-activation-test"};
		Entity Player;
		Entity Body;
		Entity Sword;
		uint64_t Cursor = 1;

		World() {
			RegisterSceneClasses();
			InstallServices(Store_);
			Player = Join("Tester");
			Body = CharacterOf(Store_, Player);
			Sword = Hold(Body, "Sword");
		}

		Entity Join(std::string_view name) {
			const Entity player = AddPlayer(Store_, name);
			REQUIRE(LoadCharacter(Store_, player) != NULL_ENTITY);
			return player;
		}

		Entity Hold(Entity character, std::string_view name) {
			const Entity tool = Store_.CreateInstance(ToolClass(), name);
			REQUIRE(EquipTool(Store_, character, tool));
			return tool;
		}

		void Local() {
			Store_.SetResource(LocalPlayer{Player});
		}

		// What the runtimes would hear since the last call: true is `Activated`.
		std::vector<bool> Heard() {
			std::vector<bool> out;
			for (const ToolActivation &use : TakeToolActivations(Store_, Cursor)) {
				CHECK(use.Tool == Sword);
				out.push_back(use.Active);
			}
			return out;
		}

		Tool &Switches() {
			return *Store_.GetMutable<Tool>(Sword);
		}
	};
}

TEST_CASE("a click uses the local player's held tool and its release ends that use", "[scene][tools]") {
	World world;
	// Nobody is local here, so a click belongs to no tool.
	PressTool(world.Store_);
	CHECK(world.Heard().empty());

	world.Local();
	REQUIRE(ClickedTool(world.Store_) == world.Sword);
	PressTool(world.Store_);
	ReleaseTool(world.Store_);
	CHECK(world.Heard() == std::vector<bool>{true, false});

	// A second release has nothing to end, and the authority's own world queues
	// nothing to send.
	ReleaseTool(world.Store_);
	CHECK(world.Heard().empty());
	CHECK(TakeToolActivationOutbox(world.Store_).empty());

	// A press that lost its release ends the first use before it starts another.
	PressTool(world.Store_);
	PressTool(world.Store_);
	CHECK(world.Heard() == std::vector<bool>{true, false, true});
}

TEST_CASE("Enabled stops every use and ManualActivationOnly stops only the click", "[scene][tools]") {
	World world;
	world.Local();

	world.Switches().Enabled = false;
	CHECK(ClickedTool(world.Store_) == world.Sword);
	PressTool(world.Store_);
	ReleaseTool(world.Store_);
	CHECK_FALSE(ActivateTool(world.Store_, world.Sword));
	CHECK_FALSE(DeactivateTool(world.Store_, world.Sword));
	CHECK(world.Heard().empty());

	world.Switches().Enabled = true;
	world.Switches().ManualActivationOnly = true;
	CHECK(ClickedTool(world.Store_) == NULL_ENTITY);
	PressTool(world.Store_);
	ReleaseTool(world.Store_);
	CHECK(world.Heard().empty());
	CHECK(ActivateTool(world.Store_, world.Sword));
	CHECK(world.Heard() == std::vector<bool>{true});

	// A tool put away has no hand to be used by.
	REQUIRE(UnequipTool(world.Store_, world.Sword));
	CHECK_FALSE(ActivateTool(world.Store_, world.Sword));
}

TEST_CASE("a replica hears its own use at once and queues it for the authority", "[scene][tools]") {
	World world;
	world.Local();
	const Entity other = world.Join("Other");
	const Entity theirs = world.Hold(CharacterOf(world.Store_, other), "Axe");
	world.Store_.SetAdoptOnly(true);

	// Somebody else's tool is not this machine's to use.
	CHECK_FALSE(ActivateTool(world.Store_, theirs));

	PressTool(world.Store_);
	CHECK(world.Heard() == std::vector<bool>{true});

	// Disabled between the press and the release: silent here, and the
	// authority still hears the button come up.
	world.Switches().Enabled = false;
	ReleaseTool(world.Store_);
	CHECK(world.Heard().empty());

	const std::vector<ToolActivationRequest> sent = TakeToolActivationOutbox(world.Store_);
	REQUIRE(sent.size() == 2);
	CHECK(sent[0].Tool == world.Sword);
	CHECK(sent[0].Active);
	CHECK_FALSE(sent[1].Active);
	CHECK(TakeToolActivationOutbox(world.Store_).empty());
}

TEST_CASE("the authority accepts only a tool its sender holds", "[scene][tools]") {
	World world;
	const Entity thief = world.Join("Thief");

	// Another player's tool, a tool in the bag, a thing that is not a tool, and
	// a sender that is not a player.
	CHECK_FALSE(AcceptToolActivation(world.Store_, thief, {world.Sword, true}));
	CHECK_FALSE(AcceptToolActivation(world.Store_, world.Player, {world.Body, true}));
	CHECK_FALSE(AcceptToolActivation(world.Store_, world.Player, {NULL_ENTITY, true}));
	CHECK_FALSE(AcceptToolActivation(world.Store_, world.Body, {world.Sword, true}));
	REQUIRE(UnequipTool(world.Store_, world.Sword));
	CHECK_FALSE(AcceptToolActivation(world.Store_, world.Player, {world.Sword, true}));
	REQUIRE(EquipTool(world.Store_, world.Body, world.Sword));

	world.Switches().Enabled = false;
	CHECK_FALSE(AcceptToolActivation(world.Store_, world.Player, {world.Sword, true}));
	world.Switches().Enabled = true;

	// A release before any press is a forged one.
	CHECK_FALSE(AcceptToolActivation(world.Store_, world.Player, {world.Sword, false}));
	CHECK(world.Heard().empty());

	CHECK(AcceptToolActivation(world.Store_, world.Player, {world.Sword, true}));
	CHECK(AcceptToolActivation(world.Store_, world.Player, {world.Sword, false}));
	CHECK_FALSE(AcceptToolActivation(world.Store_, world.Player, {world.Sword, false}));
	CHECK(world.Heard() == std::vector<bool>{true, false});

	REQUIRE(TakeDamage(world.Store_, world.Store_.Get<Character>(world.Body)->Humanoid, 1.0e6f));
	CHECK_FALSE(AcceptToolActivation(world.Store_, world.Player, {world.Sword, true}));
}

TEST_CASE("the authority bounds how fast one client uses a tool", "[scene][tools]") {
	World world;
	const auto flood = [&](int presses) {
		int accepted = 0;
		for (int press = 0; press < presses; ++press)
			accepted += AcceptToolActivation(world.Store_, world.Player, {world.Sword, true}) ? 1 : 0;
		return accepted;
	};
	CHECK(flood(500) == static_cast<int>(TOOL_ACTIVATION_BURST));

	// Half a second of world time earns half a second of presses, and no
	// amount of waiting earns more than the burst.
	world.Store_.AdvanceTick(0.5f);
	CHECK(flood(500) == static_cast<int>(TOOL_ACTIVATIONS_PER_SECOND / 2.0));
	world.Store_.AdvanceTick(3600.0f);
	CHECK(flood(500) == static_cast<int>(TOOL_ACTIVATION_BURST));
}
