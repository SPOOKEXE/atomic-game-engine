// `InputActionService` through both script languages.
//
// `engine.inputactions.*` holds the evaluator's rules. What is here is what a
// script sees: that the signals really fire, with the same words in the same
// order in both languages, and what is left when a runtime ends.

#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/scene/Localization.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.scripthost.inputactions")

using namespace engine;
using scene::KeyCode;
using script::Language;

namespace {
	constexpr Language LANGUAGES[] = {Language::Luau, Language::JavaScript};

	constexpr std::string_view LUAU_START = R"(
		local Actions = game:GetService("InputActionService")
		local log = ""
		local sheet = Instance.new("Folder")
		sheet.Parent = workspace
		local function say(text) log = log .. text .. ";" sheet.Name = log end
		local function refused(what, ...)
			local ok, message = pcall(what, ...)
			assert(not ok)
			return tostring(message)
		end
	)";
	constexpr std::string_view JS_START = R"(
		const Actions = game.GetService("InputActionService")
		let log = ""
		const sheet = Instance.new("Folder")
		sheet.Parent = workspace
		const say = (text) => { log += text + ";"; sheet.Name = log }
		const refused = (what) => {
			try { what() } catch (error) { return String(error) }
			throw new Error("was not refused")
		}
	)";

	struct Bench {
		ecs::Store World{"input-action-service"};
		ecs::Scheduler Systems;
		std::unique_ptr<script::Runtime> Scripts;
		Language Which;

		explicit Bench(Language language, bool client = true) : Which(language) {
			gui::RegisterGuiClasses();
			script::RegisterScriptComponents();
			inputactions::RegisterInputActionClasses();
			(void)scene::InstallServices(World);
			World.SetResource(scene::InputState{});
			World.SetResource(scene::ControllerState{});
			World.SetResource(scene::TouchState{});
			if (client) inputactions::InstallInputActions(World, Systems);
			script::RuntimeLimits limits;
			limits.Role.Server = !client;
			limits.Role.Client = client;
			Scripts = script::MakeRuntime(World, language, limits);
			REQUIRE(Scripts != nullptr);
		}

		void Run(std::string_view luau, std::string_view javascript) {
			const std::string source = Which == Language::Luau ? std::string(LUAU_START) + std::string(luau)
															   : "(() => {" + std::string(JS_START) +
																	 std::string(javascript) + "})()";
			const bool ran = Scripts->Run(source);
			INFO(Scripts->LastError());
			REQUIRE(ran);
		}

		void Key(KeyCode key, bool down) {
			World.ResourceMutable<scene::InputState>()->Down.Set(key, down);
		}

		void Beat(int ticks = 1) {
			for (int tick = 0; tick < ticks; tick++) {
				Systems.Tick(World, 1.0f / 60.0f);
				if (Scripts == nullptr) continue;
				const bool beat = Scripts->Heartbeat(1.0f / 60.0f);
				INFO(Scripts->LastError());
				CHECK(beat);
			}
		}

		void Tap(KeyCode key) {
			Key(key, true);
			Beat();
			Key(key, false);
			Beat();
		}

		// What the script said since the last call.
		std::string Said() {
			std::string log;
			World.EachChild(scene::WorkspaceOf(World), [&](ecs::Entity child) {
				const std::string name(World.InstanceNameOf(child).Text());
				if (name.ends_with(';')) log = name;
			});
			const std::string fresh = log.substr(std::min(Read, log.size()));
			Read = log.size();
			return fresh;
		}

		size_t Read = 0;
	};
}

