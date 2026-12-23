#pragma once

// Emulated input, and one world's queue of it.
//
// A control tool and a script ask for the same few things: a click, a key, a
// finger. The host turns each into the event its platform would have sent and
// feeds it to the input adapter it already has. These are the requests, and
// `AutomationState` is where the scripts of a world leave theirs for the host.
//
// @tier L7 · shared

#include <engine/core/types/Vector2.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/characters/Input.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace engine {
	namespace ecs {
		class Store;
	}
}

namespace engine::scene {

	// What one emulated input is.
	//
	// @since v0.28
	enum class InputAutomationKind : uint8_t {
		MouseMove,
		MouseButton,
		MouseWheel,
		Key,
		Text,
		// `Code` is a button from `ButtonA` to `DPadRight`.
		GamepadButton,
		// `Code` is `Thumbstick1`, `Thumbstick2`, `ButtonL2` or `ButtonR2`, and the
		// position is X and Y.
		GamepadAxis,
	};

	// Whether an emulated button or key is a complete click, a press or a release.
	//
	// @since v0.28
	enum class InputAutomationState : uint8_t {
		Click,
		Down,
		Up,
	};

	// One validated emulated input.
	//
	// @since v0.28
	struct InputAutomationEvent {
		// What is being emulated.
		InputAutomationKind Kind = InputAutomationKind::MouseMove;
		// Click, press or release, for a button or a key.
		InputAutomationState State = InputAutomationState::Click;
		// The pointer, for the mouse. The value, for a stick or a trigger.
		//@{
		float X = 0.0f;
		float Y = 0.0f;
		//@}
		// Whether a pointer move is an offset from where the pointer is, which is what
		// a camera that hides the pointer turns by.
		bool Relative = false;
		// Wheel notches.
		float Wheel = 0.0f;
		// The key or gamepad control. A key may be named by `Key` instead.
		KeyCode Code = KeyCode::Unknown;
		// "left", "right" or "middle".
		std::string Button{};
		// The platform's name of a key, for a caller that has no `KeyCode`.
		std::string Key{};
		// Committed text.
		std::string Text{};
		// Modifier keys held with the event: "shift", "control", "alt", "gui".
		std::vector<std::string> Modifiers{};
	};

	// What an emulated finger does. `Tap` is a down now and an up on the host's next
	// input frame.
	//
	// @since v0.28
	enum class TouchAutomationPhase : uint8_t {
		Tap,
		Down,
		Move,
		Up,
	};

	// One validated emulated finger, in the pixels a pointer is in.
	//
	// @since v0.28
	struct TouchAutomationEvent {
		// Which finger, 0 to 9. The same number names the same finger from `Down` to
		// `Up`.
		uint32_t Finger = 0;
		TouchAutomationPhase Phase = TouchAutomationPhase::Tap;
		float X = 0.0f;
		float Y = 0.0f;
	};

	// Who asked for an input.
	//
	// @since v0.28
	struct AutomationOwner {
		// The script runtime's identity.
		uint64_t Runtime = 0;
		// The script, or none for a chunk run without one.
		ecs::Entity Script;

		bool operator==(const AutomationOwner &) const = default;
	};

	// Why an input was not taken.
	//
	// @since v0.28
	enum class AutomationRefusal : uint8_t {
		None,
		// No host plays this world: a server, or a world that is not in front.
		NoHost,
		// The person at the machine stopped automation and has not allowed it again.
		StoppedByUser,
		// The window, or this world's panel, does not have the input.
		NotFocused,
		// `MAXIMUM_AUTOMATION_QUEUE` inputs are waiting.
		QueueFull,
		// `MAXIMUM_AUTOMATION_CALLS` were asked for in this tick.
		RateLimited,
		// The point is not on the screen the world is played on.
		OutsideViewport,
		// The GUI object asked for cannot be seen.
		NotVisible,
	};

	// The refusal's stable name, as a script reads it.
	std::string_view Describe(AutomationRefusal refusal);

	// The most inputs that wait in one world.
	inline constexpr size_t MAXIMUM_AUTOMATION_QUEUE = 256;
	// The most requests one world takes in one tick.
	inline constexpr uint32_t MAXIMUM_AUTOMATION_CALLS = 64;
	// The longest hold or drag, in ticks.
	inline constexpr uint64_t MAXIMUM_AUTOMATION_TICKS = 3600;
	// The most text one request carries, in bytes.
	inline constexpr size_t MAXIMUM_AUTOMATION_TEXT = 1024;

	// One emulated input waiting for its tick.
	//
	// @since v0.28
	struct AutomationEntry {
		std::variant<InputAutomationEvent, TouchAutomationEvent> What;
		AutomationOwner Owner;
		// The first tick it may be fed after.
		uint64_t DueTick = 0;
	};

