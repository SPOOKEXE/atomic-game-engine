// The interface a UI author reaches for, driven end to end in both languages.
//
// **A gui signal that exists and never fires is the failure this module names
// twice**, and until v0.18 the shipped client never routed gui input at all - the
// router was constructed, read for its hover and never `Update`d. So this suite
// does not assert that a connection can be made: it stands a real world up, lays
// it out, compiles the draw list, drives `gui::Router` with a pointer, hands what
// comes out to `Runtime::DeliverGuiEvents` and beats. Every signal below is
// asserted to have *fired*, in Luau and in JavaScript, from one script.
//
// **The tween cases go through the barrier too**, because a `TweenPosition` that
// created a record and never advanced it would pass any check made on the tick it
// was called: `TweenTable::Advance` runs at the head of `Heartbeat`, so the
// assertion is what the property reads after some beats and what the completion
// callback wrote.
//
// The answer crosses as an attribute on the `Workspace` rather than as a local,
// for `ScriptCall.cpp`'s reason one door along: `Runtime::Run` reports whether a
// chunk ran and not what it evaluated to, and each chunk's globals are its own.

#include <engine/core/Name.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>
#include <engine/gui/Typing.hpp>
#include <engine/gui/VirtualCollection.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.scripthost.guisurface")
TEST_DEPENDS("engine.gui.input")
TEST_DEPENDS("engine.scripthost.scriptcall")

using engine::core::Name;
using engine::core::UDim2;
using engine::core::Vector2;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;
using engine::script::Runtime;

namespace {
	const std::vector<Language> LANGUAGES = {Language::Luau, Language::JavaScript};

	// A world with one occupant, whose own `PlayerGui` holds one `ScreenGui`.
	//
	// **Through `scene::AddPlayer` rather than a hand-parented container**, for
	// the reason `ScriptCall.cpp`'s `OneOccupant` gives: the four containers are
	// what that function *is*, and a `PlayerGui` made by hand is a row the join
	// pipeline never produced. It is also how a script reaches one -
	// `Players.LocalPlayer.PlayerGui` - where a root instance has no route at
	// all.
	//
	// **A player's own copy rather than the `StarterGui` template**, because that
	// is the container `GetGuiObjectsAtPosition` is called on and the one whose
	// scoping the answer depends on. `gui::Layout` draws from either.
	struct Interface {
		Store Data;
		engine::gui::CompileRequest Request;
		engine::gui::Compiled List;
		engine::gui::Router Route;

		Entity PlayerGui = NULL_ENTITY;
		Entity Screen = NULL_ENTITY;

		explicit Interface(const char *name) : Data(name) {
			engine::scene::EnsureClassTree();
			engine::scene::RegisterSceneComponents();
			engine::scene::RegisterSceneClasses();
			engine::gui::RegisterGuiClasses();
			REQUIRE(engine::scene::InstallServices(Data) != NULL_ENTITY);

			// **Both installers, which is what a host does.** `gui`'s services
			// cannot come from `scene`'s - the two modules may not link each
			// other - so `GuiService` is absent from a world that called only one
			// of them, and `game:GetService('GuiService')` then refuses.
			REQUIRE(engine::gui::InstallGuiServices(Data) != NULL_ENTITY);

			Request.Display.Width = 800.0f;
			Request.Display.Height = 600.0f;

			const Entity player = engine::scene::AddPlayer(Data, "Ada", true, 99);
			REQUIRE(player != NULL_ENTITY);

			PlayerGui = Data.FindFirstChild(player, engine::gui::PLAYER_GUI);
			REQUIRE(PlayerGui != NULL_ENTITY);

			Screen = Make("ScreenGui", "ScreenGui", PlayerGui);
		}

		// **Named at creation and never by writing `Name` afterwards.** That
		// property is a `core::Name` and writing one through the by-name setter
		// takes an interned value rather than a `string_view`; `CreateInstance`
		// takes the spelling and is the door every other caller uses.
		Entity Make(std::string_view klass, std::string_view name, Entity parent) {
			const Entity made = Data.CreateInstance(engine::gui::GuiClass(klass), name);
			REQUIRE(made != NULL_ENTITY);
			REQUIRE(Data.SetParent(made, parent));
			return made;
		}

		// A named element with a pixel rectangle, so a script can reach it by
		// name and a pointer can be aimed at it.
		Entity Box(std::string_view klass, std::string_view name, float x, float y, float w, float h) {
			const Entity made = Make(klass, name, Screen);

			engine::gui::Element element;
			element.Position = UDim2{0.0f, x, 0.0f, y};
			element.Size = UDim2{0.0f, w, 0.0f, h};
			Data.Set(made, element);
			return made;
		}

		void Compile() {
			Request.Hovered = Route.Hovered();
			Request.Pressed = Route.Pressed();
			List.Rebuild(Data, Request);
		}

		// One frame of the client's interface loop: compile, route, deliver, beat.
		//
		// **The whole chain and not a hand-built `GuiEvent`.** A test that
		// synthesised events would pass against a router nothing calls, which is
		// exactly the bug that shipped - so the pointer goes in and a signal
		// comes out.
		void Frame(Runtime &runtime, float x, float y, bool down) {
			engine::gui::Pointer pointer;
			pointer.Position = Vector2{x, y};
			pointer.Down = down;
			Step(runtime, pointer);
		}

		// `Frame` for a pointer that does more than point and press.
		void Step(Runtime &runtime, const engine::gui::Pointer &pointer) {
			Compile();
			runtime.DeliverGuiEvents(Route.Update(Data, List.Commands(), pointer));

			Data.FlushSignals();
			INFO(runtime.LastError());
			REQUIRE(runtime.Heartbeat(1.0f / 60.0f));
		}

		// One frame of the client's keyboard half: type, and deliver what Return
		// released.
		//
		// **The composition `Client::Draw` makes, spelled out here for the reason
		// `Frame` spells out the pointer's.** `gui::Type` produces no event -
		// `Router::Update` is where events come from and no press happened - so
		// the caller owes the `FocusReleased` that a script's `FocusLost` is
		// listening for, with `Entered` set. A fixture that fired the signal
		// directly would pass against a runtime that ignored the flag.
		void Typed(Runtime &runtime, const engine::gui::Typing &typing) {
			const engine::gui::TypeResult result = engine::gui::Type(Data, typing);
			if (result.Released) {
				const engine::gui::GuiEvent released{
					.Kind = engine::gui::EventKind::FocusReleased,
					.Instance = result.Instance,
					.Position = {},
					.Local = {},
					.Entered = true,
					.Collection = {},
					.Key = {},
					.Index = UINT32_MAX,
				};
				runtime.DeliverGuiEvents(std::span<const engine::gui::GuiEvent>(&released, 1));
			}

			Data.FlushSignals();
			INFO(runtime.LastError());
			REQUIRE(runtime.Heartbeat(1.0f / 60.0f));
		}

		// What the chunk wrote, as one string.
		std::string Log() {
			engine::ecs::AttributeValue value;
			if (!engine::ecs::GetAttribute(Data, engine::scene::WorkspaceOf(Data), Name("log"), value)) {
				return {};
			}
			return value.String;
		}

		UDim2 PositionOf(Entity instance) {
			UDim2 value;
			REQUIRE(Data.GetProperty(instance, Name("Position"), &value, sizeof(value)));
			return value;
		}

		UDim2 SizeOf(Entity instance) {
			UDim2 value;
			REQUIRE(Data.GetProperty(instance, Name("Size"), &value, sizeof(value)));
			return value;
		}
	};

