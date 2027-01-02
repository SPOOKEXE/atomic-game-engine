#pragma once

#include <engine/core/Name.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/scene/characters/Input.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace engine::script {

	// Everything `UserInputService`'s properties answer, read in one place so a
	// getter and its changed signal cannot disagree.
	//
	// @since v0.27
	struct InputDevices {
		bool Keyboard = false;
		bool Mouse = false;
		bool Touch = false;
		bool Gamepad = false;
		bool Headset = false;
		bool MouseIcon = true;
		scene::MouseBehavior Behaviour = scene::MouseBehavior::Default;
		float MouseDeltaSensitivity = 1.0f;
		// An `Enum.PreferredInput` member: the kind of device last used, among
		// the ones this machine has.
		std::string_view Preferred = "KeyboardAndMouse";

		bool operator==(const InputDevices &) const = default;
	};

	// Reads a world's input devices. An emulated `scene::DeviceProfile` answers
	// for the hardware.
	InputDevices ReadInputDevices(const ecs::Store &store);

	// The `SignalKind::Input` row `UserInputService:GetPropertyChangedSignal`
	// connects to for one property.
	core::Name InputPropertySignal(std::string_view property);

	// The keys, mouse buttons, pads and window focus a script runtime last reported.
	//
	// Scripts pump input once per tick, while hosts write `InputState` once per
	// frame and roll `Previous` each time. Frames outnumber ticks, so an edge
	// taken as `Down` against `Previous` is lost whenever the frame it happened
	// on ran no tick. Taking edges against what this runtime last reported
	// cannot lose one: a key held across several frames still begins once,
	// on the first pump that sees it.
	struct InputEdges {
		scene::KeyBits Seen;
		uint8_t SeenButtons = 0;

		// Which of `Seen` a `TextBox` took, kept until the key comes up so its
		// `InputEnded` is taken too.
		scene::KeyBits SeenTyping;

		// Focus last reported. A runtime's first pump primes it from the host's
		// previous frame, so its first edge is the host's own.
		bool SeenFocused = true;
		bool FocusPrimed = false;

		// Called by a pump before it asks anything else of `input`.
		void PrimeFocus(const scene::InputState &input) {
			if (FocusPrimed) return;
			FocusPrimed = true;
			SeenFocused = input.PreviousFocused;
		}

		// How far into `TouchState`'s ring this runtime has read. Set to the
		// ring's count the first time a runtime sees one, so a runtime started
		// late does not replay touches from before it existed.
		uint64_t TouchRead = 0;
		bool TouchPrimed = false;

		// Whether `touches` holds events this runtime has not reported. Primes
		// the read count on first sight.
		bool TouchPending(const scene::TouchState &touches) {
			if (!TouchPrimed) {
				TouchPrimed = true;
				TouchRead = touches.Written;
			}
			return touches.Written != TouchRead;
		}

		// The first unread event still held.
		uint64_t TouchFrom(const scene::TouchState &touches) const {
			return TouchRead > touches.Oldest() ? TouchRead : touches.Oldest();
		}

		// One past the last event this pump reports. A finger that landed and
		// lifted since the last pump keeps its lift for the next one, because the
		// element it pressed hears the press from the interface in between: a
		// button held from `InputBegan` to the service's `InputEnded` would
		// otherwise never be let go.
		uint64_t TouchUntil(const scene::TouchState &touches) const;

		// The pads as last reported, primed on the first pump. `TakeControllerEvents`
		// reads and writes them.
		//
		// arch-waiver ecs-copy: what this runtime last told scripts, which the store's
		// pads are compared with. The two differ whenever there is something to tell.
		scene::ControllerState SeenControllers;
		bool ControllersPrimed = false;

		// The input properties last reported, primed on the first pump.
		InputDevices SeenDevices;
		bool DevicesPrimed = false;

		// The `InputPropertySignal` of each property that changed since the last
		// call, and records them as reported.
		std::vector<core::Name> TakeChangedProperties(const InputDevices &devices);

		// Whether `input` holds a key, button or focus this runtime has not reported.
		bool Pending(const scene::InputState &input) const {
			if (input.Buttons != SeenButtons || input.Focused != SeenFocused) return true;
			for (size_t word = 0; word < sizeof(Seen.Words) / sizeof(Seen.Words[0]); word++)
				if ((input.Down.Words[word] | input.Typing.Words[word]) != Seen.Words[word]) return true;
			return false;
		}

		bool Began(const scene::InputState &input, scene::KeyCode key) const {
			return Held(input, key) && !Seen.Has(key);
		}
		bool Ended(const scene::InputState &input, scene::KeyCode key) const {
			return !Held(input, key) && Seen.Has(key);
		}

		// Whether this key's edge belongs to a `TextBox`, which is what its
		// `gameProcessedEvent` is. Asked per key because Return gives the
		// keyboard back on the frame it is pressed.
		bool Typed(const scene::InputState &input, scene::KeyCode key) const {
			return input.Typing.Has(key) || SeenTyping.Has(key);
		}
		bool Began(const scene::InputState &input, scene::MouseButton button) const {
			const uint8_t bit = static_cast<uint8_t>(1u << static_cast<uint8_t>(button));
			return (input.Buttons & bit) != 0 && (SeenButtons & bit) == 0;
		}
		bool Ended(const scene::InputState &input, scene::MouseButton button) const {
			const uint8_t bit = static_cast<uint8_t>(1u << static_cast<uint8_t>(button));
			return (input.Buttons & bit) == 0 && (SeenButtons & bit) != 0;
		}

		// `UserInputService.WindowFocused` and `WindowFocusReleased`.
		bool FocusGained(const scene::InputState &input) const {
			return input.Focused && !SeenFocused;
		}
		bool FocusLost(const scene::InputState &input) const {
			return !input.Focused && SeenFocused;
		}

		static bool Held(const scene::InputState &input, scene::KeyCode key) {
			return input.Down.Has(key) || input.Typing.Has(key);
		}

		// Records `input` as reported. Called once the pump has fired.
		void Report(const scene::InputState &input) {
			for (size_t word = 0; word < sizeof(Seen.Words) / sizeof(Seen.Words[0]); word++) {
				const uint64_t typing = input.Typing.Words[word];
				Seen.Words[word] = input.Down.Words[word] | typing;
				SeenTyping.Words[word] = (SeenTyping.Words[word] | typing) & Seen.Words[word];
			}
			SeenButtons = input.Buttons;
			SeenFocused = input.Focused;
		}
	};
}
