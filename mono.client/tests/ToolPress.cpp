// Who a left press belongs to: a `SurfaceGui` in the world, or the tool the
// player holds. Every case goes through `client::RouteGuiPointerFrame`, the one
// call the client and each Studio viewport make.

#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/ToolActivation.hpp>
#include <engine/scene/characters/Tools.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <client/GuiInput.hpp>
#include <string>

TEST_SUITE_ID("client.tool_press")
TEST_DEPENDS("client.gui_pointer")
TEST_DEPENDS("engine.scene.tool_activation")

namespace {
	using engine::core::CFrame;
	using engine::core::Vector2;
	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::ecs::Store;
	using namespace engine;

	// The eye is at the origin looking down -Z, and the middle of the screen is
	// on a 4 by 2 canvas ten studs away. The character's root is set by each case.
	struct World {
		Store Data{"client.tool-press"};
		gui::Router Router;
		gui::Screen Display{.Width = 1600.0f, .Height = 900.0f};
		gui::DrawList List;
		Entity Player;
		Entity Body;
		Entity Sword;
		Entity Surface;
		Entity Button;
		uint64_t Cursor = 1;

		World() {
			scene::RegisterSceneClasses();
			gui::RegisterGuiClasses();
			scene::InstallServices(Data);
			physics::PreparePhysicsWorld(Data);

			const Entity camera = Data.CreateInstance(scene::CameraClass(), "Eye");
			Data.Set(camera, scene::Transform{});
			Data.Set(camera, scene::Camera{});
			Data.SetResource(scene::ActiveCamera{camera});

			Player = scene::AddPlayer(Data, "Tester", true);
			Body = scene::LoadCharacter(Data, Player);
			REQUIRE(Body != ecs::NULL_ENTITY);
			Data.SetResource(scene::LocalPlayer{Player});
			Sword = Data.CreateInstance(scene::ToolClass(), "Sword");
			REQUIRE(scene::EquipTool(Data, Body, Sword));
			Stand({0.0f, 0.0f, 0.0f});

			Surface = Data.CreateInstance(gui::GuiClass("SurfaceGui"), "Panel");
			gui::SpatialCanvas canvas;
			canvas.Origin = {-2.0f, 1.0f, -10.0f};
			canvas.AxisX = {4.0f, 0.0f, 0.0f};
			canvas.AxisY = {0.0f, -2.0f, 0.0f};
			canvas.Normal = {0.0f, 0.0f, 1.0f};
			canvas.Size = {400.0f, 200.0f};
			canvas.Interactive = true;
			Data.Set(Surface, canvas);
			Button = Data.CreateInstance(gui::GuiClass("TextButton"), "Button");
			Data.SetParent(Button, Surface);

			gui::DrawCommand command;
			command.Source = Button;
			command.Collector = Surface;
			command.Spatial = true;
			command.Bounds = core::Rect{0.0f, 0.0f, 400.0f, 200.0f};
			command.Clip = command.Bounds;
			List.Commands.push_back(command);
		}

		void Stand(const Vector3 &position) {
			Data.Set(Data.Get<scene::Character>(Body)->Root, scene::Transform{CFrame(position)});
		}

		void Reach(float distance) {
			Data.GetMutable<gui::Surface>(Surface)->ToolPunchThroughDistance = distance;
		}

		// An opaque part across the line of sight, with its collider indexed.
		Entity Wall(const Vector3 &position) {
			scene::PartDesc desc;
			desc.Frame = CFrame(position);
			desc.Size = {2.0f, 2.0f, 0.5f};
			desc.Simulated = false;
			const Entity wall = scene::MakePart(Data, desc);
			Index();
			return wall;
		}

		void Index() {
			physics::SyncBroadphase(Data);
			physics::BroadPhase(Data);
		}

		// One frame of pointer level, and what it did: `b` and `e` for the
		// button's press beginning and ending, `c` for its click, `+` and `-`
		// for the tool's use starting and ending.
		std::string Point(bool down, const Vector2 &at = {800.0f, 450.0f}) {
			client::GuiFrameInput input;
			input.Pointer.Position = at;
			input.Pointer.Down = down;
			input.Pointer.Inside = true;
			input.Pointer.ScreenOnly = true;
			client::GuiFrameEvents out;
			client::RouteGuiPointerFrame(Data, List, Display, Router, input, out);
			std::string heard;
			for (const gui::GuiEvent &event : out.Pointer) {
				if (event.Instance != Button) continue;
				if (event.Kind == gui::EventKind::InputBegan) heard += 'b';
				if (event.Kind == gui::EventKind::InputEnded) heard += 'e';
				if (event.Kind == gui::EventKind::Activated) heard += 'c';
			}
			for (const scene::ToolActivation &use : scene::TakeToolActivations(Data, Cursor)) {
				CHECK(use.Tool == Sword);
				heard += use.Active ? '+' : '-';
			}
			return heard;
		}
	};
}

