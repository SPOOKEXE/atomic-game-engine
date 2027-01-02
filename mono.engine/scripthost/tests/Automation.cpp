// `AutomationService` through both script languages, with a test in the host's place.
//
// The host half is `engine.input.automation` and the client. What is here is what a
// script sees and what it leaves in the world's queue: which inputs, on which ticks,
// what it can find on the screen, and what is let go when it ends.

#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/characters/InputAutomation.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/VirtualDeviceService.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.scripthost.automation")
TEST_DEPENDS("engine.scene.inputautomation")

using engine::core::UDim2;
using engine::core::Vector2;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::script::Language;
using engine::script::Runtime;
using engine::script::RuntimeLimits;
using namespace engine::scene;

namespace {
	constexpr Language LANGUAGES[] = {Language::Luau, Language::JavaScript};

	// A client may only write on what it made, so answers go on a sheet of its own.
	constexpr std::string_view LUAU_START = R"(
		local Auto = game:GetService("AutomationService")
		local sheet = workspace:FindFirstChild("Sheet")
		if sheet == nil then
			sheet = Instance.new("Folder")
			sheet.Name = "Sheet"
			sheet.Parent = workspace
		end
	)";
	constexpr std::string_view JS_START = R"(
		const Auto = game.GetService("AutomationService");
		let sheet = workspace.FindFirstChild("Sheet");
		if (sheet === null) {
			sheet = Instance.new("Folder");
			sheet.Name = "Sheet";
			sheet.Parent = workspace;
		}
	)";

	RuntimeLimits Limits(engine::script::HostRole role) {
		RuntimeLimits limits;
		limits.Role = role;
		return limits;
	}

	Store Fresh(const char *name) {
		EnsureClassTree();
		RegisterSceneComponents();
		RegisterSceneClasses();
		engine::physics::RegisterPhysicsComponents();
		engine::script::RegisterScriptComponents();
		engine::gui::RegisterGuiClasses();
		return Store(name);
	}

	std::string Said(const AutomationEntry &entry) {
		const auto whole = [](float number) { return std::to_string(static_cast<int>(std::lround(number))); };
		const auto place = [&](float x, float y) { return whole(x) + "," + whole(y); };
		if (const auto *finger = std::get_if<TouchAutomationEvent>(&entry.What)) {
			const char *phase = finger->Phase == TouchAutomationPhase::Down ? "+"
								: finger->Phase == TouchAutomationPhase::Up ? "-"
																			: "~";
			return "finger" + std::to_string(finger->Finger) + phase + place(finger->X, finger->Y);
		}
		const auto &event = std::get<InputAutomationEvent>(entry.What);
		const char *edge = event.State == InputAutomationState::Up ? "-" : "+";
		switch (event.Kind) {
		case InputAutomationKind::MouseMove:
			return (event.Relative ? "by" : "to") + place(event.X, event.Y);
		case InputAutomationKind::MouseButton:
			return event.Button + edge;
		case InputAutomationKind::MouseWheel:
			return "wheel" + whole(event.Wheel);
		case InputAutomationKind::Text:
			return "'" + event.Text + "'";
		case InputAutomationKind::GamepadAxis:
			return std::string(Describe(event.Code)) + place(event.X * 100.0f, event.Y * 100.0f);
		default:
			return std::string(Describe(event.Code)) + edge;
		}
	}

	// One world with a screen, a player and a client runtime in the language asked for.
	struct Stage {
		Store World;
		std::unique_ptr<Runtime> Scripts;
		Language Which;
		Entity Screen;
		AutomationRefusal Blocked = AutomationRefusal::None;

		Stage(const char *name, Language language) : World(Fresh(name)), Which(language) {
			REQUIRE(InstallServices(World) != NULL_ENTITY);
			REQUIRE(engine::gui::InstallGuiServices(World) != NULL_ENTITY);
			const Entity player = AddPlayer(World, "Ada", true, 99);
			Screen = World.CreateInstance(engine::gui::GuiClass("ScreenGui"), "Screen");
			REQUIRE(World.SetParent(Screen, World.FindFirstChild(player, engine::gui::PLAYER_GUI)));
			Host();
			Open();
		}

		void Open(const RuntimeLimits &limits = Limits(engine::script::HostRole::OfClient())) {
			Scripts = engine::script::MakeRuntime(World, Which, limits);
			REQUIRE(Scripts != nullptr);
		}

		void Host() {
			EnsureAutomation(World).Host({800.0f, 600.0f}, Blocked);
		}

		Entity Box(const char *klass, const char *name, float x, float y, float w, float h) {
			const Entity made = World.CreateInstance(engine::gui::GuiClass(klass), name);
			REQUIRE(World.SetParent(made, Screen));
			auto *element = World.GetMutable<engine::gui::Element>(made);
			element->Position = UDim2{0.0f, x, 0.0f, y};
			element->Size = UDim2{0.0f, w, 0.0f, h};
			return made;
		}

		void Layout() {
			// A client's scripts see the player's own copies, which the host keeps in step.
			const Entity player = World.Resource<LocalPlayer>()->Instance;
			(void)engine::gui::RefreshPlayerGuiProjection(World, player, CharacterOf(World, player));
			engine::gui::Screen screen;
			screen.Width = 800.0f;
			screen.Height = 600.0f;
			engine::gui::Layout(World, screen);
		}

		bool Try(std::string_view luau, std::string_view javascript) {
			const bool first = Which == Language::Luau;
			const std::string source =
				first ? std::string(LUAU_START) + std::string(luau)
					  : "(() => {" + std::string(JS_START) + std::string(javascript) + "})()";
			return Scripts->Run(source);
		}

		void Run(std::string_view luau, std::string_view javascript) {
			const bool ran = Try(luau, javascript);
			INFO(Scripts->LastError());
			REQUIRE(ran);
		}

		// What a script wrote with `sheet:SetAttribute(name, text)`.
		std::string Answer(const char *name) {
			const Entity sheet = World.FindFirstChild(WorkspaceOf(World), "Sheet");
			engine::ecs::AttributeValue value;
			if (!engine::ecs::GetAttribute(World, sheet, engine::core::Name(name), value)) return "(none)";
			return value.Type == engine::ecs::PropertyType::String ? value.String : "(not text)";
		}

		// One frame of a host: feed what is due, then tick. Returns what was fed.
		std::string Beat() {
			Host();
			std::string fed;
			for (const AutomationEntry &entry : EnsureAutomation(World).TakeDue(World.Time().Tick))
				fed += (fed.empty() ? "" : " ") + Said(entry);
			World.ClearChanges();
			World.AdvanceTick(World.Time().Delta);
			const bool beat = Scripts == nullptr || Scripts->Heartbeat(World.Time().Delta);
			INFO((Scripts == nullptr ? std::string() : Scripts->LastError()));
			CHECK(beat);
			World.FlushSignals();
			return fed;
		}

		std::string Beats(int ticks) {
			std::string fed;
			for (int tick = 0; tick < ticks; tick++) {
				if (tick > 0) fed += " | ";
				fed += Beat();
			}
			return fed;
		}
	};
}