	// The two spellings of "append to the log", which is the whole of what the
	// scripts below differ by.
	std::string Note(Language language) {
		if (language == Language::Luau) {
			return "local function note(mark)\n"
				   "	workspace:SetAttribute('log', (workspace:GetAttribute('log') or '') .. mark)\n"
				   "end\n";
		}
		return "function note(mark) {\n"
			   "	workspace.SetAttribute('log', (workspace.GetAttribute('log') || '') + mark)\n"
			   "}\n";
	}
}

TEST_CASE(
	"localized label argument methods share one typed surface in both runtimes", "[scripting][guisurface]"
) {
	for (const Language language : LANGUAGES) {
		INFO((language == Language::Luau ? "luau" : "javascript"));
		Interface world("guisurface.localized_arguments");
		const Entity label = world.Box("TextLabel", "Status", 20.0f, 20.0f, 120.0f, 32.0f);
		const auto runtime = MakeRuntime(world.Data, language);
		REQUIRE(runtime != nullptr);
		const std::string source =
			language == Language::Luau
				? "local label = game:GetService('Players').LocalPlayer:FindFirstChild('Status', true)\n"
				  "label:SetLocalizedStringArgument('name', 'Ada')\n"
				  "label:SetLocalizedNumberArgument('total', 12.5)\n"
				  "label:SetLocalizedDateArgument('day', 86400)\n"
				  "label:SetLocalizedStringArgument('name', 'Grace')\n"
				: "let label = game.GetService('Players').LocalPlayer.FindFirstChild('Status', true)\n"
				  "label.SetLocalizedStringArgument('name', 'Ada')\n"
				  "label.SetLocalizedNumberArgument('total', 12.5)\n"
				  "label.SetLocalizedDateArgument('day', 86400)\n"
				  "label.SetLocalizedStringArgument('name', 'Grace')\n";
		REQUIRE(runtime->Run(source.c_str()));
		const auto *arguments = world.Data.Get<engine::gui::LabelLocalizationArguments>(label);
		REQUIRE(arguments != nullptr);
		REQUIRE(arguments->Count == 3);
		CHECK(arguments->Values[0].String == "Grace");
		CHECK(arguments->Values[1].Type == engine::gui::LocalizedArgumentType::Number);
		CHECK(arguments->Values[1].Number == 12.5);
		CHECK(arguments->Values[2].Type == engine::gui::LocalizedArgumentType::Date);
		CHECK(arguments->Values[2].UnixSeconds == 86400);

		const std::string clear =
			language == Language::Luau
				? "local label = game:GetService('Players').LocalPlayer:FindFirstChild('Status', true)\n"
				  "label:ClearLocalizedArgument('total')\n"
				: "let clearLabel = game.GetService('Players').LocalPlayer.FindFirstChild('Status', true)\n"
				  "clearLabel.ClearLocalizedArgument('total')\n";
		REQUIRE(runtime->Run(clear.c_str()));
		CHECK(arguments->Count == 2);
		CHECK(arguments->Values[1].Name == Name("day"));

		const std::array<std::string, 4> invalid =
			language == Language::Luau
				? std::array<std::string, 4>{
					"local bad = game:GetService('Players').LocalPlayer:FindFirstChild('Status', true)\n"
					"bad:SetLocalizedStringArgument('', 'bad')\n",
					"local bad = game:GetService('Players').LocalPlayer:FindFirstChild('Status', true)\n"
					"bad:SetLocalizedStringArgument('long', string.rep('x', 513))\n",
					"local bad = game:GetService('Players').LocalPlayer:FindFirstChild('Status', true)\n"
					"bad:SetLocalizedNumberArgument('nan', 0 / 0)\n",
					"local bad = game:GetService('Players').LocalPlayer:FindFirstChild('Status', true)\n"
					"bad:SetLocalizedDateArgument('fraction', 1.5)\n",
				}
				: std::array<std::string, 4>{
					"let bad1 = game.GetService('Players').LocalPlayer.FindFirstChild('Status', true)\n"
					"bad1.SetLocalizedStringArgument('', 'bad')\n",
					"let bad2 = game.GetService('Players').LocalPlayer.FindFirstChild('Status', true)\n"
					"bad2.SetLocalizedStringArgument('long', 'x'.repeat(513))\n",
					"let bad3 = game.GetService('Players').LocalPlayer.FindFirstChild('Status', true)\n"
					"bad3.SetLocalizedNumberArgument('nan', NaN)\n",
					"let bad4 = game.GetService('Players').LocalPlayer.FindFirstChild('Status', true)\n"
					"bad4.SetLocalizedDateArgument('fraction', 1.5)\n",
				};
		for (const std::string &rejected : invalid) {
			CHECK_FALSE(runtime->Run(rejected.c_str()));
			CHECK(arguments->Count == 2);
			CHECK(arguments->Values[0].Name == Name("name"));
			CHECK(arguments->Values[0].String == "Grace");
			CHECK(arguments->Values[1].Name == Name("day"));
			CHECK(arguments->Values[1].UnixSeconds == 86400);
		}
	}
}

TEST_CASE("every gui signal a button has actually fires, in both languages", "[scripting][guisurface]") {
	// **The audit, made a check.** Nine signals are offered on every instance and
	// three of them name a primary button edge; what this asserts is that each
	// of them reaches a handler when a pointer does the thing it is named for,
	// rather than that it can be connected to.
	//
	// The pointer sequence is one interaction: arrive on the button, move within
	// it, press, release, then leave for the other one. That produces every kind
	// `gui::Router` can emit, in the order it emits them.
	for (const Language language : LANGUAGES) {
		INFO((language == Language::Luau ? "luau" : "javascript"));

		Interface world("guisurface.signals");
		const Entity button = world.Box("TextButton", "Button", 0.0f, 0.0f, 100.0f, 100.0f);
		const Entity other = world.Box("TextButton", "Other", 200.0f, 0.0f, 100.0f, 100.0f);
		REQUIRE(button != NULL_ENTITY);
		REQUIRE(other != NULL_ENTITY);

		const auto runtime = MakeRuntime(world.Data, language);
		REQUIRE(runtime != nullptr);

		const std::string connect =
			language == Language::Luau
				? Note(language) +
					  "local button = game:GetService('Players').LocalPlayer:FindFirstChild('Button', true)\n"
					  "button.MouseEnter:Connect(function() note('enter ') end)\n"
					  "button.MouseMoved:Connect(function() note('moved ') end)\n"
					  "button.InputBegan:Connect(function() note('began ') end)\n"
					  "button.MouseButton1Down:Connect(function() note('down ') end)\n"
					  "button.InputEnded:Connect(function() note('ended ') end)\n"
					  "button.MouseButton1Up:Connect(function() note('up ') end)\n"
					  "button.Activated:Connect(function() note('activated ') end)\n"
					  "button.MouseButton1Click:Connect(function() note('clicked ') end)\n"
					  "button.MouseLeave:Connect(function() note('leave ') end)\n"
				: Note(language) +
					  "let button = game.GetService('Players').LocalPlayer.FindFirstChild('Button', true)\n"
					  "button.MouseEnter.Connect(function () { note('enter ') })\n"
					  "button.MouseMoved.Connect(function () { note('moved ') })\n"
					  "button.InputBegan.Connect(function () { note('began ') })\n"
					  "button.MouseButton1Down.Connect(function () { note('down ') })\n"
					  "button.InputEnded.Connect(function () { note('ended ') })\n"
					  "button.MouseButton1Up.Connect(function () { note('up ') })\n"
					  "button.Activated.Connect(function () { note('activated ') })\n"
					  "button.MouseButton1Click.Connect(function () { note('clicked ') })\n"
					  "button.MouseLeave.Connect(function () { note('leave ') })\n";

		INFO(connect);
		const bool connected = runtime->Run(connect.c_str());
		INFO(runtime->LastError());
		REQUIRE(connected);

		world.Frame(*runtime, 20.0f, 20.0f, false);	 // arrive
		world.Frame(*runtime, 30.0f, 30.0f, false);	 // move within
		world.Frame(*runtime, 30.0f, 30.0f, true);	 // press
		world.Frame(*runtime, 30.0f, 30.0f, false);	 // release on it
		world.Frame(*runtime, 250.0f, 20.0f, false); // leave for the other

		// **`activated` and `clicked` both**, which is what makes
		// `MouseButton1Click` a second name for one event rather than a member
		// that exists and never fires - the failure this suite is named after.
		CHECK(world.Log() == "enter moved began down ended up activated clicked leave ");
	}
}

