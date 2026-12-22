#pragma once

// Events emitted by GUI input routing and delivered to script hosts.
//
// @tier L7 · shared

#include <engine/core/types/Vector2.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <string>

namespace engine::gui {

	// What happened, in Roblox's vocabulary.
	//
	// @since v0.8
	enum class EventKind : uint8_t {
		// The pointer entered an element's rectangle.
		MouseEnter,

		// It left.
		MouseLeave,

		// It moved while over an element.
		MouseMoved,

		// The button went down over an element.
		InputBegan,

		// The button came up. Fired on the element the press *began* on, which
		// is what makes a drag off a button and back a single interaction.
		InputEnded,

		// Secondary button equivalents of `InputBegan` and `InputEnded`.
		//
		// Kept separate because a 3D adornment can capture both buttons at once,
		// and a receiver must know which gesture ended without asking a device
		// whose state may already have advanced to the next frame.
		MouseButton2Began,
		MouseButton2Ended,

		// The secondary button went down and came up on the same element, the
		// way `Activated` says it for the primary one.
		//
		// @since v0.27
		MouseButton2Activated,

		// Motion while a captured adornment button remains down. Unlike
		// `MouseMoved`, each kind names the button that owns the capture.
		MouseButton1Changed,
		MouseButton2Changed,

		// The wheel turned over an element. The element drawn under the pointer
		// gets it first and then each `GuiObject` above it, whether or not they
		// take clicks, because a wheel is for the panel as much as for the button
		// it happens to be over. Elements behind hear it too, down to the first
		// one that takes clicks.
		// `GuiEvent::Wheel` is how far.
		//
		// @since v0.27
		Scrolled,

		// The button went down and came up on the same element.
		//
		// **A separate event rather than a flag on `InputEnded`**, because it
		// is the one every script actually connects to and because the two
		// genuinely differ: releasing off the button ends the input and
		// activates nothing.
		Activated,

		// A press landed on a `TextBox` and the keyboard went to it.
		//
		// **The pair below is the only thing in this enum that is not about the
		// pointer**, and it is here because the pointer is what decides it: a
		// press is the one gesture that says "type into this one and not that
		// one". `gui::Focus` is where the fact comes to rest.
		//
		// @since v0.15
		Focused,

		// A press landed elsewhere and the keyboard left the box it was in.
		//
		// **Not emitted for a focused box that was destroyed.** The event names
		// an element and a dead element has nothing to fire at, which is
		// `Router::Forget`'s argument: firing at something that is no longer
		// there is worse than firing nothing. `FocusedTextBox` answers null the
		// frame after either way, so nothing reads as still focused.
		//
		// @since v0.15
		FocusReleased,

		// A press landed on an element a `UIDragDetector` is attached to.
		//
		// **The three below name the *detector* and not the element**, which is
		// Roblox's arrangement and the one that lets two detectors on one panel
		// mean two different gestures. `GuiEvent::Position` is where the pointer
		// is and `GuiEvent::Local` is how far it has moved since the press,
		// which is the number a `Scriptable` drag is for.
		//
		// @since v0.18
		DragBegan,

		// The pointer moved while a drag was held.
		DragContinue,

		// The pointer was released and the drag ended.
		DragEnded,

		// A NodeCanvas asks its scripts for the insert menu: a wire was dropped
		// on empty canvas, the secondary button was clicked there, or the
		// `Insert` command was given, or a wire's `+` was pressed. `Instance`
		// is the canvas, `Position` the pointer, `Local` where a new node goes
		// in the canvas's node coordinates, `Port` the port a dropped wire came
		// from and `Link` the wire whose `+` was pressed, if any.
		//
		// @since v0.26
		NodeInsertRequested,
	};

	// One thing that happened to one element.
	//
	// @since v0.8
	struct GuiEvent {
		// What happened.
		EventKind Kind = EventKind::MouseMoved;

		// The element it happened to.
		ecs::Entity Instance;

		// Where the pointer was, in canvas pixels.
		core::Vector2 Position;

		// Where it was relative to the element's top-left corner. What a drag
		// handle wants, and it is here because the router already knows the
		// rectangle and the caller would have to look it up again.
		core::Vector2 Local;

		// Whether Return is what ended it. Only read on `FocusReleased`.
		//
		// **The one field here the router never sets**, and that is what it is
		// for: a press releasing a box is `Router::Update`'s to report and a
		// Return releasing one is `gui::Type`'s, and both owe a script the same
		// `FocusLost` with Roblox's `enterPressed` telling them apart. A caller
		// that submits a box builds the event itself - `TypeResult::Released`
		// says when - because no press happened and no element was picked.
		//
		// @since v0.15
		bool Entered = false;

		// The virtual source identity carried by the command that was hit. Empty
		// identity means this event came from an ordinary authored instance.
		//@{
		ecs::Entity Collection;
		std::string Key;
		uint32_t Index = UINT32_MAX;
		//@}

		// The port a `NodeInsertRequested` wire came from, or null.
		//
		// @since v0.26
		ecs::Entity Port = ecs::NULL_ENTITY;

		// The wire a `NodeInsertRequested` came from its `+` on, or null. A
		// script splices the new node into it.
		//
		// @since v0.26
		ecs::Entity Link = ecs::NULL_ENTITY;

		// How many notches the wheel turned, up being positive. Only set on
		// `Scrolled`.
		//
		// @since v0.27
		float Wheel = 0.0f;

		// Whether the element only noticed the pointer passing over it. It takes
		// no clicks, so the game behind still has the pointer.
		//
		// @since v0.27
		bool Passive = false;

		// The finger that did it, as `Pointer::Finger`, or zero for the mouse.
		//
		// @since v0.27
		uint32_t Finger = 0;
	};

}