TEST_CASE("a script's requests reach the host in order, one tick apart where they must", "[automation]") {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Stage stage("automation_requests", language);
		stage.Beat();
		stage.Run(
			R"(
			assert(Auto:Click(Vector2.new(40, 50)))
			assert(Auto:TypeText("hi"))
			assert(Auto:TapKey(Enum.KeyCode.Return))
			assert(Auto:MoveMouseBy(Vector2.new(-5, 7)))
			assert(Auto:Scroll(-2))
			assert(Auto:Click(nil, Enum.UserInputType.MouseButton2))
			)",
			R"(
			const ok = ([taken, why]) => { if (!taken || why !== null) throw new Error("refused " + why) }
			ok(Auto.Click(Vector2.new(40, 50)))
			ok(Auto.TypeText("hi"))
			ok(Auto.TapKey(Enum.KeyCode.Return))
			ok(Auto.MoveMouseBy(Vector2.new(-5, 7)))
			ok(Auto.Scroll(-2))
			ok(Auto.Click(null, Enum.UserInputType.MouseButton2))
			)"
		);
		CHECK(
			stage.Beats(7) ==
			"to40,50 left+ | left- | 'hi' Return+ | Return- by-5,7 | wheel-2 | right+ | right-"
		);

		stage.Run(
			R"(
			Auto:HoldKey(Enum.KeyCode.W, 3 / 60)
			Auto:SetThumbstick(Enum.KeyCode.Thumbstick1, Vector2.new(0.5, -1))
			Auto:KeyDown(Enum.KeyCode.ButtonA)
			Auto:TouchTap(Vector2.new(9, 9), 2)
			Auto:TouchDrag(Vector2.new(0, 0), Vector2.new(20, 40), 2 / 60)
			)",
			R"(
			Auto.HoldKey(Enum.KeyCode.W, 3 / 60)
			Auto.SetThumbstick(Enum.KeyCode.Thumbstick1, Vector2.new(0.5, -1))
			Auto.KeyDown(Enum.KeyCode.ButtonA)
			Auto.TouchTap(Vector2.new(9, 9), 2)
			Auto.TouchDrag(Vector2.new(0, 0), Vector2.new(20, 40), 2 / 60)
			)"
		);
		CHECK(
			stage.Beats(5) == "W+ Thumbstick150,-100 ButtonA+ finger2+9,9 finger0+0,0 | finger2-9,9 "
							  "finger0~10,20 | finger0~20,40 | W- finger0-20,40 | "
		);
		// The stick and the button are held until the script lets go.
		CHECK(EnsureAutomation(stage.World).Held().size() == 2);
		stage.Run("Auto:ReleaseAll()", "Auto.ReleaseAll()");
		CHECK(stage.Beat() == "Thumbstick10,0 ButtonA-");
		CHECK_FALSE(EnsureAutomation(stage.World).Active());
	}
}