	// One control an emulated input holds down.
	//
	// @since v0.28
	struct AutomationHold {
		// The release that ends it.
		std::variant<InputAutomationEvent, TouchAutomationEvent> Release;
		AutomationOwner Owner;
	};

	// The emulated input of one world's scripts.
	//
	// Scripts queue here and the host feeds it. A press and its release are at least
	// one tick apart, so every tick sees them, and requests begin in the order they
	// were made. Never saved or sent.
	//
	// @since v0.28
	class AutomationState {
	  public:
		// --- what the host says ------------------------------------------------

		// Tells the queue what the host can do now. Anything held or waiting is
		// cancelled when the answer to a request would be a refusal.
		//
		// @param viewport The size of the screen, in the pixels a pointer is in.
		// @param blocked  Why a request is refused, or `None`.
		void Host(core::Vector2 viewport, AutomationRefusal blocked);

		// The size the host last gave.
		core::Vector2 Viewport() const {
			return Size;
		}
		// Why a request is refused now, or `None`.
		AutomationRefusal Blocked() const {
			return Refused;
		}

		// Takes the inputs that are due, in order, and remembers what they hold. Never a
		// press together with its own release: call it once per input frame.
		//
		// @param tick The tick the world has finished.
		std::vector<AutomationEntry> TakeDue(uint64_t tick);

		// Moves each time everything was let go at once, so that a host can drop what
		// its adapter holds.
		uint64_t Cancels() const {
			return CancelCount;
		}
		// Moves each time the host has to take back everything at once: with every
		// cancel, and when the scripts that held it have ended.
		uint64_t Withdrawals() const {
			return CancelCount + EndedCount;
		}
		// Why the last cancel happened, or empty.
		std::string_view CancelReason() const {
			return LastReason;
		}

		// --- what scripts ask --------------------------------------------------

		// Whether a request made at this tick would be taken. Counts it when so.
		AutomationRefusal Admit(uint64_t tick, size_t entries);

		// Queues a run of inputs on one control. Each step is due `Offset` ticks
		// after the first, which starts as soon as the control is free and every
		// earlier request of the owner has begun.
		//
		// @param lane Which control: requests on one lane never overlap.
		// @param rest Ticks after the last step before the lane is free again.
		struct Step {
			uint64_t Offset = 0;
			std::variant<InputAutomationEvent, TouchAutomationEvent> What;
		};
		void Queue(
			std::string_view lane,
			std::vector<Step> steps,
			uint64_t rest,
			uint64_t tick,
			AutomationOwner owner
		);

		// Forgets what an owner has waiting and releases what it holds.
		void Release(AutomationOwner owner, uint64_t tick);

		// The same for scripts that have ended, whose input nobody finished: the host
		// takes back what they held, which cancels an action where a release would
		// complete it. While another script holds something too, it is a release.
		//@{
		void ReleaseScript(AutomationOwner owner, uint64_t tick);
		void ReleaseRuntime(uint64_t runtime, uint64_t tick);
		void ReleaseMissing(const ecs::Store &store, uint64_t tick);
		//@}

		// Forgets everything at once. The host lets go of the rest.
		void Cancel(std::string_view reason);

		// How many inputs wait, in all or for one owner.
		//@{
		size_t Waiting() const {
			return Entries.size();
		}
		size_t Waiting(AutomationOwner owner) const;
		//@}

		// What is held now, oldest first.
		const std::vector<AutomationHold> &Held() const {
			return Holds;
		}

		// The tick the last input was fed on.
		uint64_t LastFed() const {
			return FedTick;
		}

		// Whether anything is held or waiting.
		bool Active() const {
			return !Entries.empty() || !Holds.empty();
		}

		// How many inputs were fed, and how many requests were refused.
		//@{
		uint64_t Fed() const {
			return FedCount;
		}
		uint64_t RefusedRequests() const {
			return RefusedCount;
		}
		//@}

	  private:
		struct Lane {
			std::string Name;
			uint64_t Free = 0;
		};
		struct Started {
			AutomationOwner Owner;
			uint64_t Tick = 0;
		};
		template <class Matches> void ReleaseWhere(uint64_t tick, bool ended, const Matches &matches);
		void Note(const AutomationEntry &entry);

		core::Vector2 Size;
		AutomationRefusal Refused = AutomationRefusal::NoHost;
		std::vector<AutomationEntry> Entries;
		std::vector<AutomationHold> Holds;
		std::vector<Lane> Lanes;
		std::vector<Started> Starts;
		uint64_t CallTick = 0;
		uint32_t CallCount = 0;
		uint64_t CancelCount = 0;
		uint64_t EndedCount = 0;
		std::string LastReason;
		uint64_t FedCount = 0;
		uint64_t FedTick = 0;
		uint64_t RefusedCount = 0;
	};

	// The world's queue, made on first use.
	AutomationState &EnsureAutomation(ecs::Store &store);
}
