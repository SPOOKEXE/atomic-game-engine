#pragma once

// Which finger has which control of the screen, and what the others do.
//
// A finger belongs to whatever it landed on until it lifts: something the interface
// shows in front, a control of the map's `touch` rows, or nothing. A finger of nothing
// is **free**, and only free fingers make gestures, so a thumb on a stick and a finger
// on the camera are not a pinch.
//
// What comes out is a list of changes for `InputActions` to put into the events of the
// tick. Nothing here knows a device, a store or a clock but the tick's.
//
// @tier L8 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/inputactions/Control.hpp>
#include <engine/inputactions/Device.hpp>
#include <engine/inputactions/TouchLayout.hpp>
#include <engine/inputactions/Value.hpp>
#include <engine/scene/characters/Input.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::inputactions {

	// What makes a gesture of a free finger. Lengths are in points. How long a tap and a
	// hold take is the input translator's, so `UserInputService` says the same.
	//@{
	inline constexpr float TOUCH_TRAVEL = 12.0f;
	inline constexpr float SWIPE_TRAVEL = 60.0f;
	inline constexpr uint64_t SWIPE_TICKS = 24;
	inline constexpr float MINIMUM_PINCH_GAP = 8.0f;
	//@}

	// Where the interface has drawn a button, when it has.
	//
	// @since v0.28
	struct DrawnTouchButton {
		// Its corners on the screen.
		//@{
		core::Vector2 Low;
		core::Vector2 High;
		//@}
		// Whether it is shown.
		bool Visible = true;
	};

	// What the interface says when a finger lands.
	//
	// @since v0.28
	struct TouchInterface {
		// Whether something in front of the controls takes a finger at a point.
		std::function<bool(const core::Vector2 &)> Takes;
		// Where a button of this name is drawn. A game may have moved it.
		std::function<std::optional<DrawnTouchButton>(std::string_view)> Drawn;
	};

	// What a script asks of the controls.
	//
	// @since v0.28
	struct TouchOptions {
		// Whether they are there. Something has to draw them, so they wait for it.
		bool Enabled = false;
		// Keeps a stick in its place, though it has an area.
		bool FixedSticks = false;
		// Controls that are not there for now, by name.
		std::vector<std::string> Hidden;

		// Whether two are the same.
		bool operator==(const TouchOptions &) const = default;
	};

	// One control as it is now.
	//
	// @since v0.28
	struct TouchControlState {
		// The row of the map.
		TouchControlDefinition Definition;
		// `Definition::Action`, ready to look up.
		core::Name Action;
		// Where it is.
		PlacedTouchControl Place;
		// Whether its action is live, and whether a finger can use it.
		//@{
		bool Live = false;
		bool Shown = false;
		//@}
		// How many fingers it has. A stick has one.
		uint8_t Fingers = 0;
		// Where a held stick's centre is.
		core::Vector2 Origin;
		// How far a stick is pushed, up positive.
		core::Vector2 Value;
	};

	// One change to put into the events.
	//
	// @since v0.28
	struct TouchChange {
		// The place of the control in `TouchSurface::Controls`, or `NO_CONTROL` for a gesture.
		uint8_t Control = 0xff;
		// The touch device's control, for a gesture.
		ControlId Gesture;
		// What happened to it.
		PhysicalEventKind Kind = PhysicalEventKind::Value;
		// Its value.
		ActionValue Value;
	};

	// The fingers of one touch screen.
	//
	// @since v0.28
	class TouchSurface {
	  public:
		// `TouchChange::Control` for a gesture.
		static constexpr uint8_t NO_CONTROL = 0xff;

		// Takes over the rows of a map. Fingers let go of what they had.
		void SetControls(std::span<const TouchControlDefinition> rows);

		// Takes over what a script asks. A finger that landed on a control before it was
		// there gets it now, so the touch that brings the controls up counts.
		void SetOptions(TouchOptions options);

		// Lays the controls out, and says which are of a live action. One that goes away
		// lets go of its fingers.
		void Update(const TouchScreen &screen, const std::function<bool(core::Name)> &live);

		// Takes one event of the touch row.
		//
		// @param tick The last tick sampled.
		void Take(const scene::TouchEvent &event, const TouchInterface &front, uint64_t tick);

		// Lets go of everything. A finger that is still down does nothing until it lifts.
		void ReleaseAll();
		// The same, for fingers whose lift was missed.
		void ForgetFingers();

		// Everything that changed since the last call, in order. Valid until the next one.
		std::span<const TouchChange> TakeChanges();

		// Every control, in the map's order.
		std::span<const TouchControlState> Controls() const {
			return Rows;
		}
		// The screen they are laid out on.
		const TouchScreen &Screen() const {
			return Laid;
		}
		// What a script asked for.
		const TouchOptions &Options() const {
			return Asked;
		}

		// Whether a finger is or was a control's. A few that lifted are remembered, because
		// a script hears of a finger after this does.
		bool Owns(uint32_t contact) const;

	  private:
		struct Finger {
			uint32_t Contact = 0;
			core::Vector2 Start;
			core::Vector2 Position;
			uint64_t Tick = 0;
			uint8_t Control = NO_CONTROL;
			// Something in front has it, or what it had went away.
			bool Taken = false;
			bool Travelled = false;
			// No other free finger was down with it.
			bool Alone = true;
			bool Held = false;

			bool Free() const {
				return Contact != 0 && Control == NO_CONTROL && !Taken;
			}
		};

		Finger *Find(uint32_t contact);
		size_t FreeCount() const;
		uint8_t Choose(const core::Vector2 &point, const TouchInterface *front) const;
		void Give(Finger &finger, uint8_t control);
		void Push(uint8_t control, const core::Vector2 &at);
		void LetGo(Finger &finger);
		void Follow(Finger &finger, const core::Vector2 &at);
		void Lift(Finger &finger, bool cancelled, uint64_t tick);
		void Say(ControlId gesture, PhysicalEventKind kind, const ActionValue &value);
		void Pulse(ControlId gesture);
		void Hold(Finger &finger, bool held);
		void Show();

		std::vector<TouchControlState> Rows;
		TouchOptions Asked;
		TouchScreen Laid;
		std::array<Finger, scene::MAX_TOUCHES> Fingers;
		// The contacts controls had, the newest over the oldest.
		std::array<uint32_t, 32> Owned{};
		size_t OwnedNext = 0;
		// The finger whose tap may still be told of.
		uint32_t Tapping = 0;
		// Filled, and what the last `TakeChanges` gave out.
		//@{
		std::vector<TouchChange> Changes;
		std::vector<TouchChange> Given;
		//@}
	};
}
