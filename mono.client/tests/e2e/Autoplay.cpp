// A script that plays a game, from the button it presses to the prize it claims.
//
// The scene is `Autoplay.luau` as it ships. The test stands where the client's frame
// does: automation is fed to the translator, the world reads the translator, a tick
// runs, and the interface is routed. Nothing in the test presses, walks or collects.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/input/Automation.hpp>
#include <engine/input/Translate.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/characters/InputAutomation.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <client/GuiInput.hpp>
#include <client/Scene.hpp>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("client.e2e.autoplay")
TEST_TIER("e2e")
TEST_DEPENDS("engine.input.automation")
TEST_DEPENDS("engine.scripthost.automation")
TEST_DEPENDS("client.scene.tick")

using engine::core::Name;
using engine::ecs::AttributeValue;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::PropertyType;
using engine::ecs::Store;
using engine::scene::AutomationRefusal;

namespace {
	constexpr float STEP = 1.0f / 60.0f;
	constexpr engine::core::Vector2 SCREEN{1280.0f, 720.0f};

	// Points the asset root at the staged examples for its lifetime.
	struct CourseAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();
		CourseAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}
		~CourseAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
		CourseAssets(const CourseAssets &) = delete;
		CourseAssets &operator=(const CourseAssets &) = delete;
	};

	// A client's frame without a window or a device.
	struct Played {
		CourseAssets Assets;
		Store World{"autoplay"};
		engine::ecs::Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Scripts;
		engine::input::Translator Input;
		engine::input::AutomationDriver Automation;
		engine::gui::Router Router;
		engine::gui::Compiled Interface;
		AutomationRefusal Blocked = AutomationRefusal::None;
		size_t Fed = 0;
		int Jumps = 0;
		bool SpaceWasDown = false;

		Played() {
			engine::parallel::Jobs::Start(2);
			REQUIRE(
				client::BuildScriptedWorld(
					World, Systems, engine::examples::ExamplePath("Autoplay.luau"), 512, &Scripts
				)
			);
			REQUIRE(Scripts != nullptr);
			Input.EnablePresentationInput();
		}

		~Played() {
			engine::parallel::Jobs::Stop();
		}

		void Frame() {
			Input.BeginFrame();
			const engine::input::AutomationSurface surface{0, SCREEN};
			Fed += Automation.Drive(
				World,
				surface,
				Input.State().MousePosition,
				Blocked,
				{.Feed = [&](const SDL_Event &event) { (void)Input.HandleSyntheticEvent(event); },
				 .Cancel = [&] { Input.CancelSyntheticInput(); }}
			);

			(void)engine::scene::SetViewportSize(
				World, static_cast<uint32_t>(SCREEN.X), static_cast<uint32_t>(SCREEN.Y)
			);
			auto *state = World.ResourceMutable<engine::scene::InputState>();
			REQUIRE(state != nullptr);
			const auto taps = state->Pressed;
			const auto behaviour = state->Behaviour;
			const auto unread = state->FrameMouseDelta;
			const float sensitivity = state->MouseDeltaSensitivity;
			*state = Input.State();
			state->Pressed = taps;
			state->Behaviour = behaviour;
			state->FrameMouseDelta = unread;
			state->MouseDeltaSensitivity = sensitivity;
			state->LatchPresses();
			const bool space = state->IsKeyDown(engine::scene::KeyCode::Space);
			Jumps += space && !SpaceWasDown ? 1 : 0;
			SpaceWasDown = space;

			Systems.Tick(World, STEP);
			World.FlushSignals();
			Route();
		}

		void Route() {
			engine::gui::CompileRequest request;
			request.Display.Width = SCREEN.X;
			request.Display.Height = SCREEN.Y;
			request.ScreenGuis = engine::gui::ScreenGuiSource::PlayerGui;
			request.Viewer = World.Resource<engine::scene::LocalPlayer>()->Instance;
			request.Hovered = Router.Hovered();
			request.Pressed = Router.Pressed();
			(void)engine::gui::Layout(World, request.Display);
			Interface.Rebuild(World, request);

			const auto &pending = Input.PendingPresentation();
			client::GuiFrameInput frame;
			frame.Pointer.Position = Input.State().MousePosition;
			frame.Pointer.Down = Input.PrimaryDownForPresentation();
			frame.Pointer.Inside = true;
			frame.Pointer.ScreenOnly = true;
			frame.Samples = pending.PrimarySamples;
			frame.KeyPresses = pending.KeyPresses;
			frame.Edits = pending.Edits;
			const client::GuiFrameEvents events =
				client::RouteGuiFrame(World, Interface.Commands(), request.Display, Router, frame);
			Scripts->DeliverGuiEvents(events.Pointer);
			Input.ConsumePresentation();
		}

		AttributeValue Of(std::string_view name) {
			const Entity course = World.FindFirstChild(engine::scene::WorkspaceOf(World), "Course");
			REQUIRE(course != NULL_ENTITY);
			AttributeValue value;
			REQUIRE(engine::ecs::GetAttribute(World, course, Name(name), value));
			return value;
		}

		std::string Stage() {
			return Of("Stage").String;
		}

		// Frames until the course is at a stage, or -1 when it does not get there.
		int Until(std::string_view stage, int limit) {
			for (int frame = 0; frame < limit; frame++) {
				if (Stage() == stage) return frame;
				Frame();
			}
			return Stage() == stage ? limit : -1;
		}
	};
}

TEST_CASE(
	"a script presses Start, walks and jumps to every coin and claims the prize", "[client][automation][e2e]"
) {
	Played game;
	REQUIRE(game.Stage() == "Waiting");

	const int started = game.Until("Running", 300);
	INFO(game.Scripts->LastError());
	REQUIRE(started >= 0);

	// The player takes the input back on the way. Every key goes up and nothing more
	// is fed until they hand it over again.
	for (int frame = 0; frame < 30; frame++)
		game.Frame();
	game.Blocked = AutomationRefusal::StoppedByUser;
	game.Frame();
	const size_t fed = game.Fed;
	for (int frame = 0; frame < 60; frame++) {
		game.Frame();
		CHECK_FALSE(game.Input.State().IsKeyDown(engine::scene::KeyCode::W));
	}
	CHECK(game.Fed == fed);
	CHECK(game.Stage() == "Running");
	game.Blocked = AutomationRefusal::None;

	const int finished = game.Until("Finished", 60 * 60);
	INFO("coins " << game.Of("Coins").Double << ", jumps " << game.Jumps);
	REQUIRE(finished >= 0);
	// Two hurdles and a ledge stand in the way, and each takes a jump.
	CHECK(game.Jumps >= 3);

	REQUIRE(game.Until("Won", 300) >= 0);
	for (int frame = 0; frame < 30; frame++)
		game.Frame();
	const auto &automation = engine::scene::EnsureAutomation(game.World);
	CHECK_FALSE(automation.Active());
	CHECK_FALSE(game.Input.State().Down.Any());
	CHECK(game.Scripts->LastError().empty());
}
