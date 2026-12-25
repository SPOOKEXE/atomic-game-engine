#pragma once

// What `ContextActionService` has claimed, and the report a handler is handed.
//
// **The stack is shared and the callables are not**, which is `Signals.hpp`'s
// arrangement one door along and for the same reason. What a bound action *is* -
// a name, the inputs it claims, a priority, and the rule that the highest claim
// hears the press first and decides whether anything below it does - names no
// VM, and the order two actions at one priority fire in is a thing a recording
// depends on. Two hand-written copies of that would agree until the first time
// one was fixed.
//
// **What a frame *did* is here too, and for the same argument one size down.**
// The four report builders and the pair behind `gameProcessedEvent` answer
// questions about an input rather than about the stack, and two pumps answering
// either one is two answers - an engine where a click carried a position, or
// read as handled, in one language and not the other is one nobody could port a
// handler between.
//
// A Luau handler is a registry ref and a JavaScript one an index into
// `JsContext::Callables`, so a callable crosses as an opaque `CallbackRef`
// exactly as a connection's does. Nothing here may interpret one.
//
// **The stack lives on a VM's context and never on the world.** A bound action
// holds a callable: it cannot cross a snapshot, cannot be replicated, and dies
// with the runtime that registered it. A world resource holding one would be a
// resource that cannot be serialised.
//
// @tier L9 · shared
// @since v0.16

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/gui/Event.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/script/Signals.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {

	struct InputEdges;

	// One input event, as a script sees it.
	//
	// **Roblox's `InputObject`, and what this engine used to hand nobody.** Both
	// languages build a value of their own from one of these - a tagged userdata
	// on the Luau side and an object of a registered class on the JavaScript one
	// - which is the same split `ScriptCall::ReturnSignal` is on: the *fact* is
	// one thing and only its wrapper is two.
	//
	// Trivially copyable on purpose: the Luau half placement-news it into
	// userdata memory, exactly as every value type in `LuauValues.cpp` is.
	struct InputReport {
		// Where the pointer was, in pixels from the top-left of the window,
		// with the wheel's notches in Z.
		//
		// **Roblox's placement exactly**, including the odd-looking Z: a wheel
		// notch has nowhere else to go in a `Vector3`, and a script migrated
		// from a Roblox place reads `input.Position.Z` for it.
		core::Vector3 Position;

		// How far it moved since the previous frame, in the same space.
		core::Vector3 Delta;

		// `Begin`, `Change` or `End`, as an `Enum.UserInputState` member.
		//
		// **A name rather than an ordinal**, because the member list is
		// registered in `scene/Part.cpp` and an ordinal here would be a second
		// statement of its order - the kind that agrees until somebody inserts a
		// member.
		core::Name State;

		// The key, or `Unknown` for anything that is not one. Roblox reports
		// `Enum.KeyCode.Unknown` for a mouse event and so does this.
		scene::KeyCode Key = scene::KeyCode::Unknown;

		// Where it came from.
		scene::InputSource Source = scene::InputSource::Keyboard;

		// The finger, as `scene::TouchEvent::Contact`, or zero. Reports of one
		// finger reach a script as one `InputObject`, rewritten each time, which is
		// the identity Roblox gives a touch: a script compares the object a button's
		// `InputBegan` handed it with the one `UserInputService.InputEnded` does.
		uint32_t Contact = 0;
	};

	// Rewrites a finger's report with a newer one. A report that says where the
	// finger is but not how far it came keeps or works out `Delta`.
	void FollowTouch(InputReport &held, const InputReport &now);

	// How many lifted fingers' `InputObject`s a runtime keeps. The interface's
	// events arrive after the input pump, so a lift is not the last report of a
	// finger.
	inline constexpr uint32_t LIFTED_TOUCHES_KEPT = 16;

	// Whether a runtime may drop a finger's `InputObject` as `landed` lands.
	bool TouchForgotten(const InputReport &held, uint32_t landed);

	// --- the four reports a frame can produce ---------------------------------
	//
	// **All four are shared, since `UserInputService` stopped being Luau's.**
	// The key report always was - both pumps hand one to a bound action - and the
	// other three lived beside the Luau signal loop while that loop was the only
	// one. Two pumps building a report each is two answers to "what did this
	// frame do", which is the drift the whole neutral layer exists to close: an
	// engine where a click carried a position in one language and not in the
	// other would be one nobody could port a handler between.

	// A report for one key edge.
	//
	// Position and delta are zero, as Roblox's are: a keyboard event has no
	// place on the screen.
	//
	// @param key   Which key moved.
	// @param began Whether it went down.
	// @return The report a handler is given.
	InputReport KeyReport(scene::KeyCode key, bool began);

	// A report for one mouse button edge, or for one held button.
	//
	// **The delta is left at zero even though the pointer may have moved this
	// frame**, which is Roblox's shape: motion is reported by its own
	// `InputChanged`, and putting it on the click as well would have a handler
	// that sums deltas count the same movement twice.
	//
	// @param input  This frame's input.
	// @param button Which button moved.
	// @param began  Whether it went down.
	InputReport ButtonReport(const scene::InputState &input, scene::MouseButton button, bool began);

	// A report for this frame's pointer motion.
	InputReport MotionReport(const scene::InputState &input);

	// A report for this frame's wheel movement.
	InputReport WheelReport(const scene::InputState &input);

	// A controller button edge in one stable gamepad slot.
	InputReport ControllerButtonReport(size_t slot, scene::ControllerButton button, bool began);

	// A controller stick change in one stable gamepad slot.
	InputReport ControllerStickReport(size_t slot, const scene::ControllerSlot &controller, bool right);

	// A controller trigger change in one stable gamepad slot.
	InputReport
	ControllerTriggerReport(size_t slot, const scene::ControllerSlot &controller, scene::ControllerAxis axis);

	// One thing a pad did, and the `UserInputService` signal that tells it.
	struct ControllerEvent {
		core::Name Signal;

		// For `GamepadConnected` and `GamepadDisconnected` only its `Source` says
		// anything, and no bound action hears it.
		InputReport Report;
		bool Connection = false;
	};

	// Everything the pads did since `edges` last reported them, in slot order: the
	// connection, then buttons, sticks and triggers. Records them as reported.
	//
	// **Against what this runtime last told, for `InputEdges`'s reason**: the slots'
	// own `Previous` fields are one frame old, and most frames run no tick. A button
	// that went down and up again in between is known from `PressedButtons` alone and
	// comes as both edges.
	std::vector<ControllerEvent>
	TakeControllerEvents(InputEdges &edges, const scene::ControllerState &controllers);

	// A report for one finger's `Started`, `Moved` or `Ended` event, as an
	// `Enum.UserInputType.Touch` input in window pixels.
	InputReport TouchReport(const scene::TouchEvent &event);

	// The `UserInputService` signal one gesture fires. Not for a finger's own
	// `Started`, `Moved` and `Ended`, which fire two each.
	core::Name TouchSignalOf(scene::TouchEventKind kind);

	// The `InputObject` a `GuiObject`'s `InputBegan`, `InputEnded` and
	// `InputChanged` hand over for one router event, in canvas pixels.
	//
	// One made by a finger reads as `Enum.UserInputType.Touch` and carries the
	// finger.
	//
	// @param event What the router said happened.
	// @param input This world's input state, or null when nobody writes one.
	// @return The report a handler is given.
	// @since v0.27
	InputReport GuiReport(const gui::GuiEvent &event, const scene::InputState *input);

	// Whether a touch event belongs to the 2D interface: the finger landed on
	// an element that takes input, or, for a pinch or rotation, either finger is
	// on one.
	// What a touch's `gameProcessedEvent` is, decided by position rather than
	// by the router's events because every finger needs its own answer.
	bool TouchTaken(const ecs::Store &store, const scene::TouchEvent &event);

	// How many of a beat's interface events go out before its input: up to and
	// including the last press. They were routed after the previous beat's input,
	// so a release in this beat is newer than they are. The rest follow the tree.
	size_t PressesBeforeInput(std::span<const gui::GuiEvent> events);

	// Whether the 2D interface has the pointer this beat.
	//
	// **What `gameProcessedEvent` actually is here, and it is shared for the
	// reason the four builders above are**: two pumps deciding what "the game
	// already handled this" means is two answers to one question, and a place
	// ported between the languages would find its click swallowed in one and not
	// the other.
	//
	// **The router's own events are the evidence, because they are the only
	// record of a press being taken.** `gui::Router` emits an event naming an
	// element exactly when the pointer is over or pressed on something that takes
	// input - `Pick` walks past anything inactive - so an event in this beat's
	// queue *is* the interface having consumed the pointer. `MouseLeave` is the
	// one exception and it is the important one: it is emitted for the element
	// the pointer has just left, which is the frame the interface stopped having
	// it.
	//
	// **This answers for the pointer only, and the keyboard has its own
	// question.** See `InterfaceHasKeyboard`: a beat where the interface took a
	// click and a beat where it is swallowing keystrokes are different beats, and
	// a single flag covering both would mark every key on the frame somebody
	// clicked a button.
	//
	// **A pointer over another panel counts as taken too.** A host showing
	// this world in one panel among several sets `InputState::PointerElsewhere`
	// while the pointer is elsewhere, and motion there is not this world's.
	//
	// **A wheel turned over a still pointer asks the layout instead.** The
	// router reports hover edges, so an element the pointer rested on before
	// the wheel turned produces no event of its own this beat.
	//
	// @param store  The world, after this frame's layout.
	// @param events What the router produced for this beat, in its order.
	// @param input  The world's input state, or null when nobody writes one.
	// @return `true` when a pointer event this beat should read as handled.
	bool InterfaceHasPointer(
		const ecs::Store &store,
		std::span<const gui::GuiEvent> events,
		const scene::InputState *input = nullptr
	);

	// Whether the 2D interface has the keyboard.
	//
	// **A `TextBox` with focus is the whole of it, which is Roblox's rule.**
	// While somebody is typing into a box, `W` is a letter rather than a step
	// forward, and a place that moves its character on `InputBegan` has to be
	// told so - that is what `gameProcessedEvent` is for on a key.
	//
	// **A state and not a queue, where the pointer's half is the other way
	// round.** A press is an event and having the keyboard is a condition that
	// lasts until something takes it away, so this reads the world rather than
	// this beat's events: `gui::FocusedTextBox` is the one place the answer
	// lives, and a copy of it here would be rule 2's second statement of a fact.
	//
	// **The consequence worth knowing: a key is marked from the frame the box
	// takes focus and stays marked until a press lands elsewhere**, including on
	// frames the router produced no events at all. A key pressed into the box
	// stays the box's until it comes up, which `InputEdges::Typed` answers.
	//
	// @param store The world the pump is running against.
	// @return `true` when a key this beat should read as handled.
	// @since v0.15
	bool InterfaceHasKeyboard(const ecs::Store &store);

	// Whether an input report describes the pointer rather than the keyboard.
	//
	// **The selector between the two answers above, and it used to be a gate.**
	// While the interface could only take the pointer, this was what kept a
	// `true` off a key - `processed && IsPointerReport(report)`. Now that a
	// `TextBox` can hold the keyboard there are two answers rather than one and a
	// veto, and the shape a pump wants is
	// `IsPointerReport(report) ? pointerTaken : keyboardTaken`. Both pumps use
	// exactly that, for this file's stated reason: two of them deciding what "the
	// game already handled this" means is two answers.
	//
	// @param report The report.
	// @return `true` for a button, a motion or a wheel notch.
	bool IsPointerReport(const InputReport &report);

	// One thing a bound action listens for: a key, or every input of one
	// `Enum.UserInputType`, which is how a mouse button or the wheel is bound.
	struct InputClaim {
		// The key, or `Unknown` when the claim is on a source.
		scene::KeyCode Key = scene::KeyCode::Unknown;

		// The source, or `Count` when the claim is on a key.
		// arch-waiver ecs-copy: which source a binding listens for, which the script
		// chose. No input's state is held here.
		scene::InputSource Source = scene::InputSource::Count;

		// The finger, for a held touch. Zero for a claim a script made.
		uint32_t Contact = 0;

		// Whether an input is one this claim is for.
		bool Covers(const InputReport &report) const {
			return Key != scene::KeyCode::Unknown ? Key == report.Key : Source == report.Source;
		}
	};

	// One action bound through `ContextActionService`.
	//
	// @since v0.10
	struct BoundAction {
		// What the script called it. Unbinding is by this name.
		std::string Name;

		// What it listens for, in the order the script listed it.
		std::vector<InputClaim> Claims;

		// The VM's name for the handler.
		CallbackRef Callback = 0;

		// Higher wins. Roblox's default is zero and so is this.
		int Priority = 0;

		// What a script says about it, for its button and for whoever lists actions.
		//@{
		std::string Title;
		std::string Description;
		std::string Image;
		//@}

		// Its button on a touch screen, or null. See `ContextButtons.hpp`.
		//@{
		ecs::Entity Button;
		// Which was made first.
		uint32_t ButtonOrder = 0;
		// Whether a script has put it somewhere itself.
		bool ButtonMoved = false;
		//@}
	};

	// One bound action as a script sees it, which is Roblox's
	// `GetBoundActionInfo` record.
	//
	// `InputReport`'s shape one door along: the *fact* is one struct and only the
	// wrapper is two. Each VM builds the table or object and its own `EnumItem`s
	// from this, exactly as each builds its own `InputObject`.
	//
	// **The claims arrive as enum member names rather than as ordinals**, so
	// `scene::Describe` is called once here rather than once per adapter - the
	// same rule `KeyReport` and its three neighbours keep.
	//
	// @since v0.16
	struct BoundActionReport {
		// What the script bound it as, and the key it is reported under.
		std::string_view Name;

		// What it listens for, each as the `Enum.KeyCode` or
		// `Enum.UserInputType` member the script bound.
		struct Claim {
			core::Name Enum;
			core::Name Member;
		};
		std::span<const Claim> Claims;

		// Higher wins. Roblox calls this `priorityLevel`.
		int Priority = 0;

		// **Inverted from this engine's own order, so higher still wins.**
		// `ActionStack` is sorted highest priority *first* and Roblox's
		// `stackOrder` counts the other way - the largest number is the claim
		// that gets the key. Reporting the index under Roblox's name would be the
		// same word meaning the opposite thing, which is worse than not reporting
		// it.
		int StackOrder = 0;

		// Whether it has a button on a touch screen, rather than whether one was asked
		// for: a server has no screen, and there are seven places.
		bool CreateTouchButton = false;

		// What a script set, empty when it did not.
		//@{
		std::string_view Title;
		std::string_view Description;
		std::string_view Image;
		//@}
	};

	// Every action one VM has bound, highest priority first.
	//
	// @since v0.16
	class ActionStack {
	  public:
		// Binds an action, replacing one of the same name.
		//
		// **Rebinding a name replaces it rather than stacking a second.**
		// Roblox's behaviour, and the one that makes a script safe to run twice:
		// a reload that bound the same action again would otherwise fire its
		// handler twice per press, forever.
		//
		// **Sorted here rather than searched at press time**, because binding is
		// rare where pressing is not - and stably, so two actions at one
		// priority fire in bind order. That is the only tie-break that is
		// reproducible; an unstable sort would make which one wins depend on the
		// allocator.
		//
		// @param action   What to bind. Moved from.
		// @param released Filled in with the callable a replaced action held.
		// @return `true` when something was replaced and `released` is set.
		bool Bind(BoundAction action, CallbackRef &released);

		// Drops one action by name.
		//
		// @param name     What it was bound as.
		// @param released Filled in with the callable it held.
		// @return `false` when nothing of that name is bound.
		bool Unbind(std::string_view name, CallbackRef &released);
		// discard the stopped source's handler without calling script cleanup.
		bool DropCallback(CallbackRef callback);

		// Drops every action.
		//
		// @param released Appended with every callable the stack held.
		void UnbindAll(std::vector<CallbackRef> &released);

		// Whether bound actions hear an input the interface may have taken.
		//
		// A press the interface took never starts an action: a click on a button
		// is not a swing, and a letter typed into a `TextBox` is not a shortcut.
		// Once an action has heard a press it hears the release wherever the
		// pointer is by then, so nothing stays held.
		//
		// Call once for each input, in order.
		//
		// @param report The input.
		// @param taken  Whether the interface took it.
		bool Admit(const InputReport &report, bool taken);

		// The next action claiming an input, at or after a position in the stack.
		//
		// **A walk rather than a single answer, because
		// `Enum.ContextActionResult.Pass` exists.** The highest claim gets the key
		// first and *decides* whether anything below it hears about it: returning
		// `Sink`, or returning nothing, stops the press here, and returning `Pass`
		// hands it down. Answering only the winner made `Pass` unimplementable and
		// made a handler's return value dead.
		//
		// **An index and not an iterator, so a handler may rebind mid-walk without
		// a dangling pointer.** A handler that binds or unbinds shifts the stack
		// under this loop; the position is then approximate, which is the honest
		// cost of letting a handler do it at all - Roblox does not define that case
		// either. What it must not be is a use-after-free.
		//
		// @param report   The input.
		// @param position Where to start. Advanced past whatever is returned.
		// @return The action, or null when nothing else claims it.
		const BoundAction *ClaimingFrom(const InputReport &report, size_t &position) const;

		// One action by name, or null.
		//@{
		const BoundAction *Find(std::string_view name) const;
		BoundAction *FindMutable(std::string_view name);
		//@}

		// The buttons of actions that have gone since the last call, to be destroyed.
		std::vector<ecs::Entity> TakeOrphans();

		// The next `BoundAction::ButtonOrder`.
		uint32_t NextButton() {
			return ButtonsMade++;
		}

		// Every action, highest priority first.
		std::span<const BoundAction> Entries() const;

	  private:
		std::vector<BoundAction> Bound;

		// The presses `Admit` let through whose release has not come yet.
		std::vector<InputClaim> Held;

		std::vector<ecs::Entity> Orphans;
		uint32_t ButtonsMade = 0;
	};
}