TEST_CASE("an action made by a script is read and heard in both languages", "[scripting][inputactions]") {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Bench bench(language);
		bench.Run(
			R"(
			Actions:CreateAction({ name = "Dash", displayName = "Dash", bindings = { "keyboard/e" } })
			Actions:CreateAction({ name = "Steer", type = "Vector2", bindings = {
				{ id = "Keys", up = "keyboard/t", down = "keyboard/g", left = "keyboard/f", right = "keyboard/h" },
			} })
			-- Known at once, and neutral until the next tick.
			assert(Actions:GetActionValue("Dash") == false)
			assert(Actions:GetActionValue("Steer") == Vector2.new(0, 0))
			for _, name in { "Started", "Performed", "Completed", "Cancelled" } do
				Actions:GetActionSignal("Dash", name):Connect(function(value, player)
					say(name .. " " .. tostring(value) .. " " .. player)
				end)
			end
			Actions.ActionPerformed:Connect(function(action, value, player) say("any " .. action) end)
			Actions:GetActionSignal("Steer", "Changed"):Connect(function(value)
				say("steer " .. value.X .. " " .. value.Y)
				assert(Actions:GetActionValue("Steer") == value)
			end)
			Actions:GetActionSignal("Dash", "Performed"):Connect(function()
				local state = Actions:GetActionState("Dash")
				say(state.Phase .. " " .. state.Control .. " " .. state.Performed)
				assert(Actions:IsActionActive("Dash"))
			end)
		)",
			R"(
			Actions.CreateAction({ name: "Dash", displayName: "Dash", bindings: ["keyboard/e"] })
			Actions.CreateAction({ name: "Steer", type: "Vector2", bindings: [
				{ id: "Keys", up: "keyboard/t", down: "keyboard/g", left: "keyboard/f", right: "keyboard/h" },
			] })
			const must = (ok) => { if (!ok) throw new Error("expected") }
			must(Actions.GetActionValue("Dash") === false)
			must(Actions.GetActionValue("Steer").X === 0)
			for (const name of ["Started", "Performed", "Completed", "Cancelled"]) {
				Actions.GetActionSignal("Dash", name).Connect((value, player) => {
					say(name + " " + String(value) + " " + player)
				})
			}
			Actions.ActionPerformed.Connect((action, value, player) => { say("any " + action) })
			Actions.GetActionSignal("Steer", "Changed").Connect((value) => {
				say("steer " + value.X + " " + value.Y)
				must(Actions.GetActionValue("Steer").Y === value.Y)
			})
			Actions.GetActionSignal("Dash", "Performed").Connect(() => {
				const state = Actions.GetActionState("Dash")
				say(state.Phase + " " + state.Control + " " + state.Performed)
				must(Actions.IsActionActive("Dash"))
			})
		)"
		);
		bench.Beat();
		CHECK(bench.Said().empty());
		bench.Key(KeyCode::E, true);
		bench.Beat();
		CHECK(bench.Said() == "Started true 1;any Dash;Performed true 1;Performed keyboard/e 1;");
		bench.Key(KeyCode::E, false);
		bench.Beat();
		CHECK(bench.Said() == "Completed false 1;");
		bench.Key(KeyCode::T, true);
		bench.Beat();
		CHECK(bench.Said() == "any Steer;steer 0 1;");
		// Nothing moved, so nothing is said.
		bench.Beat(3);
		CHECK(bench.Said().empty());
	}
}

TEST_CASE("a pushed context takes its keys until its owner is destroyed", "[scripting][inputactions]") {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Bench bench(language);
		bench.Run(
			R"(
			Actions:AddMap({
				contexts = { { name = "Menu", priority = 100, active = false } },
				actions = { { name = "Confirm", contexts = { "Menu" }, bindings = { "keyboard/e" } } },
			})
			Actions:CreateAction({ name = "Use", bindings = { "keyboard/e" } })
			Actions.ActionPerformed:Connect(say)
			local menu = Instance.new("Folder")
			menu.Name = "MenuOwner"
			menu.Parent = workspace
			local token = Actions:PushContext("Menu", nil, menu)
			assert(Actions:PopContext(Actions:PushContext("Menu")))
			assert(not Actions:PopContext(12345))
			assert(token > 0)
		)",
			R"(
			Actions.AddMap({
				contexts: [{ name: "Menu", priority: 100, active: false }],
				actions: [{ name: "Confirm", contexts: ["Menu"], bindings: ["keyboard/e"] }],
			})
			Actions.CreateAction({ name: "Use", bindings: ["keyboard/e"] })
			Actions.ActionPerformed.Connect((action) => say(action))
			const menu = Instance.new("Folder")
			menu.Name = "MenuOwner"
			menu.Parent = workspace
			const token = Actions.PushContext("Menu", null, menu)
			if (!Actions.PopContext(Actions.PushContext("Menu"))) throw new Error("not popped")
			if (Actions.PopContext(12345)) throw new Error("popped nothing")
		)"
		);
		bench.Beat();
		bench.Tap(KeyCode::E);
		CHECK(bench.Said() == "Confirm;");
		// Held across the change, so it must be let go before it means the other thing.
		bench.Key(KeyCode::E, true);
		bench.Beat();
		CHECK(bench.Said() == "Confirm;");
		const ecs::Entity owner = bench.World.FindFirstChild(scene::WorkspaceOf(bench.World), "MenuOwner");
		REQUIRE(owner != ecs::NULL_ENTITY);
		bench.World.DestroyInstance(owner);
		bench.Beat(2);
		CHECK(bench.Said().empty());
		bench.Key(KeyCode::E, false);
		bench.Beat();
		bench.Tap(KeyCode::E);
		CHECK(bench.Said() == "Use;");
	}
}