TEST_CASE(
	"a gui input handler is told which button, where, and how far the wheel", "[scripting][guisurface]"
) {
	for (const Language language : LANGUAGES) {
		INFO((language == Language::Luau ? "luau" : "javascript"));
		Interface world("guisurface.inputobject");
		const Entity panel = world.Box("Frame", "Panel", 0.0f, 0.0f, 300.0f, 300.0f);
		const Entity button = world.Make("TextButton", "Button", panel);
		engine::gui::Element element;
		element.Size = UDim2{0.0f, 100.0f, 0.0f, 100.0f};
		world.Data.Set(button, element);

		const auto runtime = MakeRuntime(world.Data, language);
		REQUIRE(runtime != nullptr);
		const std::string connect =
			language == Language::Luau
				? Note(language) +
					  "local gui = game:GetService('Players').LocalPlayer\n"
					  "local button = gui:FindFirstChild('Button', true)\n"
					  "local panel = gui:FindFirstChild('Panel', true)\n"
					  "local function say(input)\n"
					  "	note(input.UserInputType.Name .. ':' .. input.UserInputState.Name .. ':' ..\n"
					  "		input.Position.X .. ',' .. input.Position.Z .. ' ')\n"
					  "end\n"
					  "button.InputBegan:Connect(say)\n"
					  "button.InputChanged:Connect(say)\n"
					  "button.InputEnded:Connect(say)\n"
					  "button.MouseButton2Click:Connect(function() note('right ') end)\n"
					  "panel.InputChanged:Connect(function(input) note('panel ' .. input.Position.Z .. ' ') "
					  "end)\n"
				: Note(language) +
					  "const gui = game.GetService('Players').LocalPlayer\n"
					  "const button = gui.FindFirstChild('Button', true)\n"
					  "const panel = gui.FindFirstChild('Panel', true)\n"
					  "const say = input => note(input.UserInputType.Name + ':' + input.UserInputState.Name "
					  "+ ':' +\n"
					  "	input.Position.X + ',' + input.Position.Z + ' ')\n"
					  "button.InputBegan.Connect(say)\n"
					  "button.InputChanged.Connect(say)\n"
					  "button.InputEnded.Connect(say)\n"
					  "button.MouseButton2Click.Connect(() => note('right '))\n"
					  "panel.InputChanged.Connect(input => note('panel ' + input.Position.Z + ' '))\n";
		const bool connected = runtime->Run(connect.c_str());
		INFO(runtime->LastError());
		REQUIRE(connected);

		const auto frame = [&](float x, bool primary, bool secondary, float wheel) {
			engine::gui::Pointer pointer;
			pointer.Position = Vector2{x, 20.0f};
			pointer.Down = primary;
			pointer.SecondaryDown = secondary;
			pointer.Wheel = wheel;
			world.Step(*runtime, pointer);
		};
		frame(20.0f, false, false, 0.0f);
		frame(30.0f, true, false, 0.0f);
		frame(30.0f, false, false, 0.0f);
		frame(30.0f, false, true, 0.0f);
		frame(30.0f, false, false, 0.0f);
		frame(30.0f, false, false, 2.0f);
		// A secondary press let go of elsewhere ends where it began and is no click.
		frame(30.0f, false, true, 0.0f);
		frame(200.0f, false, false, 0.0f);

		CHECK(
			world.Log() == "MouseMovement:Change:30,0 panel 0 MouseButton1:Begin:30,0 MouseButton1:End:30,0 "
						   "MouseButton2:Begin:30,0 MouseButton2:End:30,0 right "
						   "MouseWheel:Change:30,2 panel 2 "
						   "MouseButton2:Begin:30,0 MouseButton2:End:200,0 panel 0 "
		);
	}
}

TEST_CASE("the 2D datatypes have their constants, division, Dot and Lerp", "[scripting][guisurface]") {
	for (const Language language : LANGUAGES) {
		INFO((language == Language::Luau ? "luau" : "javascript"));
		Interface world("guisurface.datatypes");
		const auto runtime = MakeRuntime(world.Data, language);
		REQUIRE(runtime != nullptr);
		const bool ran = runtime->Run(
			language == Language::Luau ? R"(
			assert(Vector2.zero.X == 0 and Vector2.one.Y == 1 and Vector2.xAxis.X == 1 and Vector2.yAxis.X == 0)
			local half = -Vector2.new(4, 8) / 2
			assert(half.X == -2 and half.Y == -4)
			assert(Vector2.new(1, 2):Dot(Vector2.new(3, 4)) == 11)
			assert(Vector2.zero:Lerp(Vector2.new(4, 8), 0.5) == Vector2.new(2, 4))
			local size = UDim2.new(UDim.new(0, 0), UDim.new(1, 10)):Lerp(UDim2.new(1, 20, 1, 30), 0.5)
			assert(size == UDim2.new(0.5, 10, 1, 20))
		)"
									   : R"(
			const check = (ok, what) => { if (!ok) throw new Error(what) }
			check(Vector2.zero.X === 0 && Vector2.one.Y === 1 && Vector2.xAxis.X === 1 && Vector2.yAxis.X === 0, 'constants')
			check(Vector2.new(4, 8).div(2).Equals(Vector2.new(2, 4)), 'div')
			check(Vector2.new(1, 2).Dot(Vector2.new(3, 4)) === 11, 'dot')
			check(Vector2.zero.Lerp(Vector2.new(4, 8), 0.5).Equals(Vector2.new(2, 4)), 'lerp')
			const size = UDim2.new(UDim.new(0, 0), UDim.new(1, 10)).Lerp(UDim2.new(1, 20, 1, 30), 0.5)
			check(size.X.Scale === 0.5 && size.X.Offset === 10 && size.Y.Offset === 20, 'udim2')
		)"
		);
		INFO(runtime->LastError());
		CHECK(ran);
	}
}