TEST_CASE("a held tool takes a far click and a SurfaceGui a near one", "[client][gui][tools]") {
	World world;
	// Zero, the default: the tool takes the click from anywhere.
	world.Stand({0.0f, 0.0f, -9.5f});
	CHECK(world.Point(true) == "+");
	CHECK(world.Point(false) == "-");

	// Half a stud from the canvas, with a reach of one.
	world.Reach(1.0f);
	CHECK(world.Point(true) == "b");
	CHECK(world.Point(false) == "ec");

	// Measured to the closest point of the canvas, not to where the click lands:
	// level with its right edge, two studs from the middle.
	world.Stand({2.5f, 0.0f, -10.0f});
	CHECK(world.Point(true) == "b");
	CHECK(world.Point(false) == "ec");

	world.Stand({4.0f, 0.0f, -10.0f});
	CHECK(world.Point(true) == "+");
	CHECK(world.Point(false) == "-");
}

TEST_CASE("the side that took the press keeps it until the release", "[client][gui][tools]") {
	World world;
	world.Reach(1.0f);

	// The tool's press, and then the character walks into reach.
	CHECK(world.Point(true) == "+");
	world.Stand({0.0f, 0.0f, -9.5f});
	CHECK(world.Point(true).empty());
	CHECK(world.Point(false) == "-");

	// The button's press, and then the character walks away.
	CHECK(world.Point(true) == "b");
	world.Stand({0.0f, 0.0f, 50.0f});
	CHECK(world.Point(true).empty());
	CHECK(world.Point(false) == "ec");

	// Dragged off the tool's press and released over nothing.
	CHECK(world.Point(true) == "+");
	CHECK(world.Point(false, {10.0f, 10.0f}) == "-");
}

TEST_CASE("a SurfaceGui takes every click no tool contends for", "[client][gui][tools]") {
	World world;
	SECTION("no tool in hand") {
		REQUIRE(scene::UnequipTool(world.Data, world.Sword));
	}
	SECTION("the tool is used by script only") {
		world.Data.GetMutable<scene::Tool>(world.Sword)->ManualActivationOnly = true;
	}
	SECTION("no local player") {
		world.Data.SetResource(scene::LocalPlayer{});
	}
	CHECK(world.Point(true) == "b");
	CHECK(world.Point(false) == "ec");
}

TEST_CASE("a disabled tool wastes a far click and an idle world uses the tool", "[client][gui][tools]") {
	World world;
	world.Data.GetMutable<scene::Tool>(world.Sword)->Enabled = false;
	CHECK(world.Point(true).empty());
	CHECK(world.Point(false).empty());

	// Over nothing at all, which is the ordinary swing.
	world.Data.GetMutable<scene::Tool>(world.Sword)->Enabled = true;
	CHECK(world.Point(true, {10.0f, 10.0f}) == "+");
	CHECK(world.Point(false, {10.0f, 10.0f}) == "-");
}

TEST_CASE("a click reaches a SurfaceGui only where it is seen", "[client][gui][tools]") {
	World world;
	world.Reach(100.0f);
	const Entity wall = world.Wall({0.0f, 0.0f, -5.0f});

	// Behind a wall, so the press belongs to nothing on the canvas and the tool
	// is used.
	CHECK(world.Point(true) == "+");
	CHECK(world.Point(false) == "-");

	SECTION("a transparent wall covers nothing") {
		world.Data.GetMutable<scene::Visual>(wall)->Transparency = 0.5f;
		CHECK(world.Point(true) == "b");
	}
	SECTION("AlwaysOnTop is drawn over the wall") {
		world.Data.GetMutable<gui::SpatialCanvas>(world.Surface)->AlwaysOnTop = true;
		CHECK(world.Point(true) == "b");
	}
	SECTION("the part it is on does not cover it") {
		world.Data.GetMutable<gui::Surface>(world.Surface)->Adornee = wall;
		CHECK(world.Point(true) == "b");
	}
	SECTION("a wall that arrives mid-press does not take it") {
		world.Data.Set(wall, scene::Transform{CFrame(Vector3{0.0f, 0.0f, 30.0f})});
		world.Index();
		CHECK(world.Point(true) == "b");
		world.Data.Set(wall, scene::Transform{CFrame(Vector3{0.0f, 0.0f, -5.0f})});
		world.Index();
		CHECK(world.Point(false) == "ec");
	}
}

TEST_CASE("the screen's own controls come before a held tool", "[client][gui][tools]") {
	World world;
	const Entity screen = world.Data.CreateInstance(gui::GuiClass("ScreenGui"), "Hud");
	world.Data.SetParent(world.Button, screen);
	world.List.Commands[0].Collector = screen;
	world.List.Commands[0].Spatial = false;
	world.List.Commands[0].Bounds = core::Rect{700.0f, 350.0f, 900.0f, 550.0f};
	world.List.Commands[0].Clip = world.List.Commands[0].Bounds;
	CHECK(world.Point(true) == "b");
	CHECK(world.Point(false) == "ec");
	CHECK(world.Point(true, {10.0f, 10.0f}) == "+");
	CHECK(world.Point(false, {10.0f, 10.0f}) == "-");
}