TEST_CASE("a request that cannot be made says why, and a wrong one is an error", "[automation]") {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Stage stage("automation_refusals", language);
		stage.Box("TextButton", "Gone", 0, 0, 10, 10);
		stage.World.GetMutable<engine::gui::Element>(stage.World.FindFirstChild(stage.Screen, "Gone"))
			->Visible = false;
		stage.Layout();
		const auto said = [&](std::string_view luau, std::string_view javascript) {
			stage.Run(
				"local taken, why = " + std::string(luau) +
					"\nsheet:SetAttribute('Said', tostring(taken) .. ' ' .. "
					"tostring(why))",
				"const [taken, why] = " + std::string(javascript) +
					"\nsheet.SetAttribute('Said', taken + ' ' + why)"
			);
			return stage.Answer("Said");
		};
		CHECK(
			said("Auto:MoveMouse(Vector2.new(800, 1))", "Auto.MoveMouse(Vector2.new(800, 1))") ==
			"false OutsideViewport"
		);
		CHECK(
			said("Auto:TouchTap(Vector2.new(-1, 1))", "Auto.TouchTap(Vector2.new(-1, 1))") ==
			"false OutsideViewport"
		);
		CHECK(
			said(
				"Auto:Click(game:GetService('Players').LocalPlayer.PlayerGui.Screen.Gone)",
				"Auto.Click(game.GetService('Players').LocalPlayer.FindFirstChild('PlayerGui')"
				".FindFirstChild('Screen').FindFirstChild('Gone'))"
			) == "false NotVisible"
		);
		stage.Run(
			"for call = 1, 64 do assert(Auto:Scroll(0)) end",
			"for (let call = 0; call < 64; call++) if (!Auto.Scroll(0)[0]) throw new Error('refused')"
		);
		CHECK(said("Auto:Scroll(0)", "Auto.Scroll(0)") == "false RateLimited");
		stage.Blocked = AutomationRefusal::StoppedByUser;
		stage.Beat();
		CHECK(said("Auto:TapKey('W')", "Auto.TapKey('W')") == "false StoppedByUser");
		CHECK(stage.Beat().empty());

		stage.Blocked = AutomationRefusal::None;
		stage.Beat();
		for (const std::string_view wrong :
			 {"KeyDown(Enum.KeyCode.Unknown)",
			  "KeyDown(Enum.KeyCode.Thumbstick1)",
			  "KeyDown('Nothing')",
			  "HoldKey(Enum.KeyCode.W, 1e9)",
			  "HoldKey(Enum.KeyCode.W, -1)",
			  "TypeText('\\n')",
			  "SetThumbstick(Enum.KeyCode.Thumbstick1, Vector2.new(2, 0))",
			  "SetThumbstick(Enum.KeyCode.W, Vector2.new(0, 0))",
			  "MouseDown(Enum.UserInputType.Keyboard)",
			  "TouchTap(Vector2.new(1, 1), 10)",
			  "FindGui({ Nmae SEP 'x' })",
			  "FindGui({ Class SEP 'Nope' })",
			  "GetVisibleParts({ MaxParts SEP 0 })",
			  "WaitForGui('x')",
			  "MoveMouse(Vector2.new(0/0, 1))"}) {
			CAPTURE(wrong);
			std::string call(wrong);
			if (const size_t at = call.find("SEP"); at != std::string::npos)
				call.replace(
					at - (language == Language::Luau ? 0 : 1),
					language == Language::Luau ? 3 : 4,
					language == Language::Luau ? "=" : ":"
				);
			// A JavaScript chunk is an async function here, so its error is caught inside.
			stage.Run(
				"assert(not pcall(function() Auto:" + call + " end))",
				"let threw = false; try { Auto." + call +
					" } catch (error) { threw = true }; if (!threw) throw new Error('taken')"
			);
		}
		CHECK_FALSE(EnsureAutomation(stage.World).Active());
	}
}