TEST_CASE("a script reads what is under a point, front to back", "[scripting][guisurface]") {
	// **Two overlapping objects, so the order is asserted and not merely the
	// count.** The `ZIndex` decides, and the second half of each case moves it -
	// a binding that answered tree order would pass the first and fail the
	// second.
	for (const Language language : LANGUAGES) {
		INFO((language == Language::Luau ? "luau" : "javascript"));

		Interface world("guisurface.hittest");
		const Entity under = world.Box("Frame", "Under", 0.0f, 0.0f, 200.0f, 200.0f);
		const Entity over = world.Box("Frame", "Over", 0.0f, 0.0f, 200.0f, 200.0f);
		world.Box("Frame", "Away", 400.0f, 400.0f, 50.0f, 50.0f);

		int32_t front = 5;
		REQUIRE(world.Data.SetProperty(over, Name("ZIndex"), &front, sizeof(front)));

		// **Compiled before the chunk runs**, because `Resolved::Order` is what
		// the answer is sorted by and the compile is what writes it. A world
		// nobody has drawn answers by depth, which is the fallback rather than
		// the contract.
		world.Compile();

		const auto runtime = MakeRuntime(world.Data, language);
		REQUIRE(runtime != nullptr);

		const std::string colon = language == Language::Luau ? ":" : ".";
		const std::string source =
			Note(language) +
			(language == Language::Luau
				 ? "local gui = game:GetService('Players').LocalPlayer:FindFirstChild('PlayerGui', true)\n"
				 : "let gui = game.GetService('Players').LocalPlayer.FindFirstChild('PlayerGui', true)\n") +
			(language == Language::Luau
				 ? "for _, found in ipairs(gui:GetGuiObjectsAtPosition(50, 50)) do note(found.Name .. ' ') "
				   "end\n"
				 : "for (const found of gui.GetGuiObjectsAtPosition(50, 50)) { note(found.Name + ' ') }\n") +
			(language == Language::Luau ? "note('| ' .. #gui:GetGuiObjectsAtPosition(700, 50))\n"
										: "note('| ' + gui.GetGuiObjectsAtPosition(700, 50).length)\n");

		INFO(source);
		const bool ran = runtime->Run(source.c_str());
		INFO(runtime->LastError());
		REQUIRE(ran);
		CHECK(world.Log() == "Over Under | 0");

		// The same point, the order swapped by the property that decides it.
		front = -5;
		REQUIRE(world.Data.SetProperty(over, Name("ZIndex"), &front, sizeof(front)));
		world.Compile();

		const std::string again =
			language == Language::Luau
				? "workspace:SetAttribute('log', '')\n"
				  "local gui = game:GetService('Players').LocalPlayer:FindFirstChild('PlayerGui', true)\n"
				  "for _, found in ipairs(gui:GetGuiObjectsAtPosition(50, 50)) do\n"
				  "	workspace:SetAttribute('log', workspace:GetAttribute('log') .. found.Name .. ' ')\n"
				  "end\n"
				: "workspace.SetAttribute('log', '')\n"
				  "let again = game.GetService('Players').LocalPlayer.FindFirstChild('PlayerGui', true)\n"
				  "for (const found of again.GetGuiObjectsAtPosition(50, 50)) {\n"
				  "	workspace.SetAttribute('log', workspace.GetAttribute('log') + found.Name + ' ')\n"
				  "}\n";

		const bool reran = runtime->Run(again.c_str());
		INFO(runtime->LastError());
		REQUIRE(reran);
		CHECK(world.Log() == "Under Over ");

		// Neither answer was ever the frame nowhere near the point, and the
		// handles name the two that were.
		CHECK(under != over);
	}
}

TEST_CASE("a wheel over an element that takes input is game-processed", "[scripting][guisurface]") {
	// The pointer rests, so the router reports no edge: the layout alone says whose the wheel is.
	for (const Language language : LANGUAGES) {
		INFO((language == Language::Luau ? "luau" : "javascript"));
		Interface world("guisurface.wheel");
		world.Data.SetResource(engine::scene::InputState{});
		const Entity panel = world.Box("Frame", "Panel", 0.0f, 0.0f, 100.0f, 200.0f);
		world.Data.GetMutable<engine::gui::Element>(panel)->Active = true;
		// Nothing in it to scroll, and the wheel is still its own.
		world.Box("ScrollingFrame", "List", 100.0f, 0.0f, 100.0f, 200.0f);
		world.Box("Frame", "Backdrop", 0.0f, 0.0f, 800.0f, 600.0f);
		world.Compile();

		const auto runtime = MakeRuntime(world.Data, language);
		REQUIRE(runtime != nullptr);
		const std::string source =
			Note(language) +
			(language == Language::Luau
				 ? "game:GetService('UserInputService').InputChanged:Connect(function(input, processed)\n"
				   "	note(input.UserInputType.Name .. '=' .. tostring(processed) .. ';')\n"
				   "end)\n"
				 : "game.GetService('UserInputService').InputChanged.Connect((input, processed) => {\n"
				   "	note(input.UserInputType.Name + '=' + String(processed) + ';')\n"
				   "})\n");
		const bool ran = runtime->Run(source.c_str());
		INFO(runtime->LastError());
		REQUIRE(ran);
		for (const float x : {50.0f, 150.0f, 400.0f}) {
			auto *input = world.Data.ResourceMutable<engine::scene::InputState>();
			input->MousePosition = {x, 50.0f};
			input->WheelDelta = 1.0f;
			REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
		}
		CHECK(world.Log() == "MouseWheel=true;MouseWheel=true;MouseWheel=false;");
	}
}

TEST_CASE("a tween on a GuiObject moves it and reports back", "[scripting][guisurface]") {
	// **Through `TweenService`'s table and never beside it**, which is what the
	// last assertion of each language pins: the motion happens at the head of the
	// barrier, on the fixed tick delta, so the property is part way at one beat
	// and arrived at the end - a method that assigned the goal outright would
	// read as arrived on the first.
	for (const Language language : LANGUAGES) {
		INFO((language == Language::Luau ? "luau" : "javascript"));

		Interface world("guisurface.tween");
		const Entity panel = world.Box("Frame", "Panel", 0.0f, 0.0f, 100.0f, 100.0f);

		const auto runtime = MakeRuntime(world.Data, language);
		REQUIRE(runtime != nullptr);

		// A tenth of a second is six beats at sixty hertz, and the case reads the
		// property at three and at eight.
		const std::string source =
			language == Language::Luau
				? Note(language) +
					  "local panel = game:GetService('Players').LocalPlayer:FindFirstChild('Panel', true)\n"
					  "note(tostring(panel:TweenSizeAndPosition(\n"
					  "	UDim2.new(0, 200, 0, 200), UDim2.new(0, 100, 0, 0),\n"
					  "	Enum.EasingDirection.In, Enum.EasingStyle.Linear, 0.1, false,\n"
					  "	function() note('done ') end)))\n"
					  "note(' ')\n"
				: Note(language) +
					  "let panel = game.GetService('Players').LocalPlayer.FindFirstChild('Panel', true)\n"
					  "note(String(panel.TweenSizeAndPosition(\n"
					  "	UDim2.new(0, 200, 0, 200), UDim2.new(0, 100, 0, 0),\n"
					  "	Enum.EasingDirection.In, Enum.EasingStyle.Linear, 0.1, false,\n"
					  "	function () { note('done ') })))\n"
					  "note(' ')\n";

		INFO(source);
		const bool ran = runtime->Run(source.c_str());
		INFO(runtime->LastError());
		REQUIRE(ran);
		CHECK(world.Log() == "true ");

		for (int beat = 0; beat < 3; beat++) {
			REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
		}

		// Part way, which is what says the barrier is driving it.
		const UDim2 halfway = world.PositionOf(panel);
		CHECK(halfway.X.Offset > 0.0f);
		CHECK(halfway.X.Offset < 100.0f);
		CHECK(world.Log() == "true ");

		for (int beat = 0; beat < 5; beat++) {
			REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
		}

		// Arrived, both goals written, and the callback called exactly once.
		CHECK(world.PositionOf(panel).X.Offset == 100.0f);
		CHECK(world.SizeOf(panel).X.Offset == 200.0f);
		CHECK(world.SizeOf(panel).Y.Offset == 200.0f);
		CHECK(world.Log() == "true done ");

		REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
		CHECK(world.Log() == "true done ");
	}
}