TEST_CASE("a person rebinds an action, with a conflict and a cancel", "[scripting][inputactions]") {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Bench bench(language);
		bench.Run(
			R"(
			Actions:CreateAction({ name = "Dash", bindings = { { id = "Key", control = "keyboard/e" } } })
			Actions:CreateAction({ name = "Use", bindings = { { id = "Key", control = "keyboard/f" } } })
			local function shown() return tostring(Actions:GetBindingDisplay("Dash", "KeyboardMouse"))
				.. "/" .. tostring(Actions:GetBindingDisplay("Use", "KeyboardMouse")) end
			Actions.ActionPerformed:Connect(function(action) say("did " .. action) end)
			Actions.BindingsChanged:Connect(function() say("bindings " .. shown()) end)
			Actions.RebindChanged:Connect(function(rebind, player)
				say(rebind.State .. " " .. rebind.Action .. " " .. player)
				if rebind.State == "Conflicted" then
					say("with " .. rebind.Conflicts[1].Action)
					assert(Actions:ResolveRebind("Swap"))
				elseif rebind.State == "Committed" and rebind.Control == "keyboard/k" then
					Actions:BeginRebind("Dash", { Binding = "Key", Timeout = 5 })
				elseif rebind.State == "Committed" then
					Actions:BeginRebind("Dash", { Binding = "Key" })
				elseif rebind.State == "Cancelled" then
					Actions:ResetBindings()
				end
			end)
			Actions:BeginRebind("Dash", { Binding = "Key" })
		)",
			R"(
			Actions.CreateAction({ name: "Dash", bindings: [{ id: "Key", control: "keyboard/e" }] })
			Actions.CreateAction({ name: "Use", bindings: [{ id: "Key", control: "keyboard/f" }] })
			const shown = () => Actions.GetBindingDisplay("Dash", "KeyboardMouse")
				+ "/" + Actions.GetBindingDisplay("Use", "KeyboardMouse")
			Actions.ActionPerformed.Connect((action) => say("did " + action))
			Actions.BindingsChanged.Connect(() => say("bindings " + shown()))
			Actions.RebindChanged.Connect((rebind, player) => {
				say(rebind.State + " " + rebind.Action + " " + player)
				if (rebind.State === "Conflicted") {
					say("with " + rebind.Conflicts[0].Action)
					Actions.ResolveRebind("Swap")
				} else if (rebind.State === "Committed" && rebind.Control === "keyboard/k") {
					Actions.BeginRebind("Dash", { Binding: "Key", Timeout: 5 })
				} else if (rebind.State === "Committed") {
					Actions.BeginRebind("Dash", { Binding: "Key" })
				} else if (rebind.State === "Cancelled") {
					Actions.ResetBindings()
				}
			})
			Actions.BeginRebind("Dash", { Binding: "Key" })
		)"
		);
		bench.Beat(2);
		(void)bench.Said();
		// The press that answers performs nothing.
		bench.Tap(KeyCode::K);
		bench.Beat(2);
		CHECK(bench.Said() == "bindings K/F;Committed Dash 1;Capturing Dash 1;");
		bench.Tap(KeyCode::F);
		bench.Beat(3);
		CHECK(bench.Said() == "Conflicted Dash 1;with Use;bindings F/K;Committed Dash 1;Capturing Dash 1;");
		bench.Tap(KeyCode::Escape);
		bench.Beat(3);
		CHECK(bench.Said() == "Cancelled Dash 1;bindings E/F;");
		bench.Tap(KeyCode::E);
		CHECK(bench.Said() == "did Dash;");
	}
}