TEST_CASE("only a client's own scripts have automation", "[automation]") {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Stage stage("automation_roles", language);

		stage.Open(Limits(engine::script::HostRole::OfServer()));
		CHECK_FALSE(stage.Try("", ""));
		CHECK(stage.Scripts->LastError().find("'automation' script capability") != std::string::npos);

		RuntimeLimits plugin = Limits(engine::script::HostRole::OfClient());
		plugin.Origin = engine::script::ScriptOrigin::Plugin;
		CHECK_FALSE(
			engine::script::HasCapabilities(
				plugin.EffectiveCapabilities(), engine::script::ScriptCapabilities::Automation
			)
		);

		RuntimeLimits narrow = Limits(engine::script::HostRole::OfClient());
		narrow.Capabilities =
			engine::script::ScriptCapabilities::World | engine::script::ScriptCapabilities::Input;
		stage.Open(narrow);
		CHECK_FALSE(stage.Try("", ""));
	}
}

TEST_CASE("a script finds what a person sees on the screen", "[automation]") {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Stage stage("automation_gui", language);
		const Entity play = stage.Box("TextButton", "Begin", 100, 100, 80, 40);
		const Entity quit = stage.Box("TextButton", "Quit", 100, 200, 80, 40);
		const Entity title = stage.Box("TextLabel", "Title", 0, 0, 800, 50);
		const Entity hidden = stage.Box("TextButton", "Secret", 300, 300, 80, 40);
		stage.World.GetMutable<engine::gui::Label>(play)->Text = "Play now";
		stage.World.GetMutable<engine::gui::Label>(quit)->Text = "Quit";
		stage.World.GetMutable<engine::gui::Label>(title)->Text = "Play the game";
		stage.World.GetMutable<engine::gui::Element>(hidden)->Visible = false;
		stage.Layout();
		stage.Run(
			R"(
			local gui = game:GetService("Players").LocalPlayer.PlayerGui
			assert(Auto:FindGui("Begin") == gui.Screen.Begin)
			assert(Auto:FindGui({ Text = "Quit" }) == gui.Screen.Quit)
			assert(Auto:FindGui({ TextContains = "Play", Class = "TextLabel" }) == gui.Screen.Title)
			assert(Auto:FindGui("Secret") == nil)
			assert(Auto:FindGui("Begin", gui.Screen.Title) == nil)
			assert(#Auto:FindAllGui({ TextContains = "Play" }) == 2)
			assert(#Auto:GetInteractiveGui() == 2 and #Auto:GetInteractiveGui(gui) == 2)
			assert(Auto:GetGuiPoint(gui.Screen.Begin) == Vector2.new(140, 120))
			assert(Auto:GetGuiPoint(gui.Screen.Secret) == nil)
			assert(Auto:GetGuiAtPoint(Vector2.new(140, 210)) == gui.Screen.Quit)
			assert(Auto:GetGuiAtPoint(Vector2.new(700, 590)) == nil)
			assert(Auto:GetViewportSize() == Vector2.new(800, 600))
			assert(Auto:Click(gui.Screen.Quit))
			)",
			R"(
			const check = (good, what) => { if (!good) throw new Error(what) }
			const gui = game.GetService("Players").LocalPlayer.FindFirstChild("PlayerGui")
			const made = (name) => gui.FindFirstChild("Screen").FindFirstChild(name)
			check(Auto.FindGui("Begin").Equals(made("Begin")), "name")
			check(Auto.FindGui({ Text: "Quit" }).Equals(made("Quit")), "text")
			check(Auto.FindGui({ TextContains: "Play", Class: "TextLabel" }).Equals(made("Title")), "class")
			check(Auto.FindGui("Secret") === null, "hidden")
			check(Auto.FindGui("Begin", made("Title")) === null, "root")
			check(Auto.FindAllGui({ TextContains: "Play" }).length === 2, "all")
			check(Auto.GetInteractiveGui().length === 2 && Auto.GetInteractiveGui(gui).length === 2, "interactive")
			check(Auto.GetGuiPoint(made("Begin")).X === 140, "point")
			check(Auto.GetGuiPoint(made("Secret")) === null, "hidden point")
			check(Auto.GetGuiAtPoint(Vector2.new(140, 210)).Equals(made("Quit")), "under")
			check(Auto.GetGuiAtPoint(Vector2.new(700, 590)) === null, "nothing under")
			check(Auto.GetViewportSize().Y === 600, "size")
			check(Auto.Click(made("Quit"))[0], "click")
			)"
		);
		CHECK(stage.Beat() == "to140,220 left+");
	}
}