TEST_CASE("override decides whether a second tween takes the object", "[scripting][guisurface]") {
	// **Roblox's flag, and the answer is what a caller reads.** A second
	// `TweenPosition` while the first is running is refused with `false` unless
	// the call says to take over - and a refusal must leave nothing behind, or
	// the cap reclaims records for calls that never ran.
	for (const Language language : LANGUAGES) {
		INFO((language == Language::Luau ? "luau" : "javascript"));

		Interface world("guisurface.override");
		const Entity panel = world.Box("Frame", "Panel", 0.0f, 0.0f, 100.0f, 100.0f);

		const auto runtime = MakeRuntime(world.Data, language);
		REQUIRE(runtime != nullptr);

		const std::string tween = language == Language::Luau
									  ? "panel:TweenPosition(UDim2.new(0, %GOAL%, 0, 0), "
										"Enum.EasingDirection.In, Enum.EasingStyle.Linear, 1, %OVER%)"
									  : "panel.TweenPosition(UDim2.new(0, %GOAL%, 0, 0), "
										"Enum.EasingDirection.In, Enum.EasingStyle.Linear, 1, %OVER%)";

		const auto call = [&](const char *goal, const char *over) {
			std::string body = tween;
			body.replace(body.find("%GOAL%"), 6, goal);
			body.replace(body.find("%OVER%"), 6, over);
			return body;
		};

		const std::string source =
			language == Language::Luau
				? Note(language) +
					  "local panel = game:GetService('Players').LocalPlayer:FindFirstChild('Panel', true)\n"
					  "note(tostring(" +
					  call("500", "false") + ") .. ' ')\n" + "note(tostring(" + call("900", "false") +
					  ") .. ' ')\n" + "note(tostring(" + call("300", "true") + ") .. ' ')\n"
				: Note(language) +
					  "let panel = game.GetService('Players').LocalPlayer.FindFirstChild('Panel', true)\n"
					  "note(String(" +
					  call("500", "false") + ") + ' ')\n" + "note(String(" + call("900", "false") +
					  ") + ' ')\n" + "note(String(" + call("300", "true") + ") + ' ')\n";

		INFO(source);
		const bool ran = runtime->Run(source.c_str());
		INFO(runtime->LastError());
		REQUIRE(ran);

		// Taken, refused, taken over.
		CHECK(world.Log() == "true false true ");

		// Sixty beats is one second, which is the whole of the surviving tween.
		for (int beat = 0; beat < 62; beat++) {
			REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
		}

		// **The third goal and not the first**, which is what says the override
		// cancelled rather than ran beside it - two live tweens on one property
		// would leave whichever wrote last, and the refused one's 900 must appear
		// nowhere.
		CHECK(world.PositionOf(panel).X.Offset == 300.0f);
	}
}

TEST_CASE("a tween refuses a property with no midpoint, in both languages", "[scripting][guisurface]") {
	// **The refusal names the property**, for `TweenService:Create`'s reason: a
	// tween that runs for its whole duration and moves nothing reads as a broken
	// engine. `ScreenGui` has no `Position` at all - a `LayerCollector` is not a
	// `GuiObject` - which is the case a flat instance method table has to answer
	// honestly rather than silently.
	for (const Language language : LANGUAGES) {
		Interface world("guisurface.refusal");

		const auto runtime = MakeRuntime(world.Data, language);
		REQUIRE(runtime != nullptr);

		const std::string source =
			language == Language::Luau
				? "local screen = game:GetService('Players').LocalPlayer:FindFirstChild('ScreenGui', true)\n"
				  "screen:TweenPosition(UDim2.new(0, 10, 0, 10))\n"
				: "let screen = game.GetService('Players').LocalPlayer.FindFirstChild('ScreenGui', true)\n"
				  "screen.TweenPosition(UDim2.new(0, 10, 0, 10))\n";

		INFO(source);
		CHECK_FALSE(runtime->Run(source.c_str()));
		CHECK_FALSE(runtime->LastError().empty());
	}
}

TEST_CASE(
	"a script reads the screen's insets and picks which area a ScreenGui covers", "[scripting][guisurface]"
) {
	for (const Language language : LANGUAGES) {
		INFO((language == Language::Luau ? "luau" : "javascript"));
		Interface world("guisurface.insets");
		const Entity full = world.Make("ScreenGui", "Full", world.PlayerGui);
		// A phone held sideways: a cutout each side and a home indicator.
		world.Request.Display.Width = 844.0f;
		world.Request.Display.Height = 390.0f;
		world.Request.Display.SafeArea = {47.0f, 0.0f, 47.0f, 21.0f};
		world.Compile();

		const auto runtime = MakeRuntime(world.Data, language);
		REQUIRE(runtime != nullptr);
		const std::string source = Note(language) + (language == Language::Luau ? R"(
			local service = game:GetService('GuiService')
			local gui = game:GetService('Players').LocalPlayer.PlayerGui
			local near, far = service:GetGuiInset()
			local safe = service:GetInsetArea(Enum.ScreenInsets.CoreUISafeInsets)
			local whole = service:GetInsetArea(Enum.ScreenInsets.None)
			local bar = service.TopbarInset
			assert(gui.ScreenGui.ScreenInsets == Enum.ScreenInsets.CoreUISafeInsets)
			gui.Full.ScreenInsets = Enum.ScreenInsets.None
			assert(gui.Full.IgnoreGuiInset)
			gui.Full.IgnoreGuiInset = false
			assert(gui.Full.ScreenInsets == Enum.ScreenInsets.CoreUISafeInsets)
			gui.Full.IgnoreGuiInset = true
			assert(gui.Full.ScreenInsets == Enum.ScreenInsets.DeviceSafeInsets)
			assert(gui.Full.ClipToDeviceSafeArea)
			assert(gui.Full.SafeAreaCompatibility == Enum.SafeAreaCompatibility.FullscreenExtension)
			gui.Full.ScreenInsets = Enum.ScreenInsets.None
			service:GetPropertyChangedSignal('TopbarInset'):Connect(function() note('turned') end)
			note(near.X .. ' ' .. far.Y .. ' ' .. safe.Min.X .. ' ' .. safe.Max.X .. ' ' .. safe.Max.Y .. ' '
				.. whole.Max.X .. ' ' .. bar.Max.Y)
		)"
																				: R"(
			const service = game.GetService('GuiService');
			const gui = game.GetService('Players').LocalPlayer.FindFirstChild('PlayerGui');
			const [near, far] = service.GetGuiInset();
			const safe = service.GetInsetArea(Enum.ScreenInsets.CoreUISafeInsets);
			const whole = service.GetInsetArea(Enum.ScreenInsets.None);
			const bar = service.TopbarInset;
			const full = gui.FindFirstChild('Full');
			const check = (ok) => { if (!ok) throw new Error('insets'); };
			full.ScreenInsets = Enum.ScreenInsets.None;
			check(full.IgnoreGuiInset);
			full.IgnoreGuiInset = false;
			check(full.ScreenInsets === Enum.ScreenInsets.CoreUISafeInsets);
			full.IgnoreGuiInset = true;
			check(full.ScreenInsets === Enum.ScreenInsets.DeviceSafeInsets);
			check(full.ClipToDeviceSafeArea);
			check(full.SafeAreaCompatibility === Enum.SafeAreaCompatibility.FullscreenExtension);
			full.ScreenInsets = Enum.ScreenInsets.None;
			service.GetPropertyChangedSignal('TopbarInset').Connect(() => note('turned'));
			note([near.X, far.Y, safe.Min.X, safe.Max.X, safe.Max.Y, whole.Max.X, bar.Max.Y].join(' '));
		)");
		const bool ran = runtime->Run(source.c_str());
		INFO(runtime->LastError());
		REQUIRE(ran);
		CHECK(world.Log() == "47 21 47 797 369 844 58");

		world.Compile();
		CHECK(world.Data.Get<engine::gui::Canvas>(world.Screen)->Area.Min == Vector2{47.0f, 0.0f});
		CHECK(world.Data.Get<engine::gui::Canvas>(full)->Area.Max == Vector2{844.0f, 390.0f});

		// Turned upright, the cutout moves to the top and the script hears it.
		world.Request.Display.Width = 390.0f;
		world.Request.Display.Height = 844.0f;
		world.Request.Display.SafeArea = {0.0f, 47.0f, 0.0f, 34.0f};
		world.Data.ClearChanges();
		world.Compile();
		world.Data.FlushSignals();
		(void)runtime->Heartbeat(1.0f / 60.0f);
		INFO(runtime->LastError());
		CHECK(world.Log().find("turned") != std::string::npos);
		CHECK(world.Data.Get<engine::gui::Canvas>(world.Screen)->Area.Min == Vector2{0.0f, 47.0f});
	}
}

