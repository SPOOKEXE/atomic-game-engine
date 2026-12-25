#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("examples.inputactions")
TEST_DEPENDS("engine.scripthost.inputactions")

using namespace engine;
using scene::KeyCode;

namespace {
	struct StagedAssets {
		std::filesystem::path Previous = core::Paths::Assets();

		StagedAssets() {
			core::Paths::SetAssetsOverride(core::Paths::Base().parent_path() / "assets");
		}
		~StagedAssets() {
			core::Paths::SetAssetsOverride(Previous);
		}
	};

	struct Yard {
		StagedAssets Assets;
		ecs::Store World{"examples.inputactions"};
		ecs::Scheduler Systems;
		std::shared_ptr<script::Runtime> Runtime;
		ecs::Entity Panel;

		// @param first Whether the player is there before the scene is built, as on a client
		//              that runs it alone. A player of a game joins after.
		void Load(bool first = true) {
			script::RuntimeLimits limits;
			limits.Role = script::HostRole::OfBoth();
			std::string error;
			World.SetResource(scene::InputState{});
			if (first) {
				scene::RegisterSceneClasses();
				gui::RegisterGuiClasses();
				(void)scene::InstallServices(World);
				(void)gui::InstallGuiServices(World);
				physics::PreparePhysicsWorld(World);
				(void)scene::AddPlayer(World, "Player", true, 1);
			}
			const bool loaded = examples::LoadScene(
				World, Systems, examples::ExamplePath("InputActions.luau"), error, &Runtime, &limits
			);
			INFO(error);
			REQUIRE(loaded);
			REQUIRE(Runtime != nullptr);
			const auto *local = World.Resource<scene::LocalPlayer>();
			REQUIRE(local != nullptr);
			// The copy the client's script writes to, and not the row it was copied from.
			World.EachDescendant(
				World.FindFirstChild(local->Instance, "PlayerGui"), [&](ecs::Entity instance) {
					if (World.InstanceNameOf(instance) == core::Name("Panel") &&
						gui::IsPlayerGuiCopy(World, instance))
						Panel = instance;
				}
			);
			REQUIRE(Panel != ecs::NULL_ENTITY);
			Beat(3);
		}

		void Beat(int ticks = 1) {
			for (int tick = 0; tick < ticks; tick++) {
				Systems.Tick(World, 1.0f / 60.0f);
				const bool beat = Runtime->Heartbeat(1.0f / 60.0f);
				INFO(Runtime->LastError());
				CHECK(beat);
			}
		}
		void Hold(KeyCode key, int ticks) {
			World.ResourceMutable<scene::InputState>()->Down.Set(key, true);
			Beat(ticks);
			World.ResourceMutable<scene::InputState>()->Down.Set(key, false);
			Beat(2);
		}
		std::string Line(std::string_view name) const {
			const auto *label = World.Get<gui::Label>(World.FindFirstChild(Panel, name));
			return label == nullptr ? std::string() : label->Text;
		}
		core::Vector3 Where(std::string_view name) {
			core::Vector3 at;
			const ecs::Entity part = World.FindFirstChild(scene::WorkspaceOf(World), name);
			REQUIRE(World.GetProperty(part, core::Name("Position"), &at, sizeof(at)));
			return at;
		}
	};
}

TEST_CASE("one key walks or swings the crane, by the context that is live", "[examples][inputactions][e2e]") {
	Yard yard;
	yard.Load();
	CHECK(yard.Line("Mode") == "Walking");
	CHECK(yard.Line("Third") == "Use the crane: E");
	// There is somebody to walk, and the panel outlives them.
	const ecs::Entity player = yard.World.Resource<scene::LocalPlayer>()->Instance;
	CHECK(scene::CharacterOf(yard.World, player) != ecs::NULL_ENTITY);
	REQUIRE(scene::LoadCharacter(yard.World, player) != ecs::NULL_ENTITY);
	yard.Beat(2);
	CHECK(yard.Line("Mode") == "Walking");
	Yard joined;
	joined.Load(false);
	CHECK(joined.Line("Third") == "Use the crane: E");

	const core::Vector3 parked = yard.Where("CraneHook");
	yard.Hold(KeyCode::D, 20);
	CHECK(yard.Where("CraneHook") == parked);

	yard.Hold(KeyCode::E, 2);
	CHECK(yard.Line("Mode") == "Driving the crane");
	CHECK(yard.Line("First").find("W") != std::string::npos);
	inputactions::InputActions &actions = *inputactions::ActionsOf(yard.World);
	yard.World.ResourceMutable<scene::InputState>()->Down.Set(KeyCode::D, true);
	yard.Beat(20);
	CHECK(actions.ReadTick(0, core::Name("Swing")).Value.AsVector2() == core::Vector2{1.0f, 0.0f});
	// The crane has the key, so nobody walks.
	CHECK(actions.ReadTick(0, core::Name("Move")).Value.AsVector2() == core::Vector2{});
	yard.World.ResourceMutable<scene::InputState>()->Down.Set(KeyCode::D, false);
	yard.Beat(2);
	CHECK((yard.Where("CraneHook") - parked).Magnitude() > 1.0f);

	// A tap of E is not the hold that leaves.
	yard.Hold(KeyCode::E, 4);
	CHECK(yard.Line("Mode") == "Driving the crane");
	yard.Hold(KeyCode::E, 30);
	CHECK(yard.Line("Mode") == "Walking");

	// The player's own binding reaches the action and the prompt.
	std::string reason;
	REQUIRE(actions.SetBinding(0, {"Use", "Key", {"keyboard/r"}, {}}, reason));
	yard.Beat(2);
	CHECK(yard.Line("Third") == "Use the crane: R");
	yard.Hold(KeyCode::E, 2);
	CHECK(yard.Line("Mode") == "Walking");
	yard.Hold(KeyCode::R, 2);
	CHECK(yard.Line("Mode") == "Driving the crane");
}