TEST_CASE("on-screen controls drive an action, and end with their runtime", "[scripting][inputactions]") {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Bench bench(language);
		bench.Run(
			R"(
			local pad = Actions:OpenControls("TouchControls", "Main", { Thumbstick = "Vector2", Jump = "Boolean" })
			Actions:CreateAction({ name = "Dash", bindings = { "keyboard/e" } })
			Actions:GetActionSignal("Jump", "Performed"):Connect(function() say("jump") end)
			Actions:GetActionSignal("Move", "Completed"):Connect(function() say("stopped") end)
			Actions:GetActionSignal("Jump", "Cancelled"):Connect(function() say("lost") end)
			Actions:SetControl(pad, "Thumbstick", Vector2.new(0.5, 0.5))
			Actions:SetControl(pad, "Jump", true)
			assert(string.find(refused(function() Actions:SetControl(pad, "Jump", 1) end), "type it was opened with"))
			assert(string.find(refused(function() Actions:SetControl(pad, "Nope", 1) end), "Nope"))
			assert(string.find(refused(function() Actions:SetControl(1, "Jump", true) end), "device"))
			local ticks = 0
			game:GetService("RunService").Heartbeat:Connect(function()
				ticks += 1
				if ticks == 3 then Actions:SetControl(pad, "Thumbstick", Vector2.new(0, 0)) end
				if ticks == 5 then Actions:ReleaseControls(pad) end
				if ticks == 7 then Actions:SetControl(pad, "Thumbstick", Vector2.new(1, 0)) end
			end)
		)",
			R"(
			const pad = Actions.OpenControls("TouchControls", "Main", { Thumbstick: "Vector2", Jump: "Boolean" })
			Actions.CreateAction({ name: "Dash", bindings: ["keyboard/e"] })
			Actions.GetActionSignal("Jump", "Performed").Connect(() => say("jump"))
			Actions.GetActionSignal("Move", "Completed").Connect(() => say("stopped"))
			Actions.GetActionSignal("Jump", "Cancelled").Connect(() => say("lost"))
			Actions.SetControl(pad, "Thumbstick", Vector2.new(0.5, 0.5))
			Actions.SetControl(pad, "Jump", true)
			const must = (ok) => { if (!ok) throw new Error("expected") }
			must(refused(() => Actions.SetControl(pad, "Jump", 1)).includes("type it was opened with"))
			must(refused(() => Actions.SetControl(pad, "Nope", 1)).includes("Nope"))
			must(refused(() => Actions.SetControl(1, "Jump", true)).includes("device"))
			let ticks = 0
			game.GetService("RunService").Heartbeat.Connect(() => {
				ticks += 1
				if (ticks === 3) Actions.SetControl(pad, "Thumbstick", Vector2.new(0, 0))
				if (ticks === 5) Actions.ReleaseControls(pad)
				if (ticks === 7) Actions.SetControl(pad, "Thumbstick", Vector2.new(1, 0))
			})
		)"
		);
		inputactions::InputActions &actions = *inputactions::ActionsOf(bench.World);
		const auto move = [&] { return actions.ReadTick(0, core::Name("Move")).Value.AsVector2(); };
		bench.Beat(2);
		CHECK(move() == core::Vector2{0.5f, 0.5f});
		bench.Beat(6);
		CHECK(bench.Said() == "jump;stopped;lost;");
		bench.Beat(2);
		CHECK(move() == core::Vector2{1.0f, 0.0f});
		REQUIRE(actions.Map().FindAction("Dash") != nullptr);

		// Nothing a runtime made is left holding a control once it has gone.
		bench.Scripts.reset();
		bench.Beat(2);
		CHECK(move() == core::Vector2{});
		CHECK(actions.Map().FindAction("Dash") == nullptr);
		for (const inputactions::DeviceRecord &device : actions.Devices().All())
			CHECK_FALSE((device.Connected && device.Kind == inputactions::DeviceKind::Virtual));
	}
}