TEST_CASE("the collector and the service carry what an author sets", "[scripting][guisurface]") {
	// **The audit half of this work, written as a check rather than a claim.**
	// `ScreenGui` was said to have `ResetOnSpawn`, `DisplayOrder`, `Enabled` and
	// `IgnoreGuiInset` and `GuiService` to have three settings; all seven are
	// declared properties, so what is worth asserting is not that they store a
	// value but that something *reads* one - a property nothing consults is the
	// hollow member every refusal in this module is about.
	//
	// `Enabled` is the one with teeth: switching it off has to empty the hit
	// test, because `Layout` clears `Rendered` under a disabled collector. The
	// other six are round trips, which is all a setting a host reads can be
	// asserted to do from inside a script.
	for (const Language language : LANGUAGES) {
		INFO((language == Language::Luau ? "luau" : "javascript"));

		Interface world("guisurface.settings");
		world.Box("Frame", "Panel", 0.0f, 0.0f, 200.0f, 200.0f);
		world.Compile();

		const auto runtime = MakeRuntime(world.Data, language);
		REQUIRE(runtime != nullptr);

		const std::string reach =
			language == Language::Luau
				? "local gui = game:GetService('Players').LocalPlayer:FindFirstChild('PlayerGui', true)\n"
				  "local screen = gui:FindFirstChildOfClass('ScreenGui')\n"
				  "local service = game:GetService('GuiService')\n"
				: "let gui = game.GetService('Players').LocalPlayer.FindFirstChild('PlayerGui', true)\n"
				  "let screen = gui.FindFirstChildOfClass('ScreenGui')\n"
				  "let service = game.GetService('GuiService')\n";

		const std::string source =
			Note(language) + reach +
			"screen.DisplayOrder = 7\n"
			"screen.ResetOnSpawn = false\n"
			"screen.IgnoreGuiInset = true\n"
			"service.AutoSelectGuiEnabled = false\n"
			"service.SelectedObject = screen\n" +
			(language == Language::Luau
				 ? "note(screen.DisplayOrder .. '/' .. tostring(screen.ResetOnSpawn) .. '/' .. "
				   "tostring(screen.IgnoreGuiInset) .. '/' .. tostring(screen.Enabled) .. '/' .. "
				   "tostring(service.AutoSelectGuiEnabled) .. '/' .. service.SelectedObject.Name)\n"
				 : "note(screen.DisplayOrder + '/' + String(screen.ResetOnSpawn) + '/' + "
				   "String(screen.IgnoreGuiInset) + '/' + String(screen.Enabled) + '/' + "
				   "String(service.AutoSelectGuiEnabled) + '/' + service.SelectedObject.Name)\n");

		INFO(source);
		const bool ran = runtime->Run(source.c_str());
		INFO(runtime->LastError());
		REQUIRE(ran);
		CHECK(world.Log() == "7/false/true/true/false/ScreenGui");

		// The panel is under the pointer while the collector is on.
		std::vector<Entity> found;
		REQUIRE(engine::gui::ElementsAt(world.Data, world.PlayerGui, Vector2{50.0f, 50.0f}, found) == 1);

		// **A fresh chunk rather than a second statement in the first**, because
		// each chunk runs on its own sandboxed thread in Luau and shares one
		// global scope in JavaScript - a second `let screen` is a `SyntaxError`
		// before a line of it runs.
		const std::string off =
			language == Language::Luau
				? "local gui = game:GetService('Players').LocalPlayer:FindFirstChild('PlayerGui', true)\n"
				  "gui:FindFirstChildOfClass('ScreenGui').Enabled = false\n"
				: "gui.FindFirstChildOfClass('ScreenGui').Enabled = false\n";

		const bool switched = runtime->Run(off.c_str());
		INFO(runtime->LastError());
		REQUIRE(switched);

		world.Compile();
		CHECK(engine::gui::ElementsAt(world.Data, world.PlayerGui, Vector2{50.0f, 50.0f}, found) == 0);
	}
}

TEST_CASE("a script-authored rich scaled label reaches one styled draw command", "[scripting][guisurface]") {
	// This is the boundary a UI author actually uses: the VM writes the text
	// properties, layout chooses the drawn size, and compile carries one plain
	// string plus style ranges to the renderer. Each stage alone has narrower
	// cases; this one catches a property that is bound but never reaches pixels.
	for (const Language language : LANGUAGES) {
		INFO((language == Language::Luau ? "luau" : "javascript"));

		Interface world("guisurface.rich_scaled_text");
		const Entity label = world.Box("TextLabel", "Status", 20.0f, 20.0f, 120.0f, 32.0f);
		REQUIRE(label != NULL_ENTITY);

		const auto runtime = MakeRuntime(world.Data, language);
		REQUIRE(runtime != nullptr);

		const std::string source =
			language == Language::Luau
				? "local label = game:GetService('Players').LocalPlayer:FindFirstChild('Status', true)\n"
				  "label.Font = Enum.Font.Code\n"
				  "label.RichText = true\n"
				  "label.TextScaled = true\n"
				  "label.TextSize = 48\n"
				  "label.Text = '<font color=\"#80FF20\">fit <b>this label</b></font>'\n"
				: "let label = game.GetService('Players').LocalPlayer.FindFirstChild('Status', true)\n"
				  "label.Font = Enum.Font.Code\n"
				  "label.RichText = true\n"
				  "label.TextScaled = true\n"
				  "label.TextSize = 48\n"
				  "label.Text = '<font color=\"#80FF20\">fit <b>this label</b></font>'\n";

		INFO(source);
		const bool ran = runtime->Run(source.c_str());
		INFO(runtime->LastError());
		REQUIRE(ran);

		world.Compile();

		const engine::gui::Label *authored = world.Data.Get<engine::gui::Label>(label);
		const engine::gui::Resolved *resolved = world.Data.Get<engine::gui::Resolved>(label);
		REQUIRE(authored != nullptr);
		REQUIRE(resolved != nullptr);
		CHECK(authored->Font == engine::gui::FontFace::Code);
		CHECK(authored->Rich);
		CHECK(authored->Scaled);
		CHECK(authored->Size == 48);
		CHECK(resolved->TextSize > 0);
		CHECK(resolved->TextSize < authored->Size);
		CHECK(resolved->TextBounds.X <= resolved->AbsoluteSize.X);
		CHECK(resolved->TextBounds.Y <= resolved->AbsoluteSize.Y);

		const engine::gui::DrawCommand *run = nullptr;
		size_t runs = 0;
		for (const engine::gui::DrawCommand &command : world.List.Commands().Commands) {
			if (command.Source == label && command.Kind == engine::gui::DrawKind::Text) {
				run = &command;
				runs++;
			}
		}

		REQUIRE(run != nullptr);
		CHECK(runs == 1);
		CHECK(run->Text == "fit this label");
		CHECK(run->TextSize == resolved->TextSize);
		CHECK(run->Font == engine::gui::FontFace::Code);
		REQUIRE(run->Spans.size() == 2);
		CHECK(run->Spans[0].Font == engine::gui::FontFace::Code);
		CHECK(run->Spans[1].Font == engine::gui::FontFace::Bold);
	}
}

