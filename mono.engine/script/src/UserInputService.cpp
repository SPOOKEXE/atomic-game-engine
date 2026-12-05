// `UserInputService`'s surface, in neither language.
//
// **Split out of `InputServices.cpp` at v0.18, which held three jobs.** That
// file was this service, `ContextActionService` and the Luau input pump in one
// translation unit - so a surface that names no VM was compiled against
// `<lua.h>`, and the pump that fires its signals sat under a heading rather than
// behind a file name. `LuauInput.cpp` is the pump and `JsInput.cpp` is its twin;
// what is left here is the methods, the properties and the signal
// rows, every one of which both languages install from this one description.
//
// **The tag is the single Luau fact still in the file, and it is a number.**
// `ServiceProperty` makes the service a userdata in Luau to defeat `safeenv`'s
// `GETIMPORT` caching - `LuauTags.hpp` carries that argument - so this names
// `TAG_INPUT_SERVICE` and includes nothing else of that VM's.
//
// @tier L9 · shared
// @since v0.16

#include <engine/core/Log.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Services.hpp>
#include <engine/scene/characters/Device.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/script/Actions.hpp>
#include <engine/script/LuauTags.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/ServiceSurface.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace engine::script {

	namespace {
		using scene::InputState;
		using scene::KeyCode;
		using scene::MouseBehavior;
		using scene::MouseButton;

		// Where `UserInputService`'s method table lives, since the service is a
		// userdata and a userdata has no fields.
		//
		// **One constant on the surface, read by the generic `__index`.**
		// `UserInputServiceSurface` sets it and `LuauServiceIndex` reads it back
		// off the same surface, so the install and the lookup cannot name
		// different keys - which they could while each service wrote its own
		// metamethod.
		constexpr const char *INPUT_METHODS_KEY = "engine.userinput.methods";

		// **Written once since v0.16, which is what a property list bought.**
		// Every method below is a `ScriptMethod` and every property a
		// `ServiceProperty`, so both VMs install this service from the one
		// description in `UserInputServiceSurface` - where Luau built it from six
		// `lua_CFunction`s and a chain of `if (field == ...)` and JavaScript could
		// not build it at all. See `ServiceProperty`.

		// This call's input state, or null on a world nobody writes input to.
		//
		// The neutral twin of `StateOf` above, which the pump still needs because
		// it runs with no call in flight.
		const InputState *InputOf(ScriptCall &call) {
			return call.World().Resource<InputState>();
		}

		const scene::ControllerState *ControllersOf(ScriptCall &call) {
			return call.World().Resource<scene::ControllerState>();
		}

		bool ReadGamepadSlot(ScriptCall &call, size_t argument, size_t &slot) {
			core::Name member;
			if (!call.ReadEnum(argument, core::Name("UserInputType"), member)) return false;
			size_t ordinal = 0;
			if (!ecs::EnumTable::OrdinalOf(core::Name("UserInputType"), member, ordinal) ||
				ordinal < static_cast<size_t>(scene::InputSource::Gamepad1) ||
				ordinal > static_cast<size_t>(scene::InputSource::Gamepad8))
				return false;
			slot = ordinal - static_cast<size_t>(scene::InputSource::Gamepad1);
			return true;
		}

		// `UserInputService:IsKeyDown(Enum.KeyCode.Space)`
		//
		// **Takes an `EnumItem` or a string**, which is the same latitude a
		// property with `PropertyType::Enum` gives: `part.AlphaMode = "Transparency"` is
		// what a migrating script already contains, and refusing it here would
		// make input the one surface that is stricter than the rest.
		void IsKeyDown(ScriptCall &call) {
			core::Name member;
			if (!call.ReadEnum(0, core::Name("KeyCode"), member)) {
				call.Raise("IsKeyDown expects an Enum.KeyCode");
			}

			const InputState *input = InputOf(call);
			call.ReturnBoolean(input != nullptr && input->IsKeyDown(scene::KeyFromName(member.Text())));
		}

		void IsMouseButtonPressed(ScriptCall &call) {
			core::Name member;
			if (!call.ReadEnum(0, core::Name("UserInputType"), member)) {
				call.Raise("IsMouseButtonPressed expects an Enum.UserInputType");
			}

			// **`Enum.UserInputType` names three sources that are not buttons**
			// since `InputObject` needed to say where an event came from, and
			// "is `MouseMovement` pressed" is a question with no answer. False
			// rather than a cast past the end of the button bits, which would
			// have read whichever bit the arithmetic landed on.
			size_t ordinal = 0;
			const bool known = ecs::EnumTable::OrdinalOf(core::Name("UserInputType"), member, ordinal) &&
							   ordinal < static_cast<size_t>(MouseButton::Count);

			const InputState *input = InputOf(call);
			call.ReturnBoolean(
				input != nullptr && known && input->IsButtonDown(static_cast<MouseButton>(ordinal))
			);
		}

		// `UserInputService:GetMouseLocation()` - a `Vector2` in pixels.
		void GetMouseLocation(ScriptCall &call) {
			const InputState *input = InputOf(call);
			call.ReturnVector2(input == nullptr ? core::Vector2{} : input->MousePosition);
		}

		// `UserInputService:GetMouseDelta()` - how far it moved since the last
		// rendered frame, scaled by `MouseDeltaSensitivity`.
		//
		// **Roblox's spelling, and the value a locked pointer needs.** See
		// `InputState::MouseDelta`: under `LockCenter` the position does not
		// change and only this does. `FrameMouseDelta` rather than the last
		// write's delta, so a camera turning once per frame loses no motion when
		// input is written more often than frames are drawn.
		void GetMouseDelta(ScriptCall &call) {
			const InputState *input = InputOf(call);
			call.ReturnVector2(
				input == nullptr ? core::Vector2{} : input->FrameMouseDelta * input->MouseDeltaSensitivity
			);
		}

		// `UserInputService:GetLastInputType()` - which device spoke last.
		//
		// **The poll beside `LastInputTypeChanged`'s edge**, which is the pair
		// Roblox offers and the pair a place actually needs: the signal is when to
		// swap the prompts and this is what to swap them to on the frame a menu
		// opens, where no edge is coming.
		//
		// **`Keyboard` on a world with no input state**, which is the same answer
		// a world that has one but has never been touched gives - see
		// `InputState::LastSource` for why there is no `None` member to report
		// instead.
		void GetLastInputType(ScriptCall &call) {
			const InputState *input = InputOf(call);
			const scene::InputSource source =
				input == nullptr ? scene::InputSource::Keyboard : input->LastSource;
			call.ReturnEnum(core::Name("UserInputType"), core::Name(scene::Describe(source)));
		}

		// `UserInputService:GetKeysPressed()` - every key down now.
		//
		// **A list of `EnumItem`s rather than of strings**, so what comes out is
		// what `IsKeyDown` takes. A surface whose getter and setter disagree about
		// a type is the round trip a property owes and a service owes equally.
		void GetKeysPressed(ScriptCall &call) {
			const InputState *input = InputOf(call);
			if (input == nullptr) {
				call.ReturnEnums(core::Name("KeyCode"), {});
				return;
			}

			// In `KeyCode` order, which is the order both pumps walk - so what a
			// script polls and what it is delivered agree about sequence.
			std::vector<core::Name> pressed;
			for (size_t index = 0; index < static_cast<size_t>(KeyCode::Count); index++) {
				const auto key = static_cast<KeyCode>(index);
				if (input->IsKeyDown(key)) {
					pressed.push_back(core::Name(scene::Describe(key)));
				}
			}
			call.ReturnEnums(core::Name("KeyCode"), pressed);
		}

		// `UserInputService:GetMouseButtonsPressed()` - every button down now.
		//
		// **A list of `InputObject`s and not of `EnumItem`s**, which is Roblox's
		// shape and is the useful one: the object carries where the pointer was
		// as well as which button it is, so a handler that wants both does not
		// have to ask twice and risk the two disagreeing. It is also why this is
		// not simply `GetKeysPressed` with a different loop - that one answers
		// with what `IsKeyDown` takes, and this one answers with what
		// `InputBegan` delivers.
		void GetMouseButtonsPressed(ScriptCall &call) {
			const InputState *input = InputOf(call);
			if (input == nullptr) {
				call.ReturnInputObjects({});
				return;
			}

			std::vector<InputReport> down;
			for (size_t index = 0; index < static_cast<size_t>(MouseButton::Count); index++) {
				const auto button = static_cast<MouseButton>(index);
				if (!input->IsButtonDown(button)) {
					continue;
				}

				// `Begin` for a held button, which is what Roblox reports here:
				// the state of a button that is down is the one it went down in.
				down.push_back(ButtonReport(*input, button, true));
			}
			call.ReturnInputObjects(down);
		}

		void GetConnectedGamepads(ScriptCall &call) {
			std::vector<core::Name> connected;
			if (const auto *controllers = ControllersOf(call); controllers != nullptr) {
				for (size_t slot = 0; slot < scene::MAX_CONTROLLERS; slot++) {
					if (controllers->Slots[slot].Connected) {
						connected.emplace_back(
							scene::Describe(
								static_cast<scene::InputSource>(
									static_cast<uint8_t>(scene::InputSource::Gamepad1) + slot
								)
							)
						);
					}
				}
			}
			call.ReturnEnums(core::Name("UserInputType"), connected);
		}

		void GetSupportedGamepadKeyCodes(ScriptCall &call) {
			size_t slot = 0;
			if (!ReadGamepadSlot(call, 0, slot)) {
				call.Raise(
					"GetSupportedGamepadKeyCodes expects Enum.UserInputType.Gamepad1 through Gamepad8"
				);
			}
			(void)slot;
			std::vector<core::Name> keys;
			for (size_t index = 0; index < static_cast<size_t>(scene::ControllerButton::Count); index++) {
				keys.emplace_back(scene::Describe(scene::KeyOf(static_cast<scene::ControllerButton>(index))));
			}
			keys.emplace_back("Thumbstick1");
			keys.emplace_back("Thumbstick2");
			call.ReturnEnums(core::Name("KeyCode"), keys);
		}

		void IsGamepadButtonDown(ScriptCall &call) {
			size_t slot = 0;
			core::Name member;
			if (!ReadGamepadSlot(call, 0, slot) || !call.ReadEnum(1, core::Name("KeyCode"), member)) {
				call.Raise("IsGamepadButtonDown expects a gamepad and Enum.KeyCode");
			}
			bool down = false;
			if (const auto *controllers = ControllersOf(call);
				controllers != nullptr && controllers->Slots[slot].Connected) {
				for (size_t index = 0; index < static_cast<size_t>(scene::ControllerButton::Count); index++) {
					const auto button = static_cast<scene::ControllerButton>(index);
					if (member == core::Name(scene::Describe(scene::KeyOf(button)))) {
						down = controllers->Slots[slot].IsDown(button);
						break;
					}
				}
			}
			call.ReturnBoolean(down);
		}

		void GetGamepadState(ScriptCall &call) {
			size_t slot = 0;
			if (!ReadGamepadSlot(call, 0, slot)) {
				call.Raise("GetGamepadState expects Enum.UserInputType.Gamepad1 through Gamepad8");
			}
			std::vector<InputReport> reports;
			const auto *controllers = ControllersOf(call);
			if (controllers == nullptr || !controllers->Slots[slot].Connected) {
				call.ReturnInputObjects(reports);
				return;
			}
			const scene::ControllerSlot &controller = controllers->Slots[slot];
			for (size_t index = 0; index < static_cast<size_t>(scene::ControllerButton::Count); index++) {
				const auto button = static_cast<scene::ControllerButton>(index);
				if (controller.IsDown(button)) reports.push_back(ControllerButtonReport(slot, button, true));
			}
			reports.push_back(ControllerStickReport(slot, controller, false));
			reports.push_back(ControllerStickReport(slot, controller, true));
			reports.push_back(ControllerTriggerReport(slot, controller, scene::ControllerAxis::LeftTrigger));
			reports.push_back(ControllerTriggerReport(slot, controller, scene::ControllerAxis::RightTrigger));
			call.ReturnInputObjects(reports);
		}

		// --- the properties ----------------------------------------------------

		// Says out loud that a write onto the window was thrown away.
		//
		// **Three of this service's properties are writes travelling towards a
		// window**, and all three are dropped on a world that has no
		// `InputState` - which is the right behaviour and was the wrong silence.
		// A dedicated server is the ordinary case and has no window to obey; a
		// scene script writing one of them before its host installed the
		// resource was the bug, and it read as "the engine ignores
		// `MouseBehavior`" because nothing anywhere said the write had gone.
		//
		// **Throttled rather than once**, because the honest failure here is a
		// script setting the pointer mode every `Heartbeat` on a server: once
		// would hide how persistent it is and unthrottled would be sixty lines a
		// second. `ENGINE_WARN_EVERY` counts what it suppressed, so the number
		// says which of the two is happening.
		void ReportDroppedWindowWrite(const char *property) {
			ENGINE_WARN_EVERY(
				5.0,
				"UserInputService.{} was set on a world with no input state, and the write was dropped. "
				"A server has no window to obey; a client sets this up before its scene script runs.",
				property
			);
		}

		// `UserInputService.MouseBehavior`, read and written.
		//
		// **The one member here that travels towards the client.** A script sets
		// it, the client applies it to the window on the next frame - which is why
		// `InputState` is the seam in both directions rather than a report.
		void GetMouseBehavior(ScriptCall &call) {
			const InputState *input = InputOf(call);
			const auto behaviour = input == nullptr ? MouseBehavior::Default : input->Behaviour;
			call.ReturnEnum(
				core::Name("MouseBehavior"),
				ecs::EnumTable::MemberAt(core::Name("MouseBehavior"), static_cast<size_t>(behaviour))
			);
		}

		void SetMouseBehavior(ScriptCall &call) {
			core::Name member;
			if (!call.ReadEnum(0, core::Name("MouseBehavior"), member)) {
				call.Raise("MouseBehavior expects an Enum.MouseBehavior");
			}

			size_t ordinal = 0;
			if (!ecs::EnumTable::OrdinalOf(core::Name("MouseBehavior"), member, ordinal)) {
				call.Raise("unknown MouseBehavior");
			}

			// **Dropped on a world with no input state rather than creating
			// one**, which is the opposite of `SoundService.Volume` and is right
			// for the opposite reason: the presence of an `InputState` is how a
			// world says somebody is looking at it, so minting one here would
			// have a script on a dedicated server declare a window that does not
			// exist - where an `AudioState` has no such meaning.
			//
			// **Said out loud since v0.19.** See `ReportDroppedWindowWrite`: the
			// drop is correct and the silence was not.
			if (auto *input = call.World().ResourceMutable<InputState>()) {
				input->Behaviour = static_cast<MouseBehavior>(ordinal);
				return;
			}
			ReportDroppedWindowWrite("MouseBehavior");
		}

		// `UserInputService.MouseIconEnabled`, read and written.
		//
		// **The second member travelling towards the window, and separate from
		// `MouseBehavior` because Roblox's two are.** An inventory screen wants
		// the pointer drawn while the camera stays locked, and a cutscene wants it
		// gone while the pointer still moves freely; one enum could spell neither.
		//
		// **True on a world with no input state**, which is what "is the pointer
		// drawn" answers on a server: nothing is drawing one, and reporting the
		// default beats reporting that somebody hid it.
		void GetMouseIconEnabled(ScriptCall &call) {
			const InputState *input = InputOf(call);
			call.ReturnBoolean(input == nullptr || input->MouseIconEnabled);
		}

		void SetMouseIconEnabled(ScriptCall &call) {
			// Dropped on a world with no input state and reported, for
			// `SetMouseBehavior`'s reason: minting one would have a script
			// declare a window that is not there.
			const bool wanted = call.OptionalBoolean(0, true);
			if (auto *input = call.World().ResourceMutable<InputState>()) {
				input->MouseIconEnabled = wanted;
				return;
			}
			ReportDroppedWindowWrite("MouseIconEnabled");
		}

		// `UserInputService.MouseDeltaSensitivity`, read and written. Stored on
		// `InputState` beside the pointer mode, and applied by `GetMouseDelta`.
		void GetMouseDeltaSensitivity(ScriptCall &call) {
			const InputState *input = InputOf(call);
			call.ReturnNumber(input == nullptr ? 1.0 : static_cast<double>(input->MouseDeltaSensitivity));
		}

		void SetMouseDeltaSensitivity(ScriptCall &call) {
			const auto scale = static_cast<float>(call.AsNumber(0));
			if (auto *input = call.World().ResourceMutable<InputState>()) {
				input->MouseDeltaSensitivity = std::isfinite(scale) ? std::max(scale, 0.0f) : 1.0f;
				return;
			}
			ReportDroppedWindowWrite("MouseDeltaSensitivity");
		}

		// `UserInputService:GetFocusedTextBox()` - the box being typed into, or
		// nil.
		//
		// **Read from the world rather than counted from the focus signals**,
		// which is the same rule every other member here keeps: `gui::Focus` is
		// the one door a focus change goes through and
		// `GuiServiceState::FocusedTextBox` is where it rests, so this is a
		// lookup rather than a tally a missed event could put out of step.
		//
		// Nil for a world with no `GuiService`, for a box that has since been
		// destroyed, and for the ordinary case of nobody typing - see
		// `gui::FocusedTextBox`, which validates the handle rather than trusting
		// it.
		void GetFocusedTextBox(ScriptCall &call) {
			call.ReturnInstance(gui::FocusedTextBox(call.World()));
		}

		// **An emulated device answers for the hardware.** Studio's device
		// emulator sets `scene::DeviceProfile` on a played world, and then a
		// phone has no keyboard even though the author's desk does. Null on
		// real hardware, where each getter below falls back to the resources.
		const scene::DeviceProfile *DeviceOf(ScriptCall &call) {
			return scene::EmulatedDevice(call.World());
		}

		// `UserInputService.KeyboardEnabled`.
		//
		// True on anything with a window and false headless, which is what "is
		// there a keyboard" actually asks. A world with no input state is a world
		// nobody is typing at.
		void GetKeyboardPresent(ScriptCall &call) {
			const scene::DeviceProfile *device = DeviceOf(call);
			call.ReturnBoolean(
				device != nullptr ? device->Has(scene::DeviceInput::Keyboard) : InputOf(call) != nullptr
			);
		}

		// `UserInputService.MouseEnabled`, on the same rule.
		void GetMousePresent(ScriptCall &call) {
			const scene::DeviceProfile *device = DeviceOf(call);
			call.ReturnBoolean(
				device != nullptr ? device->Has(scene::DeviceInput::Mouse) : InputOf(call) != nullptr
			);
		}

		// `UserInputService.GamepadEnabled`: a pad is connected, or the
		// emulated device is one that has a pad.
		void GetGamepadPresent(ScriptCall &call) {
			const scene::DeviceProfile *device = DeviceOf(call);
			if (device != nullptr && device->Has(scene::DeviceInput::Gamepad)) {
				call.ReturnBoolean(true);
				return;
			}
			const auto *controllers = ControllersOf(call);
			call.ReturnBoolean(controllers != nullptr && controllers->AnyConnected());
		}

		// `UserInputService.TouchEnabled`: the host found a touch screen, or a
		// finger has landed. False headless and on a world with no touch row.
		// An emulated device decides outright.
		void GetTouchPresent(ScriptCall &call) {
			if (const scene::DeviceProfile *device = DeviceOf(call)) {
				call.ReturnBoolean(device->Has(scene::DeviceInput::Touch));
				return;
			}
			const auto *touches = call.World().Resource<scene::TouchState>();
			call.ReturnBoolean(touches != nullptr && touches->Enabled);
		}

		// `UserInputService.VREnabled`: a headset is offered and tracking. The
		// same answer as `VRService.VREnabled`.
		void GetHeadsetPresent(ScriptCall &call) {
			const scene::DeviceProfile *device = DeviceOf(call);
			const bool offered = device == nullptr || device->Has(scene::DeviceInput::Headset);
			call.ReturnBoolean(offered && call.World().Resource<scene::HeadsetState>() != nullptr);
		}

		// `AccelerometerEnabled` and `GyroscopeEnabled`.
		//
		// **Present and false, which is better than absent.** Roblox scripts
		// branch on these, and a missing property raises where a false one takes
		// the other branch. There is no sensor adapter, so the answer is a
		// constant and saying so is the honest version of not having one.
		void GetNoSuchDevice(ScriptCall &call) {
			call.ReturnBoolean(false);
		}

		// --- what this service deliberately does not have ---------------------
		//
		// **An absent member is better than one that does nothing**, which is the
		// rule `SoundService.cpp` states at length and `HttpService.cpp` one door
		// along: a member that exists looks decided, so a script author writes
		// against it and finds out later that it was never going to work. A
		// property that answers a *constant* is the exception and the two above
		// are it - a place branches on `GyroscopeEnabled` to pick a control
		// scheme, and a false answer is true.
		//
		// What is missing, and what each would need first:
		//
		// - **`TouchLongPress`, `TouchRotate`, `TouchSwipe` and `TouchPan`.**
		//   `input::Translator` recognises taps and pinches; these four need
		//   their own thresholds there before a signal here could fire.
		//
		// - **`TextBoxFocused` and `TextBoxFocusReleased`**, which are the
		//   service-wide twins of the pair a `TextBox` now carries. Not absent
		//   for want of the fact - `gui::EventKind::Focused` is exactly it - but
		//   because these two are `SignalKind::Input` rows fired by
		//   `PumpInput` from `scene::InputState`, and a focus change arrives at
		//   the *other* pump, through `DeliverGuiEvents`, carrying the element it
		//   is about. Firing an instance-subject event from a world-subject row
		//   would put the two pumps in one another's business for a signal whose
		//   own version already reaches a script. Worth adding when something
		//   wants to hear about focus without holding the box.
		//
		// - **`MouseIcon`.** A cursor *image* is an asset the renderer would have
		//   to hand SDL as a surface, and nothing in `render` produces one.
		//   `MouseIconEnabled` is here because hiding a cursor needs no image.
		//
		// - **`GetStringForKeyCode`, `GetKeyCodeFromString`.** What is printed on
		//   a key is a keyboard *layout* question - `SDL_GetKeyName` answers it and
		//   lives at L12 where this is L9, so the answer would have to come to rest
		//   in `scene::InputState` as a table that changes when the player switches
		//   layout. Worth doing when something asks; nothing has.
		//
		// - **`GetDeviceAcceleration`, `GetDeviceGravity`, `GetDeviceRotation`,
		//   `VREnabled`'s methods.** No sensors and no headset, which is what the
		//   three constant properties above already say.
	}

	const ServiceSurface &UserInputServiceSurface() {
		static constexpr std::array<ServiceMethod, 12> METHODS{{
			{"IsKeyDown", IsKeyDown},
			{"IsMouseButtonPressed", IsMouseButtonPressed},
			{"GetMouseLocation", GetMouseLocation},
			{"GetMouseDelta", GetMouseDelta},
			{"GetKeysPressed", GetKeysPressed},
			{"GetMouseButtonsPressed", GetMouseButtonsPressed},
			{"GetLastInputType", GetLastInputType},
			{"GetFocusedTextBox", GetFocusedTextBox},
			{"GetConnectedGamepads", GetConnectedGamepads},
			{"GetGamepadState", GetGamepadState},
			{"GetSupportedGamepadKeyCodes", GetSupportedGamepadKeyCodes},
			{"IsGamepadButtonDown", IsGamepadButtonDown},
		}};

		// **Ten properties, three of them writable.** The seven read-only rows
		// carry a null setter, which both languages turn into a refusal naming
		// the member rather than into a write that goes nowhere.
		static constexpr std::array<ServiceProperty, 10> PROPERTIES{{
			{"MouseBehavior", GetMouseBehavior, SetMouseBehavior},
			{"MouseIconEnabled", GetMouseIconEnabled, SetMouseIconEnabled},
			{"MouseDeltaSensitivity", GetMouseDeltaSensitivity, SetMouseDeltaSensitivity},
			{"KeyboardEnabled", GetKeyboardPresent, nullptr},
			{"MouseEnabled", GetMousePresent, nullptr},
			{"GamepadEnabled", GetGamepadPresent, nullptr},
			{"TouchEnabled", GetTouchPresent, nullptr},
			{"VREnabled", GetHeadsetPresent, nullptr},
			{"AccelerometerEnabled", GetNoSuchDevice, nullptr},
			{"GyroscopeEnabled", GetNoSuchDevice, nullptr},
		}};

		// **One `SignalKind` told apart by name**, exactly as
		// `GetAttributeChangedSignal` reuses `PropertyChanged` - see
		// `ServiceSignal::Property`. The subject is `NULL_ENTITY` because these
		// are the world's edges and not any instance's, and both pumps fire the
		// row whose name matches.
		//
		// The five touch signals fire from `scene::TouchState`'s ring: a
		// finger's `InputObject` for the first three, Roblox's position lists
		// for `TouchTap` and `TouchPinch`.
		static constexpr std::array<ServiceSignal, 13> SIGNALS{{
			{"InputBegan", SignalKind::Input, "InputBegan"},
			{"InputEnded", SignalKind::Input, "InputEnded"},
			{"InputChanged", SignalKind::Input, "InputChanged"},
			{"GamepadConnected", SignalKind::Input, "GamepadConnected"},
			{"GamepadDisconnected", SignalKind::Input, "GamepadDisconnected"},
			{"WindowFocused", SignalKind::Input, "WindowFocused"},
			{"WindowFocusReleased", SignalKind::Input, "WindowFocusReleased"},
			{"LastInputTypeChanged", SignalKind::Input, "LastInputTypeChanged"},
			{"TouchStarted", SignalKind::Input, "TouchStarted"},
			{"TouchMoved", SignalKind::Input, "TouchMoved"},
			{"TouchEnded", SignalKind::Input, "TouchEnded"},
			{"TouchTap", SignalKind::Input, "TouchTap"},
			{"TouchPinch", SignalKind::Input, "TouchPinch"},
		}};

		static const ServiceSurface SURFACE = [] {
			ServiceSurface surface;
			surface.Name = "UserInputService";
			surface.Methods = METHODS;
			surface.Properties = PROPERTIES;
			surface.Signals = SIGNALS;

			// Luau binds live service properties through a userdata.
			surface.Tag = TAG_INPUT_SERVICE;
			surface.MethodsKey = INPUT_METHODS_KEY;
			return surface;
		}();
		return SURFACE;
	}
}