TEST_CASE("a script runs a pad's motors, and its end stops them", "[scripting][inputactions]") {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Bench bench(language);
		inputactions::DeviceRegistry adapter;
		inputactions::DeviceRecord pad;
		pad.Kind = inputactions::DeviceKind::Gamepad;
		pad.DisplayName = "Pad";
		pad.Capabilities = static_cast<uint16_t>(inputactions::DeviceCapability::Rumble);
		(void)adapter.ConnectAt(inputactions::FIRST_PAD_DEVICE, pad);
		auto &row = bench.World.ResourceMutable<scene::ControllerState>()->Slots[0];
		row.Connected = row.Mapped = true;
		const auto beat = [&] {
			inputactions::HardwareInput hardware;
			hardware.Sources[0].Devices = &adapter;
			inputactions::FeedInputActions(bench.World, hardware);
			bench.Beat();
		};
		beat();
		bench.Run(
			R"(
			local function names(word, what) local said = refused(what) assert(string.find(said, word, 1, true), said) end
			names("Low", function() Actions:PlayRumble({ Low = 2, Seconds = 1 }) end)
			names("Seconds", function() Actions:PlayRumble({ Low = 1 }) end)
			names("Seconds", function() Actions:PlayRumble({ Low = 1, Seconds = 6 }) end)
			names("Strength", function() Actions:PlayRumble({ Strength = 1, Seconds = 1 }) end)
			names("gone", function() Actions:PlayRumble({ Low = 1, Seconds = 1, Device = 12345 }) end)
			local pad
			for _, device in Actions:GetDevices() do if device.Rumble then pad = device end end
			assert(pad.Kind == "Gamepad" and not pad.TriggerRumble)
			assert(Actions:PlayRumble({ Low = 1, Seconds = 1 }) == nil)
			local light = Actions:PlayRumble({ High = 0.5, Seconds = 1, Device = pad.Id })
			Actions:PlayRumble({ Low = 0.75, Seconds = 1, Device = pad.Id })
			Actions:StopRumble(light)
			say("played")
		)",
			R"(
			const names = (word, what) => { const said = refused(what); if (!said.includes(word)) throw new Error(said) }
			const must = (ok) => { if (!ok) throw new Error("expected") }
			names("Low", () => Actions.PlayRumble({ Low: 2, Seconds: 1 }))
			names("Seconds", () => Actions.PlayRumble({ Low: 1 }))
			names("Seconds", () => Actions.PlayRumble({ Low: 1, Seconds: 6 }))
			names("Strength", () => Actions.PlayRumble({ Strength: 1, Seconds: 1 }))
			names("gone", () => Actions.PlayRumble({ Low: 1, Seconds: 1, Device: 12345 }))
			const pad = Actions.GetDevices().find((device) => device.Rumble)
			must(pad.Kind === "Gamepad" && !pad.TriggerRumble)
			must(Actions.PlayRumble({ Low: 1, Seconds: 1 }) == null)
			const light = Actions.PlayRumble({ High: 0.5, Seconds: 1, Device: pad.Id })
			Actions.PlayRumble({ Low: 0.75, Seconds: 1, Device: pad.Id })
			Actions.StopRumble(light)
			say("played")
		)"
		);
		CHECK(bench.Said() == "played;");
		const auto levels = [&] { return inputactions::ActionsOf(bench.World)->Rumble().Pads[0]; };
		CHECK(levels() == inputactions::RumbleLevels{0.75f});
		bench.Scripts.reset();
		beat();
		CHECK_FALSE(levels().Any());
	}
}

