// What a JavaScript script is handed when a key it claimed moves.
//
// **This file exists because binding a handler that never fires is worse than
// not binding one.** `ContextActionService` became a service both languages
// reach at v0.16 - its stack is `ActionStack` and its handler crosses as a
// `CallbackRef` - and this language had no input pump at all, so a JavaScript
// `BindAction` would have taken a function and forgotten it. That is the failure
// `script/AGENTS.md` names: `InputChanged` was reachable and silent
// for six versions, and `CollectionService` has no `GetInstanceAddedSignal`
// precisely so that it cannot happen again.
//
// **`UserInputService`'s six signals are here too, since that service crossed.**
// They were deliberately absent while it was Luau's alone - a signal surface for
// a service this language cannot reach is a signal nothing can connect - and
// leaving them out once it *had* crossed would have been the same failure in the
// other direction: `InputBegan` reachable, connectable and silent, which is the
// state this module names twice as reading like a broken engine rather than an
// unfinished one. So this pump is now `PumpInput`'s twin in full, over the same
// edges in the same order.
//
// **The report is shared and only the wrapper is here.** `Actions.hpp` holds
// `InputReport` and all four builders - `KeyReport`, `ButtonReport`,
// `MotionReport` and `WheelReport` - because two pumps building a report each is
// two answers to what a frame did; `LuauInput.cpp` builds the Luau userdata
// and this builds the JavaScript object. Both are the same five fields over the
// same fact, which is what makes a handler ported between the two languages read
// the same.
//
// @tier L9 · shared
// @since v0.16

#include "JsBindings.hpp"

#include <engine/scene/characters/Device.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/script/Actions.hpp>
#include <engine/script/ContextButtons.hpp>
#include <engine/script/InputEdges.hpp>