TEST_CASE("a script sees the world through the player's camera", "[automation]") {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Stage stage("automation_world", language);
		Store &world = stage.World;
		engine::physics::PreparePhysicsWorld(world);
		const Entity camera = world.Create();
		world.Set(camera, Transform{engine::core::CFrame{Vector3{0, 5, 0}}});
		world.Set(camera, Camera{});
		world.SetResource(ActiveCamera{camera});
		REQUIRE(SetViewportSize(world, 800, 600));
		const auto part = [&](const char *name, Vector3 at) {
			PartDesc desc;
			desc.Frame = engine::core::CFrame{at};
			const Entity made = MakePart(world, desc);
			world.SetInstanceName(made, name);
			world.SetParent(made, WorkspaceOf(world));
			return made;
		};
		part("Far", {0, 5, -40});
		part("Near", {1, 5, -10});
		part("Behind", {0, 5, 20});
		part("Aside", {60, 5, -10});
		REQUIRE(
			LoadCharacter(world, world.Resource<LocalPlayer>()->Instance, engine::core::CFrame{{0, 5, -4}}) !=
			NULL_ENTITY
		);
		InputState input;
		input.Down.Set(KeyCode::W, true);
		input.MousePosition = {12, 34};
		world.SetResource(input);
		stage.Run(
			R"(
			local point, seen, depth = Auto:WorldToScreen(Vector3.new(0, 5, -40))
			assert(point == Vector2.new(400, 300) and seen and math.abs(depth - 40) < 0.01)
			local _, behind = Auto:WorldToScreen(Vector3.new(0, 5, 20))
			assert(behind == false)
			local parts, distances = Auto:GetVisibleParts()
			assert(#parts == 2 and parts[1].Name == "Near" and parts[2].Name == "Far", #parts)
			assert(math.abs(distances[2] - 40) < 0.01)
			assert(#Auto:GetVisibleParts({ MaxDistance = 20 }) == 1 and #Auto:GetVisibleParts({ MaxParts = 1 }) == 1)
			local me = Auto:GetCharacterState()
			assert(me.Health == 100 and me.Position.Z < -3 and type(me.State) == "string")
			local held = Auto:GetHeldInput()
			assert(held.Keys[1] == "W" and #held.Keys == 1 and held.MousePosition == Vector2.new(12, 34))
			assert(Auto:GetStatus().Available and Auto:GetStatus().Waiting == 0)
			)",
			R"(
			const check = (good, what) => { if (!good) throw new Error(what) }
			const [point, seen, depth] = Auto.WorldToScreen(Vector3.new(0, 5, -40))
			check(point.X === 400 && point.Y === 300 && seen && Math.abs(depth - 40) < 0.01, "point")
			check(Auto.WorldToScreen(Vector3.new(0, 5, 20))[1] === false, "behind")
			const [parts, distances] = Auto.GetVisibleParts()
			check(parts.length === 2 && parts[0].Name === "Near" && parts[1].Name === "Far", "parts")
			check(Math.abs(distances[1] - 40) < 0.01, "distance")
			check(Auto.GetVisibleParts({ MaxDistance: 20 })[0].length === 1, "reach")
			const me = Auto.GetCharacterState()
			check(me.Health === 100 && me.Position.Z < -3 && typeof me.State === "string", "character")
			const held = Auto.GetHeldInput()
			check(held.Keys[0] === "W" && held.Keys.length === 1 && held.MousePosition.X === 12, "held")
			check(Auto.GetStatus().Available && Auto.GetStatus().Waiting === 0, "status")
			)"
		);

		// Without a vanishing point the picture is as wide far away as it is close by, and
		// what hides a part stands beside the camera and not in front of the eye.
		Camera flat;
		flat.Projection = engine::scene::CameraProjection::Orthographic;
		flat.OrthographicSize = 24.0f;
		world.Set(camera, flat);
		part("Wide", {12, 5, -2});
		part("Shade", {12, 5, -20});
		engine::physics::SyncBroadphase(world);
		stage.Run(
			R"(
			local point, seen, depth = Auto:WorldToScreen(Vector3.new(12, 5, -20))
			assert(point == Vector2.new(700, 300) and seen and math.abs(depth - 20) < 0.01)
			local function names(options)
				local found = {}
				for _, part in Auto:GetVisibleParts(options) do table.insert(found, part.Name) end
				return table.concat(found, " ")
			end
			assert(names() == "Near Wide Shade Far", names())
			assert(names({ Unobstructed = true }) == "Near Wide Far", names({ Unobstructed = true }))
			assert(Auto:GetWorldAtPoint(Vector2.new(700, 300)).Instance.Name == "Wide")
			)",
			R"(
			const check = (good, what) => { if (!good) throw new Error(what) }
			const [at, onScreen, ahead] = Auto.WorldToScreen(Vector3.new(12, 5, -20))
			check(at.X === 700 && at.Y === 300 && onScreen && Math.abs(ahead - 20) < 0.01, "flat point")
			const names = (options) => Auto.GetVisibleParts(options)[0].map((part) => part.Name).join(" ")
			check(names() === "Near Wide Shade Far", names())
			check(names({ Unobstructed: true }) === "Near Wide Far", names({ Unobstructed: true }))
			check(Auto.GetWorldAtPoint(Vector2.new(700, 300)).Instance.Name === "Wide", "flat hit")
			)"
		);
	}
}