TEST_CASE("a script keeps bindings and settings for one model of pad", "[scripting][inputactions]") {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Bench bench(language);
		inputactions::DeviceRegistry adapter;
		inputactions::DeviceRecord pad;
		pad.Kind = inputactions::DeviceKind::Gamepad;
		pad.DisplayName = "Pad";
		pad.Vendor = 0x045e;
		pad.Product = 0x0b13;
		(void)adapter.ConnectAt(inputactions::FIRST_PAD_DEVICE, pad);
		auto &row = bench.World.ResourceMutable<scene::ControllerState>()->Slots[0];
		row.Connected = row.Mapped = true;
		inputactions::HardwareInput hardware;
		hardware.Sources[0].Devices = &adapter;
		inputactions::FeedInputActions(bench.World, hardware);
		bench.Beat();
		bench.Run(
			R"(
			local function names(word, what) local said = refused(what) assert(string.find(said, word, 1, true), said) end
			local model
			for _, device in Actions:GetDevices() do
				if device.Kind == "Gamepad" then model = device.Model else assert(device.Model == "") end
			end
			assert(model == "045e:0b13")
			local spare = "054c:0ce6"
			Actions:CreateAction({ name = "Use", bindings = {
				{ id = "Pad", scheme = "Gamepad", control = "gamepad/button/west" },
				{ id = "Key", scheme = "KeyboardMouse", control = "keyboard/e" } } })
			local function use(of) return Actions:GetBindings("Use", nil, of)[1] end
			Actions:SetBinding("Use", "Pad", { Controls = { "gamepad/button/north" }, Model = model })
			-- The one pad there is counts at once.
			assert(use().Controls[1] == "gamepad/button/north" and use().Changed)
			assert(use("").Controls[1] == "gamepad/button/west" and not use("").Changed)
			assert(use(spare).Controls[1] == "gamepad/button/west")
			names("pad", function() Actions:SetBinding("Use", "Key", { Controls = { "keyboard/q" }, Model = model }) end)
			names("Model", function() Actions:SetBinding("Use", "Pad", { Controls = {}, Model = "Pad!" }) end)
			names("not one of a pad", function() Actions:BeginRebind("Use", { Binding = "Key", Model = model }) end)
			Actions:BeginRebind("Use", { Binding = "Pad", Model = model })
			assert(Actions:GetRebind().Model == model and Actions:CancelRebind())

			Actions:SetAccessibility({ StickDeadzone = 0.2, RumbleStrength = 0.5 })
			Actions:SetAccessibility({ Model = model, StickDeadzone = 5, SwapSticks = true })
			local own = Actions:GetAccessibility(nil, model)
			assert(own.SwapSticks and own.StickDeadzone > 0.89 and own.RumbleStrength == 0.5)
			assert(not Actions:GetAccessibility().SwapSticks)
			names("HoldScale", function() Actions:SetAccessibility({ Model = model, HoldScale = 2 }) end)
			names("Reset", function() Actions:SetAccessibility({ Model = model, Reset = { "HoldScale" } }) end)
			Actions:SetAccessibility({ Model = model, Reset = { "SwapSticks", "StickDeadzone" } })
			assert(not Actions:GetAccessibility(nil, model).SwapSticks)

			Actions:ResetBindings("Use", nil, nil, "")
			assert(use().Changed)
			Actions:ResetBindings("Use", "Pad", nil, model)
			assert(not use().Changed)
			Actions:SetBinding("Use", "Pad", { Controls = { "gamepad/button/north" }, Model = spare })
			Actions:ResetBindings()
			assert(not use(spare).Changed)
			say("done")
		)",
			R"(
			const names = (word, what) => { const said = refused(what); if (!said.includes(word)) throw new Error(said) }
			const must = (ok, what) => { if (!ok) throw new Error(what) }
			const model = Actions.GetDevices().find((device) => device.Kind === "Gamepad").Model
			must(model === "045e:0b13", model)
			const spare = "054c:0ce6"
			Actions.CreateAction({ name: "Use", bindings: [
				{ id: "Pad", scheme: "Gamepad", control: "gamepad/button/west" },
				{ id: "Key", scheme: "KeyboardMouse", control: "keyboard/e" }] })
			const use = (of) => Actions.GetBindings("Use", null, of)[0]
			Actions.SetBinding("Use", "Pad", { Controls: ["gamepad/button/north"], Model: model })
			must(use().Controls[0] === "gamepad/button/north" && use().Changed, "own")
			must(use("").Controls[0] === "gamepad/button/west" && !use("").Changed, "every")
			must(use(spare).Controls[0] === "gamepad/button/west", "spare")
			names("pad", () => Actions.SetBinding("Use", "Key", { Controls: ["keyboard/q"], Model: model }))
			names("Model", () => Actions.SetBinding("Use", "Pad", { Controls: [], Model: "Pad!" }))
			names("not one of a pad", () => Actions.BeginRebind("Use", { Binding: "Key", Model: model }))
			Actions.BeginRebind("Use", { Binding: "Pad", Model: model })
			must(Actions.GetRebind().Model === model && Actions.CancelRebind(), "rebind")

			Actions.SetAccessibility({ StickDeadzone: 0.2, RumbleStrength: 0.5 })
			Actions.SetAccessibility({ Model: model, StickDeadzone: 5, SwapSticks: true })
			const own = Actions.GetAccessibility(null, model)
			must(own.SwapSticks && own.StickDeadzone > 0.89 && own.RumbleStrength === 0.5, "settings")
			must(!Actions.GetAccessibility().SwapSticks, "general")
			names("HoldScale", () => Actions.SetAccessibility({ Model: model, HoldScale: 2 }))
			names("Reset", () => Actions.SetAccessibility({ Model: model, Reset: ["HoldScale"] }))
			Actions.SetAccessibility({ Model: model, Reset: ["SwapSticks", "StickDeadzone"] })
			must(!Actions.GetAccessibility(null, model).SwapSticks, "reset")

			Actions.ResetBindings("Use", null, null, "")
			must(use().Changed, "kept")
			Actions.ResetBindings("Use", "Pad", null, model)
			must(!use().Changed, "gone")
			Actions.SetBinding("Use", "Pad", { Controls: ["gamepad/button/north"], Model: spare })
			Actions.ResetBindings()
			must(!use(spare).Changed, "all")
			say("done")
		)"
		);
		CHECK(bench.Said() == "done;");
	}
}