#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::script {

	namespace {
		using scene::InputState;
		using scene::KeyCode;

		// The report behind one `InputObject`.
		const InputReport *ReportOf(JSContext *context, JSValueConst value) {
			return static_cast<const InputReport *>(
				JS_GetOpaque2(context, value, JsOf(context).InputObjectClass)
			);
		}

		// The five fields Roblox's `InputObject` has that a script reads.
		//
		// **Accessors on the prototype rather than properties on the object**,
		// which is `JsContext::Prototypes`'s rule one door along: a frame that
		// produced twenty edges would otherwise define a hundred closures over
		// the same five names.
		//
		// **Read-only, and the object is sealed.** An input report is a fact
		// about a frame rather than a document a handler edits and passes on,
		// which is the same reason the Luau half has no `__newindex`.
		JSValue InputKeyCode(JSContext *context, JSValueConst self) {
			const InputReport *report = ReportOf(context, self);
			return report == nullptr
					   ? JS_EXCEPTION
					   : MakeJsEnumItem(
							 context, core::Name("KeyCode"), core::Name(scene::Describe(report->Key))
						 );
		}

		JSValue InputUserInputType(JSContext *context, JSValueConst self) {
			const InputReport *report = ReportOf(context, self);
			return report == nullptr
					   ? JS_EXCEPTION
					   : MakeJsEnumItem(
							 context, core::Name("UserInputType"), core::Name(scene::Describe(report->Source))
						 );
		}

		JSValue InputUserInputState(JSContext *context, JSValueConst self) {
			const InputReport *report = ReportOf(context, self);
			return report == nullptr ? JS_EXCEPTION
									 : MakeJsEnumItem(context, core::Name("UserInputState"), report->State);
		}

		JSValue InputPosition(JSContext *context, JSValueConst self) {
			const InputReport *report = ReportOf(context, self);
			return report == nullptr ? JS_EXCEPTION : MakeVector3(context, report->Position);
		}

		JSValue InputDelta(JSContext *context, JSValueConst self) {
			const InputReport *report = ReportOf(context, self);
			return report == nullptr ? JS_EXCEPTION : MakeVector3(context, report->Delta);
		}

		// **`JS_GetAnyOpaque` and not `JS_GetOpaque(value, 0)`** - a finaliser
		// cannot capture, so it has no way to name the class id it was registered
		// under, and `JS_GetOpaque` answers null whenever the id does not match.
		// Passing zero frees nothing, which is the leak `JsBindings.cpp` records
		// finding on every `Vector3` a script constructed.
		void FreeInputReport(JSRuntime *, JSValue value) {
			JSClassID id = 0;
			delete static_cast<InputReport *>(JS_GetAnyOpaque(value, &id));
		}

		// The message a handler threw, or a fallback.
		std::string ThrownBy(JSContext *context, const char *fallback) {
			JSValue thrown = JS_GetException(context);

			std::string message = fallback;
			if (const char *text = JS_ToCString(context, thrown); text != nullptr) {
				message = text;
				JS_FreeCString(context, text);
			}

			JS_FreeValue(context, thrown);
			return message;
		}

		// Calls everything connected to one of `UserInputService`'s signals.
		//
		// **The name filter is the whole of what distinguishes the five**: they
		// share one `SignalKind` with a `NULL_ENTITY` subject and are told apart
		// by what the connection carries, exactly as `GetAttributeChangedSignal`
		// reuses `PropertyChanged`. `FireJsSignal` cannot be used because it does
		// not filter, which is the same reason `PumpJsChanges` walks the table
		// itself.
		//
		// **One argument list for every handler on one edge**, built once by the
		// caller and freed once. An `InputObject` is read-only and sealed, so
		// nothing a handler does to it can reach the next.
		//
		// **The caller builds the arguments where the Luau twin passes a
		// callable, and that is the one place the two pumps genuinely differ.**
		// Luau's arguments live on a stack and have to be pushed per call;
		// JavaScript's are values, so building them once is both simpler and
		// cheaper. What is shared is the rule underneath - which signals get what
		// - and that lives in the two pumps' identical call sites.
		//
		// @param context   The VM.
		// @param signal    Which signal, by name.
		// @param arguments What to hand over. Empty for the two focus signals,
		//        which Roblox calls with nothing. Owned by the caller.
		// @return The first handler failure, or empty.
		std::string FireInputSignal(JSContext *context, core::Name signal, std::span<JSValue> arguments) {
			JsContext &bound = JsOf(context);

			std::string firstError;

			// **What a `Once` connection spends.** `SignalTable::Fire` retires
			// nothing itself - only the VM knows how to release a callable - so
			// every direct caller owes this, and the Luau twin of this function
			// did not pay it either. `FireJsSignal` in `JsSurface.cpp` is what
			// this is copied from.
			std::vector<ConnectionId> spent;

			bound.Signals.Fire(SignalKind::Input, ecs::NULL_ENTITY, [&](const Connection &connection) {
				if (connection.Property != signal) {
					return;
				}

				JSValue result = InvokeJsCallback(
					context, connection.Callback, static_cast<int>(arguments.size()), arguments.data()
				);

				// **Every connection runs even when one throws**, which is
				// `FireJsSignal`'s rule and the reason it is stated there: a
				// handler that threw once would otherwise silently stop
				// everything registered after it.
				if (JS_IsException(result) && firstError.empty()) {
					firstError = ThrownBy(context, "an input listener failed");
				}
				JS_FreeValue(context, result);

				if (connection.Once) {
					spent.push_back(connection.Id);
				}
			});

			// After the fire and not inside it, so a `Once` handler that connects
			// another one does not have the list compacted under the walk still
			// reading it. Only connections this walk called are in `spent`, so a
			// `Once` on a different input signal is untouched.
			for (const ConnectionId id : spent) {
				CallbackRef released = 0;
				if (bound.Signals.Disconnect(id, released)) {
					Release(context, released);
				}
			}

			return firstError;
		}

		// Calls one bound action's handler.
		//
		// @param action  Not to be read afterwards: the handler may unbind it.
		// @param failure What it threw, or left alone.
		// @return Whether it answered `Pass`.
		bool CallBoundAction(
			JSContext *context, const BoundAction &action, const InputReport &report, std::string &failure
		) {
			JSValue arguments[3];
			arguments[0] = JS_NewStringLen(context, action.Name.data(), action.Name.size());
			arguments[1] = MakeJsEnumItem(context, core::Name("UserInputState"), report.State);
			arguments[2] = MakeJsInputObject(context, report);

			JSValue result = InvokeJsCallback(context, action.Callback, 3, arguments);

			bool pass = false;
			if (JS_IsException(result)) {
				failure = ThrownBy(context, "a bound action failed");
			} else {
				core::Name answer;
				pass = ReadJsEnumValue(context, result, core::Name("ContextActionResult"), answer) &&
					   answer == core::Name("Pass");
			}

			JS_FreeValue(context, result);
			for (JSValue &argument : arguments) {
				JS_FreeValue(context, argument);
			}
			return pass;
		}

		// Hands one input down the claims until one of them sinks it.
		//
		// **`ActionStack::ClaimingFrom` decides the order and
		// `Enum.ContextActionResult` decides how far the walk gets**, so this pump
		// and the Luau one are the same rule rather than two that agree today.
		// `LuauInput.cpp`'s twin carries the argument for why anything that is
		// not `Pass` sinks, and for why a handler that threw sinks too.
		//
		// @param taken Whether the interface already took this input.
		// @return The first handler's failure, or empty.
		std::string RunBoundActions(JSContext *context, const InputReport &report, bool taken) {
			JsContext &bound = JsOf(context);
			if (!bound.Actions.Admit(report, taken)) return {};

			size_t position = 0;
			while (true) {
				const BoundAction *action = bound.Actions.ClaimingFrom(report, position);
				if (action == nullptr) {
					return {};
				}
				if (!JsCallbackAlive(context, action->Callback)) continue;

				std::string failure;
				if (!CallBoundAction(context, *action, report, failure)) return failure;
			}
		}
	}

	void InstallJsInputObject(JSContext *context) {
		JsContext &bound = JsOf(context);

		static const JSClassDef definition = {"InputObject", FreeInputReport, nullptr, nullptr, nullptr};

		JSRuntime *runtime = JS_GetRuntime(context);
		JS_NewClassID(runtime, &bound.InputObjectClass);
		JS_NewClass(runtime, bound.InputObjectClass, &definition);

		static const JSCFunctionListEntry MEMBERS[] = {
			JS_CGETSET_DEF("KeyCode", InputKeyCode, nullptr),
			JS_CGETSET_DEF("UserInputType", InputUserInputType, nullptr),
			JS_CGETSET_DEF("UserInputState", InputUserInputState, nullptr),
			JS_CGETSET_DEF("Position", InputPosition, nullptr),
			JS_CGETSET_DEF("Delta", InputDelta, nullptr),
		};

		JSValue proto = JS_NewObject(context);
		JS_SetPropertyFunctionList(context, proto, MEMBERS, static_cast<int>(std::size(MEMBERS)));
		JS_SetClassProto(context, bound.InputObjectClass, proto);
	}

	JSValue MakeJsInputObject(JSContext *context, const InputReport &report) {
		// One object per finger, rewritten by each report: see `InputReport::Contact`.
		auto &fingers = JsOf(context).TouchObjects;
		if (const auto held = fingers.find(report.Contact); held != fingers.end()) {
			auto *kept =
				static_cast<InputReport *>(JS_GetOpaque(held->second, JsOf(context).InputObjectClass));
			FollowTouch(*kept, report);
			return JS_DupValue(context, held->second);
		}

		JSValue object = JS_NewObjectClass(context, static_cast<int>(JsOf(context).InputObjectClass));
		if (JS_IsException(object)) {
			return object;
		}

		JS_SetOpaque(object, new InputReport(report));
		JS_PreventExtensions(context, object);
		if (report.Contact != 0) {
			// A new finger is when the ones lifted long ago are dropped.
			std::erase_if(fingers, [&](const auto &finger) {
				const auto *held = static_cast<const InputReport *>(
					JS_GetOpaque(finger.second, JsOf(context).InputObjectClass)
				);
				if (!TouchForgotten(*held, report.Contact)) return false;
				JS_FreeValue(context, finger.second);
				return true;
			});
			fingers.emplace(report.Contact, JS_DupValue(context, object));
		}
		return object;
	}

	namespace {
		// The arguments Roblox gives one gesture's signal, in its order.
		std::vector<JSValue>
		GestureArguments(JSContext *context, const scene::TouchEvent &event, bool processed) {
			const auto positions = [&] {
				JSValue list = JS_NewArray(context);
				JS_SetPropertyUint32(context, list, 0, MakeVector2(context, event.Position));
				if (event.Fingers > 1)
					JS_SetPropertyUint32(context, list, 1, MakeVector2(context, event.Other));
				return list;
			};
			const auto phase = [&] {
				return MakeJsEnumItem(
					context, core::Name("UserInputState"), core::Name(scene::Describe(event.Phase))
				);
			};
			switch (event.Kind) {
			case scene::TouchEventKind::Swipe:
				return {
					MakeJsEnumItem(
						context, core::Name("SwipeDirection"), core::Name(scene::Describe(event.Direction))
					),
					JS_NewInt32(context, event.Fingers),
					JS_NewBool(context, processed),
				};
			case scene::TouchEventKind::LongPress:
				return {positions(), phase(), JS_NewBool(context, processed)};
			case scene::TouchEventKind::Pan:
				return {
					positions(),
					MakeVector2(context, event.Delta),
					MakeVector2(context, event.PanVelocity),
					phase(),
					JS_NewBool(context, processed),
				};
			case scene::TouchEventKind::Pinch:
			case scene::TouchEventKind::Rotate:
				return {
					positions(),
					JS_NewFloat64(context, event.Scale),
					JS_NewFloat64(context, event.Velocity),
					phase(),
					JS_NewBool(context, processed),
				};
			default:
				return {positions(), JS_NewBool(context, processed)};
			}
		}
	}

	std::string PumpJsInput(JSContext *context, std::span<const gui::GuiEvent> interface) {
		JsContext &bound = JsOf(context);
		if (bound.World == nullptr) {
			return {};
		}

		std::string firstError;
		KeepTouchButtons(*bound.World, bound.Actions);
		for (const gui::GuiEvent &event : interface) {
			const auto press = ButtonPressOf(*bound.World, bound.Actions, event);
			if (!press || !JsCallbackAlive(context, press->Action->Callback)) continue;
			std::string failure;
			(void)CallBoundAction(context, *press->Action, press->Report, failure);
			if (firstError.empty()) firstError = std::move(failure);
		}

		// **Null is the ordinary case on a server**, not an error: a headless
		// world ticks the same scripts and finds nothing pressed.
		const InputState *input = bound.World->Resource<InputState>();
		const auto *controllers = bound.World->Resource<scene::ControllerState>();
		const auto *touches = bound.World->Resource<scene::TouchState>();
		const auto *headset = bound.World->Resource<scene::HeadsetState>();
		if (input == nullptr && controllers == nullptr && touches == nullptr && headset == nullptr) {
			return firstError;
		}
		const auto note = [&](std::string message) {
			if (firstError.empty() && !message.empty()) {
				firstError = std::move(message);
			}
		};

		InputEdges &edges = bound.ReportedInput;
		for (const core::Name changed : edges.TakeChangedProperties(ReadInputDevices(*bound.World)))
			note(FireInputSignal(context, changed, {}));
		if (input != nullptr) edges.PrimeFocus(*input);
		const bool touched = touches != nullptr && edges.TouchPending(*touches);
		const bool moved = headset != nullptr && headset->AnyChanged();
		if ((input == nullptr || (!input->HasFrameEvents() && !edges.Pending(*input))) &&
			(controllers == nullptr || !controllers->HasFrameEvents()) && !touched && !moved) {
			return firstError;
		}

		// Decided once for the whole beat, exactly as the Luau pump does - see
		// `InterfaceHasPointer` and `InterfaceHasKeyboard` for what each means
		// and why they are two answers rather than one.
		const bool pointerTaken = InterfaceHasPointer(*bound.World, interface, input);
		const bool keyboardTaken = InterfaceHasKeyboard(*bound.World);

		// One edge's arguments: the `InputObject` and Roblox's
		// `gameProcessedEvent`. Built and freed per edge, because the object
		// carries that edge's report.
		const auto fireReport = [&](core::Name signal, const InputReport &report, bool keyTaken = false) {
			JSValue arguments[2];
			arguments[0] = MakeJsInputObject(context, report);
			arguments[1] = JS_NewBool(context, IsPointerReport(report) ? pointerTaken : keyTaken);

			note(FireInputSignal(context, signal, arguments));

			for (JSValue &argument : arguments) {
				JS_FreeValue(context, argument);
			}
		};

		// **Focus first, before the releases it caused.**
		// `input::Translator::ReleaseAll` clears every key on the frame focus is
		// lost, so this pump is also the one that reports them released - and a
		// listener that hears "you lost focus" after "W came up" has to guess
		// which of the two explains the other.
		if (input != nullptr && edges.FocusGained(*input)) {
			note(FireInputSignal(context, core::Name("WindowFocused"), {}));
		}
		if (input != nullptr && edges.FocusLost(*input)) {
			note(FireInputSignal(context, core::Name("WindowFocusReleased"), {}));
		}

		// Before the edges, because it explains them - the Luau pump's order.
		if (input != nullptr && input->WasLastSourceChanged()) {
			JSValue member = MakeJsEnumItem(
				context, core::Name("UserInputType"), core::Name(scene::Describe(input->LastSource))
			);
			note(FireInputSignal(context, core::Name("LastInputTypeChanged"), std::span(&member, 1)));
			JS_FreeValue(context, member);
		}

		// `VRService.UserCFrameChanged(type, value)`, the Luau pump's order.
		for (size_t point = 0; moved && point < scene::USER_CFRAME_COUNT; point++) {
			const auto which = static_cast<scene::UserCFrame>(point);
			if (!headset->Changed(which)) continue;
			JSValue arguments[2] = {
				MakeJsEnumItem(context, core::Name("UserCFrame"), core::Name(scene::Describe(which))),
				MakeCFrame(context, headset->Pose(which)),
			};
			note(FireInputSignal(context, core::Name("UserCFrameChanged"), std::span(arguments, 2)));
			JS_FreeValue(context, arguments[0]);
			JS_FreeValue(context, arguments[1]);
		}

		// **Edges only**, which is what a bound action means - `Begin` and `End`
		// are the two calls a handler gets, and a third every frame would make
		// every action a repeat-rate question. The same walk the Luau pump does,
		// over the same `KeyCode` order, so two worlds scripted in the two
		// languages see one sequence.
		for (size_t index = 0; input != nullptr && index < static_cast<size_t>(KeyCode::KeyboardCount);
			 index++) {
			const auto key = static_cast<KeyCode>(index);
			const bool began = edges.Began(*input, key);
			if (!began && !edges.Ended(*input, key)) {
				continue;
			}

			const InputReport report = KeyReport(key, began);
			const bool taken = keyboardTaken || edges.Typed(*input, key);
			note(RunBoundActions(context, report, taken));

			// The service's own signals, after the bound actions. **Not gated by
			// them**: `InputBegan` is a report of what happened and a claim on a
			// key does not stop it having happened, which is Roblox's split and
			// the one that lets a debug overlay watch every key regardless.
			fireReport(core::Name(began ? "InputBegan" : "InputEnded"), report, taken);
		}

		if (controllers != nullptr) {
			for (size_t slotIndex = 0; slotIndex < scene::MAX_CONTROLLERS; slotIndex++) {
				const scene::ControllerSlot &slot = controllers->Slots[slotIndex];
				if (slot.Connected != slot.PreviousConnected) {
					JSValue gamepad = MakeJsEnumItem(
						context,
						core::Name("UserInputType"),
						core::Name(
							scene::Describe(
								static_cast<scene::InputSource>(
									static_cast<uint8_t>(scene::InputSource::Gamepad1) + slotIndex
								)
							)
						)
					);
					note(FireInputSignal(
						context,
						core::Name(slot.Connected ? "GamepadConnected" : "GamepadDisconnected"),
						std::span(&gamepad, 1)
					));
					JS_FreeValue(context, gamepad);
				}
				for (size_t buttonIndex = 0;
					 buttonIndex < static_cast<size_t>(scene::ControllerButton::Count);
					 buttonIndex++) {
					const auto button = static_cast<scene::ControllerButton>(buttonIndex);
					const bool began = slot.WasPressed(button);
					if (!began && !slot.WasReleased(button)) continue;
					const InputReport report = ControllerButtonReport(slotIndex, button, began);
					note(RunBoundActions(context, report, false));
					fireReport(core::Name(began ? "InputBegan" : "InputEnded"), report);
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
					note(RunBoundActions(context, report, false));
					fireReport(core::Name("InputChanged"), report);
				}

				for (const scene::ControllerAxis axis :
					 {scene::ControllerAxis::LeftTrigger, scene::ControllerAxis::RightTrigger}) {
					const size_t index = static_cast<size_t>(axis);
					if (slot.Axes[index] == slot.PreviousAxes[index]) continue;
					const InputReport report = ControllerTriggerReport(slotIndex, slot, axis);
					note(RunBoundActions(context, report, false));
					fireReport(core::Name("InputChanged"), report);
				}
			}
		}

		// The mouse buttons.
		for (size_t index = 0; input != nullptr && index < static_cast<size_t>(scene::MouseButton::Count);
			 index++) {
			const auto button = static_cast<scene::MouseButton>(index);
			const bool began = edges.Began(*input, button);
			if (!began && !edges.Ended(*input, button)) {
				continue;
			}

			const InputReport report = ButtonReport(*input, button, began);
			note(RunBoundActions(context, report, pointerTaken));
			fireReport(core::Name(began ? "InputBegan" : "InputEnded"), report);
		}

		// **`InputChanged`, over the two things this engine can report
		// changing.** Exact compares against zero and not an epsilon: both fields
		// are written by the translator as a sum of integer SDL deltas and cleared
		// to a literal zero every frame, so a compare answers exactly the question
		// - and an epsilon would swallow the one-pixel move a slow drag is made
		// of.
		if (input != nullptr && (input->MouseDelta.X != 0.0f || input->MouseDelta.Y != 0.0f)) {
			const InputReport report = MotionReport(*input);
			note(RunBoundActions(context, report, pointerTaken));
			fireReport(core::Name("InputChanged"), report);
		}

		if (input != nullptr && input->WheelDelta != 0.0f) {
			const InputReport report = WheelReport(*input);
			note(RunBoundActions(context, report, pointerTaken));
			fireReport(core::Name("InputChanged"), report);
		}

		// Touches, read from the ring in the order the fingers moved, as the Luau
		// pump reads them.
		if (touched) {
			const uint64_t until = edges.TouchUntil(*touches);
			for (uint64_t index = edges.TouchFrom(*touches); index < until; index++) {
				const scene::TouchEvent &event = touches->At(index);
				const bool processed = TouchTaken(*bound.World, event);
				switch (event.Kind) {
				case scene::TouchEventKind::Started:
				case scene::TouchEventKind::Moved:
				case scene::TouchEventKind::Ended: {
					const InputReport report = TouchReport(event);
					note(RunBoundActions(context, report, processed));
					const bool began = event.Kind == scene::TouchEventKind::Started;
					const bool ended = event.Kind == scene::TouchEventKind::Ended;
					JSValue arguments[2];
					arguments[0] = MakeJsInputObject(context, report);
					arguments[1] = JS_NewBool(context, processed);
					note(FireInputSignal(
						context,
						core::Name(
							began	? "InputBegan"
							: ended ? "InputEnded"
									: "InputChanged"
						),
						arguments
					));
					note(FireInputSignal(
						context,
						core::Name(
							began	? "TouchStarted"
							: ended ? "TouchEnded"
									: "TouchMoved"
						),
						arguments
					));
					for (JSValue &argument : arguments)
						JS_FreeValue(context, argument);
					break;
				}
				default: {
					const auto fire = [&](core::Name signal, std::vector<JSValue> arguments) {
						note(FireInputSignal(context, signal, arguments));
						for (JSValue &argument : arguments)
							JS_FreeValue(context, argument);
					};
					fire(TouchSignalOf(event.Kind), GestureArguments(context, event, processed));
					if (event.Kind == scene::TouchEventKind::Tap)
						fire(
							core::Name("TouchTapInWorld"),
							{MakeVector2(context, event.Position), JS_NewBool(context, processed)}
						);
					break;
				}
				}
			}
			edges.TouchRead = until;
		}

		if (input != nullptr) edges.Report(*input);
		return firstError;
	}
}