TEST_CASE("a script waits for a button to appear and for its input to arrive", "[automation]") {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Stage stage("automation_waits", language);
		stage.Beat();
		stage.Run(
			R"(
			task.spawn(function()
				local found = Auto:WaitForGui({ Text = "Go" }, 2)
				sheet:SetAttribute("Found", found.Name)
			end)
			task.spawn(function()
				sheet:SetAttribute("Missing", tostring(Auto:WaitForGui("Never", 2 / 60)))
			end)
			task.spawn(function()
				Auto:HoldKey(Enum.KeyCode.W, 3 / 60)
				sheet:SetAttribute("Idle", tostring(Auto:WaitUntilIdle()))
				Auto:HoldKey(Enum.KeyCode.W, 10)
				sheet:SetAttribute("Late", tostring(Auto:WaitUntilIdle(2 / 60)))
			end)
			)",
			R"(
			(async () => {
				const found = await Auto.WaitForGui({ Text: "Go" }, 2)
				sheet.SetAttribute("Found", found.Name)
			})();
			(async () => {
				sheet.SetAttribute("Missing", (await Auto.WaitForGui("Never", 2 / 60)) === null ? "nil" : "found")
			})();
			(async () => {
				Auto.HoldKey(Enum.KeyCode.W, 3 / 60)
				sheet.SetAttribute("Idle", String(await Auto.WaitUntilIdle()))
				Auto.HoldKey(Enum.KeyCode.W, 10)
				sheet.SetAttribute("Late", String(await Auto.WaitUntilIdle(2 / 60)))
			})();
			)"
		);
		stage.Beats(3);
		CHECK(stage.Answer("Missing") == "nil");
		CHECK(stage.Answer("Idle") == "(none)");
		stage.Beats(4);
		CHECK(stage.Answer("Idle") == "true");
		stage.Beats(4);
		CHECK(stage.Answer("Late") == "false");
		CHECK(stage.Answer("Found") == "(none)");
		const Entity go = stage.Box("TextButton", "GoButton", 10, 10, 50, 50);
		stage.World.GetMutable<engine::gui::Label>(go)->Text = "Go";
		stage.Layout();
		stage.Beats(2);
		CHECK(stage.Answer("Found") == "GoButton");
	}
}