TEST_CASE("a script reads actions in the viewer's language", "[scripting][inputactions]") {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Bench bench(language);
		REQUIRE(scene::InstallLocalizationViewer(bench.World, "en"));
		bench.Run(
			R"(
			local service = game:GetService("LocalizationService")
			local words = Instance.new("LocalizationTable")
			words.Parent = service
			words:SetEntry({ Source = "Use it", Values = { de = "Benutzen" } })
			words:SetEntry({ Source = "E", Values = { de = "Taste E" } })
			Actions:CreateAction({ name = "Use", displayName = "Use it", category = "Hands", bindings = {
				{ control = "keyboard/e" } } })
			local function read()
				for _, action in Actions:GetActions() do
					if action.Name == "Use" then say(action.DisplayName .. "/" .. action.Category) end
				end
				say(Actions:GetBindingDisplay("Use") .. "/" .. Actions:GetBindings("Use")[1].Display)
			end
			read()
			Actions.BindingsChanged:Connect(function() say("changed") read() end)
		)",
			R"(
			const service = game.GetService("LocalizationService")
			const words = Instance.new("LocalizationTable")
			words.Parent = service
			words.SetEntry({ Source: "Use it", Values: { de: "Benutzen" } })
			words.SetEntry({ Source: "E", Values: { de: "Taste E" } })
			Actions.CreateAction({ name: "Use", displayName: "Use it", category: "Hands", bindings: [
				{ control: "keyboard/e" }] })
			const read = () => {
				for (const action of Actions.GetActions())
					if (action.Name === "Use") say(action.DisplayName + "/" + action.Category)
				say(Actions.GetBindingDisplay("Use") + "/" + Actions.GetBindings("Use")[0].Display)
			}
			read()
			Actions.BindingsChanged.Connect(() => { say("changed"); read() })
		)"
		);
		CHECK(bench.Said() == "Use it/Hands;E/E;");
		// The action that was just made is one change. After that it is quiet.
		bench.Beat(3);
		(void)bench.Said();
		bench.Beat(3);
		CHECK(bench.Said().empty());
		REQUIRE(scene::SetViewerLocale(bench.World, "de"));
		bench.Beat(3);
		CHECK(bench.Said() == "changed;Benutzen/Hands;Taste E/Taste E;");
	}
}

