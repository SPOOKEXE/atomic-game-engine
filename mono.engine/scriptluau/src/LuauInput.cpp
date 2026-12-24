// Everything `UserInputService` and `ContextActionService` need a `lua_State`
// for, and nothing else.
//
// **This file is `JsInput.cpp`'s twin and was inside `InputServices.cpp` until
// v0.18.** That file described both services *and* met the VM on their behalf,
// so a description with no VM in it was compiled against `<lua.h>` and the pump
// was a heading rather than a file. What is here is the two things a language
// genuinely decides: the `InputObject` a handler is handed, and the walk that
// calls handlers at the barrier.
//
// **The report is shared and only the wrapper is here.** `Actions.hpp` holds
// `InputReport` and all four builders - `KeyReport`, `ButtonReport`,
// `MotionReport` and `WheelReport` - because two pumps building a report each is
// two answers to what a frame did. `ActionStack::ClaimingFrom` decides which
// claim a key reaches for the same reason, which is what makes `PumpJsInput` the
// same pump rather than a second one that agrees today.
//
// @tier L9 · shared
// @since v0.18

#include "LuauBindings.hpp"

#include <engine/scene/characters/Device.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/script/ContextButtons.hpp>
#include <engine/script/InputEdges.hpp>

#include <cstddef>
#include <lualib.h>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {

	namespace {
		using scene::InputState;
		using scene::KeyCode;
		using scene::MouseButton;

		// The pump's input state, or null on a world nobody writes input to.
		//
		// **Null is the ordinary case on a server**, not an error: a headless
		// world ticks the same scripts and finds nothing pressed, so this answers
		// "nothing happened" rather than raising.
		//
		// **`ContextOf` and not `UpvalueContext`, which is the difference between
		// working everywhere and working only inside a bound closure.**
		// `UpvalueContext` reads an upvalue of the *currently running* C function,
		// and `PumpInput` is called by the runtime directly at the barrier with no
		// C closure on the stack at all. That read garbage and turned every
		// heartbeat into a failure, including on worlds with no input.
		//
		// The service's own members reach the world through `ScriptCall::World`
		// instead, since they became neutral - see `InputOf`.
		const InputState *StateOf(lua_State *state) {
			return ContextOf(state).World->Resource<InputState>();
		}

		const scene::ControllerState *ControllersOf(lua_State *state) {
			return ContextOf(state).World->Resource<scene::ControllerState>();
		}

		// --- InputObject ------------------------------------------------------
		//
		// **What Roblox hands an input handler, and what this engine used to hand
		// nobody.** `InputBegan` fired with a bare `Enum.KeyCode`, the bound-action
		// handler got one as its third argument, and the generated declarations
		// claimed the signals passed *nothing at all* - three different answers to
		// one question, none of them Roblox's, and a script copied from a Roblox
		// place indexed `input.KeyCode` on an `EnumItem` and got nil.
		//
		// So this is the datatype the whole surface was missing. Five fields,
		// which is what Roblox's `InputObject` has that a script reads; there is
		// no constructor, because an input report is a fact about a frame rather
		// than a value anybody authors, and Roblox offers none either.
		//
		// **The report itself is shared and only the wrapper is per language**,
		// since v0.16 - `Actions.hpp` holds `InputReport`, this file builds the
		// Luau userdata and `JsInput.cpp` the JavaScript object. That is what a
		// `ContextActionService` handler is handed as its third argument in
		// either language, and what `UserInputService`'s three input signals now carry
		// in either as well.

		// The metatable's name, and therefore what `typeof` answers.
		constexpr const char *INPUT_OBJECT_TYPE = "InputObject";

		int InputObjectIndex(lua_State *state) {
			const auto *report =
				static_cast<const InputReport *>(lua_touserdatatagged(state, 1, TAG_INPUT_OBJECT));
			if (report == nullptr) {
				luaL_typeerrorL(state, 1, INPUT_OBJECT_TYPE);
			}

			const std::string_view field = luaL_checkstring(state, 2);

			if (field == "KeyCode") {
				PushEnumItem(state, core::Name("KeyCode"), core::Name(scene::Describe(report->Key)));
				return 1;
			}
			if (field == "UserInputType") {
				PushEnumItem(state, core::Name("UserInputType"), core::Name(scene::Describe(report->Source)));
				return 1;
			}
			if (field == "UserInputState") {
				PushEnumItem(state, core::Name("UserInputState"), report->State);
				return 1;
			}
			if (field == "Position") {
				PushVector3(state, report->Position);
				return 1;
			}
			if (field == "Delta") {
				PushVector3(state, report->Delta);
				return 1;
			}

			luaL_errorL(state, "InputObject has no member '%s'", std::string(field).c_str());
		}
	}

	namespace {
		void NewInputObject(lua_State *state, const InputReport &report) {
			void *memory = lua_newuserdatatagged(state, sizeof(InputReport), TAG_INPUT_OBJECT);
			new (memory) InputReport(report);
			luaL_getmetatable(state, INPUT_OBJECT_TYPE);
			lua_setmetatable(state, -2);
		}

		// The registry table of fingers' `InputObject`s, by contact.
		constexpr const char *TOUCH_OBJECTS_KEY = "engine.userinput.touches";

		// Pushes a finger's `InputObject`, rewritten with this report. One object
		// from the finger's landing on: a control script keys a table by the object
		// `TouchStarted` gave it and finds the same one in `TouchMoved`.
		void PushTouchObject(lua_State *state, const InputReport &report) {
			lua_getfield(state, LUA_REGISTRYINDEX, TOUCH_OBJECTS_KEY);
			if (lua_isnil(state, -1)) {
				lua_pop(state, 1);
				lua_newtable(state);
				lua_pushvalue(state, -1);
				lua_setfield(state, LUA_REGISTRYINDEX, TOUCH_OBJECTS_KEY);
			}
			const int objects = lua_gettop(state);
			const auto key = static_cast<double>(report.Contact);
			lua_pushnumber(state, key);
			lua_rawget(state, objects);
			if (auto *held = static_cast<InputReport *>(lua_touserdatatagged(state, -1, TAG_INPUT_OBJECT))) {
				FollowTouch(*held, report);
				lua_remove(state, objects);
				return;
			}
			lua_pop(state, 1);

			// A new finger is when the ones lifted long ago are dropped.
			lua_pushnil(state);
			while (lua_next(state, objects) != 0) {
				const auto *held =
					static_cast<const InputReport *>(lua_touserdatatagged(state, -1, TAG_INPUT_OBJECT));
				lua_pop(state, 1);
				if (held == nullptr || !TouchForgotten(*held, report.Contact)) continue;
				lua_pushvalue(state, -1);
				lua_pushnil(state);
				lua_rawset(state, objects);
			}
			NewInputObject(state, report);
			lua_pushnumber(state, key);
			lua_pushvalue(state, -2);
			lua_rawset(state, objects);
			lua_remove(state, objects);
		}

		// Pushes a gesture's `{Vector2}`.
		void PushTouchPositions(lua_State *state, const scene::TouchEvent &event) {
			lua_createtable(state, 2, 0);
			*PushVector2(state) = event.Position;
			lua_rawseti(state, -2, 1);
			if (event.Fingers > 1) {
				*PushVector2(state) = event.Other;
				lua_rawseti(state, -2, 2);
			}
		}

		void PushTouchPhase(lua_State *state, const scene::TouchEvent &event) {
			PushEnumItem(state, core::Name("UserInputState"), core::Name(scene::Describe(event.Phase)));
		}

		// Pushes the arguments Roblox gives one gesture's signal, in its order.
		// Returns how many.
		int PushGesture(lua_State *state, const scene::TouchEvent &event, bool processed) {
			switch (event.Kind) {
			case scene::TouchEventKind::Swipe:
				PushEnumItem(
					state, core::Name("SwipeDirection"), core::Name(scene::Describe(event.Direction))
				);
				lua_pushinteger(state, event.Fingers);
				lua_pushboolean(state, processed);
				return 3;
			case scene::TouchEventKind::LongPress:
				PushTouchPositions(state, event);
				PushTouchPhase(state, event);
				lua_pushboolean(state, processed);
				return 3;
			case scene::TouchEventKind::Pan:
				PushTouchPositions(state, event);
				*PushVector2(state) = event.Delta;
				*PushVector2(state) = event.PanVelocity;
				PushTouchPhase(state, event);
				lua_pushboolean(state, processed);
				return 5;
			case scene::TouchEventKind::Pinch:
			case scene::TouchEventKind::Rotate:
				PushTouchPositions(state, event);
				lua_pushnumber(state, event.Scale);
				lua_pushnumber(state, event.Velocity);
				PushTouchPhase(state, event);
				lua_pushboolean(state, processed);
				return 5;
			default:
				PushTouchPositions(state, event);
				lua_pushboolean(state, processed);
				return 2;
			}
		}
	}

	void PushInputObject(lua_State *state, const InputReport &report) {
		if (report.Contact != 0) {
			PushTouchObject(state, report);
			return;
		}

		// **Not file-local since v0.16**, because `LuauCall.cpp` builds the list
		// `GetMouseButtonsPressed` answers with and that method is neutral now.
		// The metatable stays this file's; what crosses is one pusher, exactly as
		// `PushInstanceValue` does one door along.
		NewInputObject(state, report);
	}

	void OpenInputObject(lua_State *state) {
		// **Read-only and unreachable**: there is no `__newindex`, so a handler
		// cannot edit the report it was given and hand it on, and `__metatable`
		// is set for `LuauValues.cpp`'s reason - a metatable a script can reach is one
		// it can rewrite, and then every `InputObject` in the world changes
		// underneath everything holding one.
		luaL_newmetatable(state, INPUT_OBJECT_TYPE);

		lua_pushcfunction(state, InputObjectIndex, "__index");
		lua_setfield(state, -2, "__index");

		// What `typeof` actually reads. Luau's `typeof` is a fastcall builtin
		// that returns this field rather than consulting a global - see
		// `LuauValues.cpp`'s `Install`.
		lua_pushstring(state, INPUT_OBJECT_TYPE);
		lua_setfield(state, -2, "__type");

		lua_pushstring(state, INPUT_OBJECT_TYPE);
		lua_setfield(state, -2, "__metatable");

		lua_pop(state, 1);
	}

	namespace {
		// Calls everything connected to one of the service's signals.
		//
		// **A helper because there are now five callers** - two key edges, two
		// button edges, motion and the wheel - where there was one. The name
		// filter is the whole of what distinguishes the signals: they share one
		// `SignalKind` and are told apart by what the connection carries, exactly
		// as `GetAttributeChangedSignal` reuses `PropertyChanged`.
		//
		// **`push` and not a report, since the signals stopped agreeing about
		// their arguments.** The three input signals take `(InputObject,
		// gameProcessedEvent)`, `LastInputTypeChanged` takes an
		// `Enum.UserInputType`, and the focus pair takes nothing - three shapes
		// over one retirement rule, and a second copy of that rule is exactly the
		// bug this function's own comment below records.
		//
		// @param state      The VM.
		// @param signal     Which signal, by name.
		// @param push       Pushes one call's arguments and answers how many.
		//        Called once per connected handler.
		// @param firstError Set to the first handler failure, if it is empty.
		template <typename Push>
		void FireInputSignal(lua_State *state, core::Name signal, Push push, std::string &firstError) {
			LuauContext &live = ContextOf(state);

			// **What a `:Once` connection spends, collected here and retired
			// below.** `SignalTable::Fire` deliberately does not retire anything
			// itself - only the VM knows how to release a callable, and a
			// disconnect arriving from inside a fire may be about a value still
			// on the stack - so every direct caller of `Fire` owes this, and this
			// one did not pay it. A `UserInputService` signal connected with
			// `:Once` fired on every edge for ever, which is a handler a script
			// cannot get rid of and did not ask to keep.
			//
			// `FireSignal` in `LuauSignals.cpp` and `FireJsSignal` in
			// `JsSurface.cpp` have always done this; those two are what this is
			// copied from rather than invented beside.
			std::vector<ConnectionId> spent;

			live.Signals.Fire(SignalKind::Input, ecs::NULL_ENTITY, [&](const Connection &connection) {
				if (connection.Property != signal) {
					return;
				}

				PushLuauValue(state, connection.Callback);
				const int arguments = push();

				std::string failure = ResumeLuauValue(state, arguments, 0, "an input listener failed");
				if (firstError.empty()) firstError = std::move(failure);

				if (connection.Once) {
					spent.push_back(connection.Id);
				}
			});

			// **After the fire and not inside it**, which is the reason the list
			// exists at all: a `:Once` handler that connects another one would
			// otherwise have the connection list compacted underneath the walk
			// that is still reading it.
			//
			// **The name filter is not applied here**, and it does not need to
			// be: only connections the walk above actually called were pushed, so
			// a `:Once` on a *different* input signal is untouched.
			for (const ConnectionId id : spent) {
				CallbackRef released = 0;
				if (live.Signals.Disconnect(id, released)) {
					ReleaseLuauValue(state, released);
				}
			}
		}

		// Calls one bound action's handler.
		//
		// @param action Not to be read afterwards: the handler may unbind it.
		// @return Whether it answered `Pass`.
		bool CallBoundAction(
			lua_State *state, const BoundAction &action, const InputReport &report, std::string &firstError
		) {
			PushLuauValue(state, action.Callback);
			lua_pushstring(state, action.Name.c_str());
			PushEnumItem(state, core::Name("UserInputState"), report.State);

			// **An `InputObject` where this used to push an `Enum.KeyCode`.**
			// Roblox's third argument has always been an `InputObject`, the
			// generated declarations said `Enum_KeyCode`, and a handler copied
			// from a Roblox place read `input.KeyCode` off an `EnumItem` and
			// got nil. A behaviour change, and a stated one.
			PushInputObject(state, report);

			// One that waits has not answered, which sinks as nil does.
			std::string failure = ResumeLuauValue(state, 3, 1, "a bound action failed");
			if (!failure.empty()) {
				if (firstError.empty()) firstError = std::move(failure);
				lua_pop(state, 1);
				return false;
			}

			// **Anything that is not `Pass` sinks**, which covers `Sink`, nil
			// and whatever else a handler happened to return - `ReadEnumValue`
			// answers false for all three. Roblox's default is to sink and a
			// stray return value must not silently change which script gets a
			// key.
			core::Name answer;
			const bool pass = ReadEnumValue(state, -1, core::Name("ContextActionResult"), answer) &&
							  answer == core::Name("Pass");
			lua_pop(state, 1);
			return pass;
		}

		// Hands one input down the claims until one of them sinks it.
		//
		// **The highest claim decides, and until v0.16 it was the only one that
		// heard.** `Enum.ContextActionResult` is how Roblox lets a handler decline
		// - `Pass` hands the press to the next claim down, and `Sink` or no answer
		// at all stops it here - and a pump that ignored the return value made the
		// enum unspellable and the door-and-vehicle case unsolvable in the one
		// direction that needs it: a vehicle that is not being driven wants to let
		// E through to the door it is parked beside.
		//
		// **A raise sinks.** A handler that failed did not say `Pass`, and handing
		// the key down on the strength of a crash would make a broken script change
		// which *other* script runs.
		//
		// **`ActionStack::ClaimingFrom` decides the order, not this function**,
		// which is what makes `PumpJsInput` the same pump rather than a second one
		// that agrees today.
		//
		// @param taken Whether the interface already took this input.
		void
		RunBoundActions(lua_State *state, const InputReport &report, bool taken, std::string &firstError) {
			if (!ContextOf(state).Actions.Admit(report, taken)) return;

			size_t position = 0;
			while (true) {
				const BoundAction *action = ContextOf(state).Actions.ClaimingFrom(report, position);
				if (action == nullptr) {
					return;
				}

				if (!CallBoundAction(state, *action, report, firstError)) return;
			}
		}
	}

	std::string PumpInput(lua_State *state, std::span<const gui::GuiEvent> interface) {
		std::string firstError;
		{
			LuauContext &live = ContextOf(state);
			KeepTouchButtons(*live.World, live.Actions);
			for (const gui::GuiEvent &event : interface)
				if (const auto press = ButtonPressOf(*live.World, live.Actions, event))
					(void)CallBoundAction(state, *press->Action, press->Report, firstError);
		}
		const InputState *input = StateOf(state);
		const scene::ControllerState *controllers = ControllersOf(state);
		const scene::TouchState *touches = ContextOf(state).World->Resource<scene::TouchState>();
		const scene::HeadsetState *headset = ContextOf(state).World->Resource<scene::HeadsetState>();
		if (input == nullptr && controllers == nullptr && touches == nullptr && headset == nullptr) {
			return firstError;
		}
		InputEdges &edges = ContextOf(state).ReportedInput;
		for (const core::Name changed :
			 edges.TakeChangedProperties(ReadInputDevices(*ContextOf(state).World)))
			FireInputSignal(state, changed, [] { return 0; }, firstError);
		if (input != nullptr) edges.PrimeFocus(*input);
		const bool touched = touches != nullptr && edges.TouchPending(*touches);
		const bool moved = headset != nullptr && headset->AnyChanged();
		if ((input == nullptr || (!input->HasFrameEvents() && !edges.Pending(*input))) &&
			(controllers == nullptr || !controllers->HasFrameEvents()) && !touched && !moved) {
			return firstError;
		}

		// **What the interface already took, decided once for the whole beat.**
		// `InterfaceHasPointer` and `InterfaceHasKeyboard` carry what each answer
		// means; asking the first per edge would walk the same queue for every
		// button on a frame that produced several.
		const bool pointerTaken = InterfaceHasPointer(*ContextOf(state).World, interface, input);
		const bool keyboardTaken = InterfaceHasKeyboard(*ContextOf(state).World);

		// The two shapes every input signal below is fired with. **Named rather
		// than written out four times**, because the argument list is the half a
		// pump gets wrong - a signal that quietly passed one argument where its
		// neighbour passed two is `InputChanged` again.
		const auto pushNothing = [] { return 0; };
		const auto pushReport = [state, pointerTaken](const InputReport &report, bool keyTaken = false) {
			return [state, pointerTaken, keyTaken, &report] {
				PushInputObject(state, report);

				// **Roblox's second argument, and it is `false` rather than
				// absent when nothing took the input.** A handler written
				// `function(input, processed)` reads nil as false either way; one
				// written `if not processed then` on a signal that passed nothing
				// would too, which is exactly why the gap was invisible for six
				// versions.
				lua_pushboolean(state, IsPointerReport(report) ? pointerTaken : keyTaken);
				return 2;
			};
		};

		// **Focus first, before the releases it caused.**
		// `input::Translator::ReleaseAll` clears every key on the frame focus is
		// lost, so this pump is also the one that reports them released - and a
		// listener that hears "you lost focus" after "W came up" has to guess
		// which of the two explains the other.
		if (input != nullptr && edges.FocusGained(*input)) {
			FireInputSignal(state, core::Name("WindowFocused"), pushNothing, firstError);
		}
		if (input != nullptr && edges.FocusLost(*input)) {
			FireInputSignal(state, core::Name("WindowFocusReleased"), pushNothing, firstError);
		}

		// **Before the edges, because it explains them.** A place that swaps its
		// prompts on this signal should have swapped them before the handler for
		// the press that changed the device runs, or the first press after a
		// switch is read against the old scheme.
		if (input != nullptr && input->WasLastSourceChanged()) {
			const core::Name member(scene::Describe(input->LastSource));
			FireInputSignal(
				state,
				core::Name("LastInputTypeChanged"),
				[state, member] {
					PushEnumItem(state, core::Name("UserInputType"), member);
					return 1;
				},
				firstError
			);
		}

		// `VRService.UserCFrameChanged(type, value)`, once per tracked point
		// that moved since the headset's previous frame.
		for (size_t point = 0; moved && point < scene::USER_CFRAME_COUNT; point++) {
			const auto which = static_cast<scene::UserCFrame>(point);
			if (!headset->Changed(which)) continue;
			const core::CFrame pose = headset->Pose(which);
			FireInputSignal(
				state,
				core::Name("UserCFrameChanged"),
				[state, which, pose] {
					PushEnumItem(state, core::Name("UserCFrame"), core::Name(scene::Describe(which)));
					*PushCFrame(state) = pose;
					return 2;
				},
				firstError
			);
		}

		// **Edges only.** A held key fires once, which is what a bound action
		// means - `Enum.UserInputState.Begin` and `.End` are the two calls a
		// handler gets, and a third every frame would make every action a
		// repeat-rate question.
		for (size_t index = 0; input != nullptr && index < static_cast<size_t>(KeyCode::KeyboardCount);
			 index++) {
			const auto key = static_cast<KeyCode>(index);
			const bool began = edges.Began(*input, key);
			if (!began && !edges.Ended(*input, key)) {
				continue;
			}

			const InputReport report = KeyReport(key, began);
			const bool taken = keyboardTaken || edges.Typed(*input, key);
			RunBoundActions(state, report, taken, firstError);

			// The service's own signals, after the bound actions. **Not gated by
			// them**: `InputBegan` is a report of what happened and a claim on a
			// key does not stop it having happened, which is Roblox's split and
			// the one that lets a debug overlay watch every key regardless.
			FireInputSignal(
				state, core::Name(began ? "InputBegan" : "InputEnded"), pushReport(report, taken), firstError
			);
		}

		if (controllers != nullptr) {
			for (size_t slotIndex = 0; slotIndex < scene::MAX_CONTROLLERS; slotIndex++) {
				const scene::ControllerSlot &slot = controllers->Slots[slotIndex];
				if (slot.Connected != slot.PreviousConnected) {
					const core::Name member(
						scene::Describe(
							static_cast<scene::InputSource>(
								static_cast<uint8_t>(scene::InputSource::Gamepad1) + slotIndex
							)
						)
					);
					FireInputSignal(
						state,
						core::Name(slot.Connected ? "GamepadConnected" : "GamepadDisconnected"),
						[state, member] {
							PushEnumItem(state, core::Name("UserInputType"), member);
							return 1;
						},
						firstError
					);
				}
				for (size_t buttonIndex = 0;
					 buttonIndex < static_cast<size_t>(scene::ControllerButton::Count);
					 buttonIndex++) {
					const auto button = static_cast<scene::ControllerButton>(buttonIndex);
					const bool began = slot.WasPressed(button);
					if (!began && !slot.WasReleased(button)) continue;
					const InputReport report = ControllerButtonReport(slotIndex, button, began);
					RunBoundActions(state, report, false, firstError);
					FireInputSignal(
						state, core::Name(began ? "InputBegan" : "InputEnded"), pushReport(report), firstError
					);
				}

				for (const bool right : {false, true}) {
					const size_t x = static_cast<size_t>(
						right ? scene::ControllerAxis::RightX : scene::ControllerAxis::LeftX
					);
					const size_t y = static_cast<size_t>(
						right ? scene::ControllerAxis::RightY : scene::ControllerAxis::LeftY
					);
					if (slot.Axes[x] == slot.PreviousAxes[x] && slot.Axes[y] == slot.PreviousAxes[y])
						continue;
					const InputReport report = ControllerStickReport(slotIndex, slot, right);
					RunBoundActions(state, report, false, firstError);
					FireInputSignal(state, core::Name("InputChanged"), pushReport(report), firstError);
				}

				for (const scene::ControllerAxis axis :
					 {scene::ControllerAxis::LeftTrigger, scene::ControllerAxis::RightTrigger}) {
					const size_t index = static_cast<size_t>(axis);
					if (slot.Axes[index] == slot.PreviousAxes[index]) continue;
					const InputReport report = ControllerTriggerReport(slotIndex, slot, axis);
					RunBoundActions(state, report, false, firstError);
					FireInputSignal(state, core::Name("InputChanged"), pushReport(report), firstError);
				}
			}
		}

		// **The buttons, which fired nothing at all before v0.16.** `InputState`
		// has carried `WasButtonPressed` since v0.10 and nothing in the script
		// layer ever asked it, so a click was invisible to a script that was not
		// polling - the one input this engine had that a Roblox place could not
		// hear.
		for (size_t index = 0; input != nullptr && index < static_cast<size_t>(MouseButton::Count); index++) {
			const auto button = static_cast<MouseButton>(index);
			const bool began = edges.Began(*input, button);
			if (!began && !edges.Ended(*input, button)) {
				continue;
			}

			const InputReport report = ButtonReport(*input, button, began);
			RunBoundActions(state, report, pointerTaken, firstError);
			FireInputSignal(
				state, core::Name(began ? "InputBegan" : "InputEnded"), pushReport(report), firstError
			);
		}

		// **`InputChanged`, which the service has offered since v0.10 and which
		// nothing ever fired.** It was reachable, connectable and silent - which
		// reads as a broken engine rather than as an unfinished one, and is the
		// trade `v0.5` records for `Heartbeat`. Motion and the wheel are the two
		// things this engine can report changing.
		//
		// **Exact compares against zero, not an epsilon.** Both fields are written
		// by the translator as a sum of integer SDL deltas and cleared to a literal
		// zero every frame, so "did anything happen" is exactly the question a
		// compare answers here - and an epsilon would swallow the one-pixel move
		// that a slow drag is made of.
		if (input != nullptr && (input->MouseDelta.X != 0.0f || input->MouseDelta.Y != 0.0f)) {
			const InputReport report = MotionReport(*input);
			RunBoundActions(state, report, pointerTaken, firstError);
			FireInputSignal(state, core::Name("InputChanged"), pushReport(report), firstError);
		}

		if (input != nullptr && input->WheelDelta != 0.0f) {
			const InputReport report = WheelReport(*input);
			RunBoundActions(state, report, pointerTaken, firstError);
			FireInputSignal(state, core::Name("InputChanged"), pushReport(report), firstError);
		}

		// **Touches, in the order the fingers moved.** Each is read from the
		// ring rather than from a level, so a tap that landed and lifted
		// between two pumps is still a `TouchStarted`, a `TouchEnded` and a
		// `TouchTap`. The generic input signals hear each finger too, as
		// `Enum.UserInputType.Touch`.
		if (touched) {
			const ecs::Store &world = *ContextOf(state).World;
			const uint64_t until = edges.TouchUntil(*touches);
			for (uint64_t index = edges.TouchFrom(*touches); index < until; index++) {
				const scene::TouchEvent &event = touches->At(index);
				const bool processed = TouchTaken(world, event);
				switch (event.Kind) {
				case scene::TouchEventKind::Started:
				case scene::TouchEventKind::Moved:
				case scene::TouchEventKind::Ended: {
					const InputReport report = TouchReport(event);
					RunBoundActions(state, report, processed, firstError);
					const auto pushTouch = [state, &report, processed] {
						PushInputObject(state, report);
						lua_pushboolean(state, processed);
						return 2;
					};
					const bool began = event.Kind == scene::TouchEventKind::Started;
					const bool ended = event.Kind == scene::TouchEventKind::Ended;
					FireInputSignal(
						state,
						core::Name(
							began	? "InputBegan"
							: ended ? "InputEnded"
									: "InputChanged"
						),
						pushTouch,
						firstError
					);
					FireInputSignal(
						state,
						core::Name(
							began	? "TouchStarted"
							: ended ? "TouchEnded"
									: "TouchMoved"
						),
						pushTouch,
						firstError
					);
					break;
				}
				default:
					FireInputSignal(
						state,
						TouchSignalOf(event.Kind),
						[&] { return PushGesture(state, event, processed); },
						firstError
					);
					if (event.Kind == scene::TouchEventKind::Tap) {
						FireInputSignal(
							state,
							core::Name("TouchTapInWorld"),
							[&] {
								*PushVector2(state) = event.Position;
								lua_pushboolean(state, processed);
								return 2;
							},
							firstError
						);
					}
					break;
				}
			}
			edges.TouchRead = until;
		}

		if (input != nullptr) edges.Report(*input);
		return firstError;
	}
}