TEST_CASE(
	"input a script held is let go when it ends, and it hears when the player stops it", "[automation]"
) {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Stage stage("automation_ends", language);
		stage.Beat();
		const auto hold = [&] {
			stage.Run(
				R"(
				Auto.OnStopped:Connect(function(reason)
					sheet:SetAttribute("Stopped", reason)
				end)
				Auto:KeyDown(Enum.KeyCode.W)
				task.spawn(function()
					Auto:WaitUntilIdle()
					Auto:HoldKey(Enum.KeyCode.Space, 5)
					sheet:SetAttribute("Held", tostring(Auto:WaitUntilIdle()))
				end)
				)",
				R"(
				Auto.OnStopped.Connect((reason) => {
					sheet.SetAttribute("Stopped", reason)
				});
				Auto.KeyDown(Enum.KeyCode.W);
				(async () => {
					await Auto.WaitUntilIdle()
					Auto.HoldKey(Enum.KeyCode.Space, 5)
					sheet.SetAttribute("Held", String(await Auto.WaitUntilIdle()))
				})();
				)"
			);
			stage.Beats(6);
			REQUIRE(EnsureAutomation(stage.World).Held().size() == 2);
		};

		hold();
		stage.Blocked = AutomationRefusal::NotFocused;
		stage.Beats(2);
		CHECK(stage.Answer("Stopped") == "NotFocused");
		CHECK(stage.Answer("Held") == "false");
		CHECK_FALSE(EnsureAutomation(stage.World).Active());

		// The runtime goes, and what it held is taken back at once.
		stage.Blocked = AutomationRefusal::None;
		stage.Beat();
		hold();
		// A withdrawal, not two releases: a release would complete the actions
		// those keys hold, as if the player had let go.
		const uint64_t withdrawn = EnsureAutomation(stage.World).Withdrawals();
		stage.Scripts.reset();
		engine::script::ReapEndedRuntimes(stage.World);
		CHECK(stage.Beat().empty());
		CHECK(EnsureAutomation(stage.World).Withdrawals() == withdrawn + 1);
		CHECK(EnsureAutomation(stage.World).Held().empty());
		CHECK_FALSE(EnsureAutomation(stage.World).Active());
	}
}