TEST_CASE("the service says what is wrong with a call", "[scripting][inputactions]") {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Bench bench(language);
		bench.Run(
			R"(
			local function names(word, what) local said = refused(what) assert(string.find(said, word, 1, true), said) end
			names("Nope", function() Actions:GetActionValue("Nope") end)
			names("local player", function() Actions:GetActionValue("Move", 4) end)
			names("keyboard/zz", function() Actions:CreateAction({ name = "A", bindings = { "keyboard/zz" } }) end)
			names("Speed", function() Actions:PushContext("Gameplay", { Speed = 1 }) end)
			names("Started", function() Actions:GetActionSignal("Move", "Began") end)
			names("rebound", function() Actions:SetBinding("PointerLook", "Mouse", { Controls = {} }) end)
			names("toggle", function() Actions:SetAccessibility({ Toggles = { "Move" } }) end)
			-- A refused change leaves the map as it was.
			assert(#Actions:GetBindings("Move") > 0)
			assert(not Actions:RemoveAction("Move"))
			local second = Actions:AddLocalPlayer()
			assert(second == 2 and #Actions:GetLocalPlayers() == 2)
			Actions:SetAccessibility({ Player = second, SwapSticks = true, StickyModifiers = true, ChordSeconds = 0.25 })
			assert(Actions:GetAccessibility(second).StickyModifiers and Actions:GetAccessibility(second).ChordSeconds == 0.25)
			assert(not Actions:GetAccessibility().StickyModifiers and Actions:GetAccessibility().ChordSeconds == 0)
			assert(Actions:GetAccessibility(second).SwapSticks and not Actions:GetAccessibility().SwapSticks)
			Actions:RemoveLocalPlayer(second)
			names("always plays", function() Actions:RemoveLocalPlayer(1) end)
			say("done")
		)",
			R"(
			const names = (word, what) => { const said = refused(what); if (!said.includes(word)) throw new Error(said) }
			names("Nope", () => Actions.GetActionValue("Nope"))
			names("local player", () => Actions.GetActionValue("Move", 4))
			names("keyboard/zz", () => Actions.CreateAction({ name: "A", bindings: ["keyboard/zz"] }))
			names("Speed", () => Actions.PushContext("Gameplay", { Speed: 1 }))
			names("Started", () => Actions.GetActionSignal("Move", "Began"))
			names("rebound", () => Actions.SetBinding("PointerLook", "Mouse", { Controls: [] }))
			names("toggle", () => Actions.SetAccessibility({ Toggles: ["Move"] }))
			const must = (ok) => { if (!ok) throw new Error("expected") }
			must(Actions.GetBindings("Move").length > 0)
			must(!Actions.RemoveAction("Move"))
			const second = Actions.AddLocalPlayer()
			must(second === 2 && Actions.GetLocalPlayers().length === 2)
			Actions.SetAccessibility({ Player: second, SwapSticks: true, StickyModifiers: true, ChordSeconds: 0.25 })
			must(Actions.GetAccessibility(second).StickyModifiers && Actions.GetAccessibility(second).ChordSeconds === 0.25)
			must(!Actions.GetAccessibility().StickyModifiers && Actions.GetAccessibility().ChordSeconds === 0)
			must(Actions.GetAccessibility(second).SwapSticks && !Actions.GetAccessibility().SwapSticks)
			Actions.RemoveLocalPlayer(second)
			names("always plays", () => Actions.RemoveLocalPlayer(1))
			say("done")
		)"
		);
		CHECK(bench.Said() == "done;");

		Bench server(language, false);
		server.Run(
			R"(assert(string.find(refused(function() Actions:GetActions() end), "client only")) say("server"))",
			R"(if (!refused(() => Actions.GetActions()).includes("client only")) throw new Error("no"); say("server"))"
		);
		CHECK(server.Said() == "server;");
	}
}