TEST_CASE(
	"a text box's focus signals fire from a real pointer, in both languages", "[scripting][guisurface]"
) {
	// **The keyboard half of D00117, driven the way the pointer half is.** The
	// pointer goes in, `gui::Router` decides that a press landed on a `TextBox`,
	// and what comes out is `textBox.Focused` in a script - no hand-built event,
	// because a suite that synthesised one would pass against a router that never
	// took focus, which is exactly the bug the pointer half already shipped once.
	//
	// **`GetFocusedTextBox` is asked from inside the handlers**, so what is
	// asserted is that the world and the signals agree: a focus that fired an
	// event and stored nothing would log `Entry?nil` here.
	for (const Language language : LANGUAGES) {
		INFO((language == Language::Luau ? "luau" : "javascript"));

		Interface world("guisurface.focus");
		const Entity box = world.Box("TextBox", "Entry", 0.0f, 0.0f, 100.0f, 100.0f);
		const Entity button = world.Box("TextButton", "Button", 200.0f, 0.0f, 100.0f, 100.0f);
		REQUIRE(box != NULL_ENTITY);
		REQUIRE(button != NULL_ENTITY);

		const auto runtime = MakeRuntime(world.Data, language);
		REQUIRE(runtime != nullptr);

		const std::string connect =
			language == Language::Luau
				? Note(language) +
					  "local UIS = game:GetService('UserInputService')\n"
					  "local box = game:GetService('Players').LocalPlayer:FindFirstChild('Entry', true)\n"
					  "local function who() local it = UIS:GetFocusedTextBox() return it and it.Name or "
					  "'nil' end\n"
					  "box.Focused:Connect(function() note('focused=' .. who() .. ' ') end)\n"
					  "box.FocusLost:Connect(function(entered)\n"
					  "	note('lost=' .. tostring(entered) .. ',' .. who() .. ' ')\n"
					  "end)\n"
				: Note(language) +
					  "let UIS = game.GetService('UserInputService')\n"
					  "let box = game.GetService('Players').LocalPlayer.FindFirstChild('Entry', true)\n"
					  "function who() { let it = UIS.GetFocusedTextBox(); return it ? it.Name : 'nil' }\n"
					  "box.Focused.Connect(function () { note('focused=' + who() + ' ') })\n"
					  "box.FocusLost.Connect(function (entered) {\n"
					  "	note('lost=' + String(entered) + ',' + who() + ' ')\n"
					  "})\n";

		INFO(connect);
		const bool connected = runtime->Run(connect.c_str());
		INFO(runtime->LastError());
		REQUIRE(connected);

		world.Frame(*runtime, 50.0f, 50.0f, false); // arrive over the box
		world.Frame(*runtime, 50.0f, 50.0f, true);	// press: it takes the keyboard
		world.Frame(*runtime, 50.0f, 50.0f, false); // release: it keeps it
		CHECK(engine::gui::FocusedTextBox(world.Data) == box);

		world.Frame(*runtime, 250.0f, 50.0f, false); // move to the button
		world.Frame(*runtime, 250.0f, 50.0f, true);	 // press: it loses the keyboard
		CHECK(engine::gui::FocusedTextBox(world.Data) == NULL_ENTITY);

		// **`enterPressed` is false because a press took the keyboard away**,
		// which is the answer that makes the argument worth passing - the case
		// below is the other one.
		CHECK(world.Log() == "focused=Entry lost=false,nil ");
	}
}

TEST_CASE("typing reaches the box and Return says so, in both languages", "[scripting][guisurface]") {
	// **The rest of D00117, from the script's side.** A press takes the
	// keyboard, characters land in `Label::Text`, and Return releases the box
	// with Roblox's `enterPressed` finally answering something - which is what
	// tells a search field it was submitted rather than abandoned.
	//
	// **The text is read back through the property**, not off the component, so
	// what is asserted is the thing a script sees: one string, in the world,
	// where `gui::Type` put it.
	for (const Language language : LANGUAGES) {
		INFO((language == Language::Luau ? "luau" : "javascript"));

		Interface world("guisurface.typing");
		const Entity box = world.Box("TextBox", "Entry", 0.0f, 0.0f, 100.0f, 100.0f);
		REQUIRE(box != NULL_ENTITY);

		// Off, so the press does not empty the box before anything is typed -
		// the default is on, which is what a search field wants.
		engine::gui::Entry entry;
		entry.ClearTextOnFocus = false;
		world.Data.Set(box, entry);

		const auto runtime = MakeRuntime(world.Data, language);
		REQUIRE(runtime != nullptr);

		const std::string connect =
			language == Language::Luau
				? Note(language) +
					  "local box = game:GetService('Players').LocalPlayer:FindFirstChild('Entry', true)\n"
					  "box.FocusLost:Connect(function(entered)\n"
					  "	note('lost=' .. tostring(entered) .. ',' .. box.Text .. ' ')\n"
					  "end)\n"
				: Note(language) +
					  "let box = game.GetService('Players').LocalPlayer.FindFirstChild('Entry', true)\n"
					  "box.FocusLost.Connect(function (entered) {\n"
					  "	note('lost=' + String(entered) + ',' + box.Text + ' ')\n"
					  "})\n";

		INFO(connect);
		const bool connected = runtime->Run(connect.c_str());
		INFO(runtime->LastError());
		REQUIRE(connected);

		world.Frame(*runtime, 50.0f, 50.0f, false);
		world.Frame(*runtime, 50.0f, 50.0f, true);
		REQUIRE(engine::gui::FocusedTextBox(world.Data) == box);

		// Two frames of characters, because that is how they arrive: a frame's
		// worth at a time, appended at the caret.
		engine::gui::Typing typing;
		typing.Text = "Ad";
		world.Typed(*runtime, typing);

		// Four bytes of `é` and a Backspace over it, so what the box holds is a
		// character count rather than a byte count.
		typing.Text = "\xC3\xA9";
		world.Typed(*runtime, typing);

		typing.Text = {};
		typing.Backspace = true;
		world.Typed(*runtime, typing);
		CHECK(world.Data.Get<engine::gui::Label>(box)->Text == "Ad");

		typing.Backspace = false;
		typing.Text = "a";
		world.Typed(*runtime, typing);

		typing.Text = {};
		typing.Submit = true;
		world.Typed(*runtime, typing);

		CHECK(engine::gui::FocusedTextBox(world.Data) == NULL_ENTITY);
		CHECK(world.Log() == "lost=true,Ada ");
	}
}

TEST_CASE(
	"scripts publish one bounded virtual collection page in both languages", "[scripting][guisurface]"
) {
	for (const Language language : LANGUAGES) {
		INFO((language == Language::Luau ? "luau" : "javascript"));

		Interface world("guisurface.virtual_page");
		const Entity scrolling = world.Make("ScrollingFrame", "List", world.Screen);
		const Entity collection = world.Make("UIVirtualCollection", "Rows", scrolling);
		REQUIRE(collection != NULL_ENTITY);

		const auto runtime = MakeRuntime(world.Data, language);
		REQUIRE(runtime != nullptr);

		const std::string source =
			language == Language::Luau
				? "local rows = game:GetService('Players').LocalPlayer:FindFirstChild('Rows', true)\n"
				  "rows.ItemCount = 100\n"
				  "rows:SetVirtualPage(40, 800, {{Key = 'ada', Extent = 25, Fields = {Name = 'Ada', Score = "
				  "7}}}, 9)\n"
				: "let rows = game.GetService('Players').LocalPlayer.FindFirstChild('Rows', true)\n"
				  "rows.ItemCount = 100\n"
				  "rows.SetVirtualPage(40, 800, [{Key: 'ada', Extent: 25, Fields: {Name: 'Ada', Score: 7}}], "
				  "9)\n";

		INFO(source);
		const bool ran = runtime->Run(source.c_str());
		INFO(runtime->LastError());
		REQUIRE(ran);

		const engine::gui::VirtualCollection *published =
			world.Data.Get<engine::gui::VirtualCollection>(collection);
		REQUIRE(published != nullptr);
		CHECK(published->Revision == 9);
		CHECK(published->Page.First == 40);
		CHECK(published->Page.ExtentBefore == 800.0f);
		REQUIRE(published->Page.Records.size() == 1);
		CHECK(published->Page.Records.front().Key == "ada");
		CHECK(published->Page.Records.front().MeasuredExtent == 25.0f);
		const engine::ecs::AttributeValue *score =
			engine::gui::FindVirtualField(published->Page.Records.front(), "Score");
		REQUIRE(score != nullptr);
		CHECK(score->Type == engine::ecs::PropertyType::Double);
		CHECK(score->Double == 7.0);

		// A rejected source must leave the last complete page intact. A provider
		// that races a bad page with a good one should keep drawing the good page.
		const std::string invalid =
			language == Language::Luau
				? "local rows = game:GetService('Players').LocalPlayer:FindFirstChild('Rows', true)\n"
				  "rows:SetVirtualPage(101, 0, {}, 10)\n"
				: "rows.SetVirtualPage(101, 0, [], 10)\n";
		CHECK_FALSE(runtime->Run(invalid.c_str()));
		CHECK(published->Revision == 9);
		CHECK(published->Page.First == 40);
		CHECK(published->Page.Records.front().Key == "ada");
	}
}

TEST_CASE("virtual page getters cannot invalidate or overwrite collections", "[scripting][guisurface]") {
	Interface world("guisurface.virtual_page_getters");
	const Entity scrolling = world.Make("ScrollingFrame", "List", world.Screen);
	const Entity rows = world.Make("UIVirtualCollection", "Rows", scrolling);
	const Entity other = world.Make("UIVirtualCollection", "Other", scrolling);
	const auto runtime = MakeRuntime(world.Data, Language::JavaScript);
	REQUIRE(runtime != nullptr);

	SECTION("a getter destroys the target") {
		const bool ran = runtime->Run(R"(
			const rows = game.GetService('Players').LocalPlayer.FindFirstChild('Rows', true);
			rows.ItemCount = 100;
			const record = {Fields: {Name: 'Ada'}};
			Object.defineProperty(record, 'Key', {enumerable: true, get() {
				rows.Destroy();
				return 'ada';
			}});
			rows.SetVirtualPage(0, 0, [record], 9);
		)");
		CHECK_FALSE(ran);
		CHECK_FALSE(world.Data.Alive(rows));
		const auto *survivor = world.Data.Get<engine::gui::VirtualCollection>(other);
		REQUIRE(survivor != nullptr);
		CHECK(survivor->Revision == 0);
		CHECK(survivor->Page.Records.empty());
	}

	SECTION("a getter changes the target") {
		const bool ran = runtime->Run(R"(
			const rows = game.GetService('Players').LocalPlayer.FindFirstChild('Rows', true);
			rows.ItemCount = 100;
			const record = {Fields: {Name: 'Ada'}};
			Object.defineProperty(record, 'Key', {enumerable: true, get() {
				rows.ItemCount = 101;
				return 'ada';
			}});
			rows.SetVirtualPage(0, 0, [record], 9);
		)");
		const auto *published = world.Data.Get<engine::gui::VirtualCollection>(rows);
		REQUIRE(published != nullptr);
		CHECK(published->ItemCount == 101);
		if (ran) {
			CHECK(published->Revision == 9);
		}
	}

	SECTION("a getter fails while decoding") {
		const bool ran = runtime->Run(R"(
			const rows = game.GetService('Players').LocalPlayer.FindFirstChild('Rows', true);
			rows.ItemCount = 100;
			const record = {Fields: {Name: 'Ada'}};
			Object.defineProperty(record, 'Key', {enumerable: true, get() {
				throw Error('source failed');
			}});
			rows.SetVirtualPage(0, 0, [record], 9);
		)");
		CHECK_FALSE(ran);
		const auto *unchanged = world.Data.Get<engine::gui::VirtualCollection>(rows);
		REQUIRE(unchanged != nullptr);
		CHECK(unchanged->ItemCount == 100);
		CHECK(unchanged->Revision == 0);
		CHECK(unchanged->Page.Records.empty());
	}
}

TEST_CASE("the host menu opening and closing fires MenuIsOpen's signal", "[scripting][guisurface]") {
	for (const Language language : LANGUAGES) {
		Interface world("guisurface.menu_is_open");
		const auto runtime = MakeRuntime(world.Data, language);
		REQUIRE(runtime != nullptr);

		const std::string source =
			Note(language) + (language == Language::Luau
								  ? "local service = game:GetService('GuiService')\n"
									"service:GetPropertyChangedSignal('MenuIsOpen'):Connect(function()\n"
									"	note(tostring(service.MenuIsOpen) .. ';')\n"
									"end)\n"
								  : "let service = game.GetService('GuiService')\n"
									"service.GetPropertyChangedSignal('MenuIsOpen').Connect(() => {\n"
									"	note(String(service.MenuIsOpen) + ';')\n"
									"})\n");
		INFO(source);
		REQUIRE(runtime->Run(source.c_str()));

		CHECK(engine::gui::SetMenuOpen(world.Data, true));
		CHECK_FALSE(engine::gui::SetMenuOpen(world.Data, true));
		world.Data.FlushSignals();
		REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
		CHECK(world.Log() == "true;");

		CHECK(engine::gui::SetMenuOpen(world.Data, false));
		world.Data.FlushSignals();
		REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
		CHECK(world.Log() == "true;false;");
	}
}

TEST_CASE(
	"a script hears the size a layout gives an element, the first one included", "[gui][scripting][layout]"
) {
	for (const Language language : LANGUAGES) {
		INFO((language == Language::Luau ? "luau" : "javascript"));

		Interface world("guisurface.size_signal");
		const Entity frame = world.Box("Frame", "Sized", 0.0f, 0.0f, 120.0f, 32.0f);
		REQUIRE(frame != NULL_ENTITY);
		const auto runtime = MakeRuntime(world.Data, language);
		const bool ran = runtime->Run(
			language == Language::Luau
				? "local frame = game:GetService('Players').LocalPlayer:FindFirstChild('Sized', true)\n"
				  "frame:GetPropertyChangedSignal('AbsoluteSize'):Connect(function()\n"
				  "  frame:SetAttribute('Heard', frame.AbsoluteSize.X)\n"
				  "end)\n"
				: "const frame = game.GetService('Players').LocalPlayer.FindFirstChild('Sized', true);\n"
				  "frame.GetPropertyChangedSignal('AbsoluteSize').Connect(() => {\n"
				  "  frame.SetAttribute('Heard', frame.AbsoluteSize.X);\n"
				  "});\n"
		);
		INFO(runtime->LastError());
		REQUIRE(ran);

		const auto heard = [&] {
			// A host lays out after the barrier, and the next tick starts clean.
			world.Compile();
			world.Data.ClearChanges();
			world.Data.FlushSignals();
			REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
			engine::ecs::AttributeValue value;
			return engine::ecs::GetAttribute(world.Data, frame, Name("Heard"), value) ? value.Double : -1.0;
		};
		CHECK(heard() == 120.0);
		world.Data.GetMutable<engine::gui::Element>(frame)->Size = UDim2{0.0f, 200.0f, 0.0f, 32.0f};
		CHECK(heard() == 200.0);
	}
}
