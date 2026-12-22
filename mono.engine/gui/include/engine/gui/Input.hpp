#pragma once

// Which element a pointer is over, and what that means happened.
//
// **Hit testing is a backwards walk of the compiled draw list, not a tree
// walk.** The list is already in paint order, already clipped and already
// sorted by `ZIndex` - which is precisely the front-to-back order a hit test
// wants, read from the end. A second traversal that re-derived that order would
// be a second answer to "what is on top", and the two would disagree the first
// time somebody changed a sort in one of them.
//
// ## Events out, signals elsewhere
//
// This module is L7 and `script::Signals` is L9, so nothing here can fire a
// `.Activated`. What it produces is a list of *events*, and whoever owns the
// scripting layer turns each into a signal. That is not a workaround: an editor
// driving a UI with no scripts running wants the same hit testing and none of
// the dispatch, and a test wants to assert on the events rather than on what a
// Luau handler did with them.
//
// ## What `Active` means, and why a button does not need it
//
// An element takes input when it is `Active`, or when it is a `GuiButton` -
// Roblox's rule. A plain `Frame` is decoration and the click goes through it to
// whatever is behind, which is the behaviour that lets a background panel exist
// without swallowing the interface it contains.
//
// @tier L7 · shared

#include <engine/core/types/UDim.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/gui/DrawList.hpp>
#include <engine/gui/Event.hpp>
#include <engine/gui/NodeCanvas.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::gui {

	struct SpatialCanvas;
	namespace detail {
		struct PointerFrameFacts;
		struct CaptureContinuity;
		struct CaptureStateStorage;
		class NodeCanvasEditor;
	}

	// Where the pointer is and whether it is down.
	//
	// **A state, not a stream of deltas.** A caller polls its device once a
	// frame and hands over what it found; the router works out what changed.
	// The alternative - a call per platform event - would make the order two
	// events arrived in part of this module's contract, and SDL does not
	// promise one.
	//
	// @since v0.8
	struct Pointer {
		// Where it is, in canvas pixels.
		core::Vector2 Position;

		// Whether the primary button is down this frame.
		bool Down = false;

		// Ends a captured contact without activating its press target. A host uses
		// this for touch cancellation, window focus loss, and a contact the OS
		// withdrew before it delivered an up edge.
		bool Cancelled = false;

		// Whether the pointer is over the canvas at all.
		//
		// False when it has left the window, which is different from being over
		// nothing: leaving has to end a hover, and a position outside the
		// canvas would do that by accident rather than on purpose.
		bool Inside = true;

		// Which finger this is, or zero for the mouse. Each finger holds its own
		// press in the router, so two thumbs work two controls at once. A finger
		// exists from its first `Down` to its lift and takes no hover after it.
		//
		// @since v0.27
		uint32_t Finger = 0;

		// Whether this lift ends a tap: a finger down briefly that did not travel.
		bool Tapped = false;

		// Restricts the hit test to one collector after a world-space pointer
		// has been projected onto its canvas. Null leaves the list unrestricted.
		ecs::Entity Collector;

		// Ignores spatial collectors while testing ordinary window pixels.
		bool ScreenOnly = false;

		// How far the wheel turned this frame, in notches.
		//
		// **Positive is a turn away from the person, which moves the canvas
		// *back* towards its start.** That is SDL's sign and Dear ImGui's, and
		// it is the one a person's hand expects - pushing the wheel away pushes
		// the page up. A router that added it instead would scroll every list
		// the wrong way, which is the kind of thing nobody writes a test for
		// until it has shipped.
		//
		// **Notches rather than pixels**, because how many pixels a notch is
		// worth is this module's decision and not the window's: the same wheel
		// event has to move a list by the same amount whether it arrived through
		// SDL, through the editor's viewport panel or through a test.
		//
		// @since v0.18
		float Wheel = 0.0f;

		// Whether the secondary button is down. A NodeCanvas reads it: a
		// secondary drag pans and a secondary click asks for the insert menu.
		//
		// @since v0.26
		bool SecondaryDown = false;

		// Modifier keys held with this pointer state. A NodeCanvas reads them:
		// Shift and Control add to or toggle a selection, and with either held
		// a drag on empty canvas selects a box instead of panning.
		//
		// @since v0.26
		//@{
		bool Shift = false;
		bool Control = false;
		bool Alt = false;
		//@}
	};

	// An editing command for the NodeCanvas a person last pressed in.
	//
	// Device independent, like `SemanticAction`: a host maps its own keys onto
	// these (Backspace or Delete, Ctrl+D, Ctrl+A, F, Ctrl+Z, Ctrl+Y, Ctrl+C,
	// Ctrl+X, Ctrl+V, Escape, Tab) and only while no `TextBox` has the keyboard.
	//
	// @since v0.26
	enum class NodeCanvasAction : uint8_t {
		// Removes the selected nodes and the wires touching them.
		Delete,
		// Copies the selection beside itself, wires between copies included.
		Duplicate,
		SelectAll,
		// Fits the selection, or every node, in the canvas.
		Frame,
		Undo,
		Redo,
		Copy,
		Cut,
		// Places the copied nodes at the pointer.
		Paste,
		// Puts back a gesture in progress, or clears the selection.
		Cancel,
		// Asks the canvas's scripts for the insert menu at the pointer.
		Insert,
	};

	struct PointerDecision;
	struct InputContinuity;

	// Owned Router and modal-restoration state for delayed input continuity.
	class RouterCaptureWitness {
	  public:
		RouterCaptureWitness();
		~RouterCaptureWitness();
		// Transfers captured continuity state.
		RouterCaptureWitness(RouterCaptureWitness &&) noexcept;
		// Replaces this witness with transferred state.
		RouterCaptureWitness &operator=(RouterCaptureWitness &&) noexcept;
		RouterCaptureWitness(const RouterCaptureWitness &) = delete;
		RouterCaptureWitness &operator=(const RouterCaptureWitness &) = delete;
		// False means capture exceeded its budget or could not allocate.
		bool Valid() const;
		// Includes conservative per-allocation overhead.
		size_t RetainedBytes() const;

	  private:
		friend class Router;
		std::unique_ptr<detail::CaptureContinuity> State;
	};

	// Outcome of sampling pointer ownership from a retained GUI frame.
	enum class PointerFrameStatus : uint8_t {
		// Sampling failed; pending input must be cancelled.
		Invalid,
		// This frame does not consume the pointer.
		Pass,
		// A GUI target owns the pointer.
		Consume
	};

	// Immutable, bounded GUI facts from a displayed frame.
	class PointerFrame {
	  public:
		// Creates an invalid frame until capture succeeds.
		PointerFrame();
		// Releases captured facts.
		~PointerFrame();
		// Transfers ownership of the captured facts.
		PointerFrame(PointerFrame &&) noexcept;
		// Replaces this frame with transferred facts.
		PointerFrame &operator=(PointerFrame &&) noexcept;
		PointerFrame(const PointerFrame &) = delete;
		PointerFrame &operator=(const PointerFrame &) = delete;
		// Invalid frames cancel pending input.
		bool Valid() const;
		// Conservative retained capacity estimate for a host-wide snapshot budget.
		size_t RetainedBytes() const;
		// Initial continuity captured with the frame; null means unavailable.
		const InputContinuity *InitialInputContinuity() const;
		// Initial Router continuity captured with the frame; null means unavailable.
		const RouterCaptureWitness *InitialRouterContinuity() const;
		// Store incarnation captured with these facts.
		uint64_t StoreIdentity() const;
		// Logical canvas extent at capture.
		core::Vector2 CanvasSize() const;
		// Whether screen-side commands or input candidates require an interface layer.
		bool ExpectsScreenLayer() const;
		// Whether any captured spatial collector is visible, even without commands.
		bool ExpectsSpatialLayer() const;
		// Whether the exact submitted list contains commands for each layer.
		bool HasScreenCommands() const;
		// Whether the exact submitted list contains spatial commands.
		bool HasSpatialCommands() const;
		// False if a command's layer disagreed with its captured collector.
		bool LayerClassificationValid() const;
		// Number of captured spatial collectors.
		size_t SpatialCanvasCount() const;
		// Copies captured spatial collector geometry at index.
		bool SpatialCanvasAt(size_t index, ecs::Entity &collector, SpatialCanvas &canvas) const;
		// Invalid samples must cancel pending input.
		PointerFrameStatus PointerStatus(const Pointer &pointer) const;
		// Topmost drawn source, including objects that do not accept game input.
		ecs::Entity VisibleAt(const Pointer &pointer) const;
		// One-based paint order of the selected visible source, or zero for no hit.
		size_t VisiblePaintOrder(const Pointer &pointer) const;
		// Last hit paint index plus one, or zero if no command contains the point.
		size_t PaintOrder(const Pointer &pointer) const;

	  private:
		friend class Router;
		std::unique_ptr<detail::PointerFrameFacts> State;
	};

	// Device-independent UI actions. Client adapters translate keyboard and
	// controller edges into this value before routing.
	enum class SemanticAction : uint8_t {
		Up,
		Down,
		Left,
		Right,
		Activate,
		// Gives a semantic target keyboard focus. Platform accessibility
		// adapters use this for an explicit assistive-technology focus request.
		Focus,
		Cancel,
	};

	// Applies one wheel gesture directly to one scrolling frame.
	//
	// `Router::Wheel` chooses the frontmost eligible frame, while a scripted
	// gesture already names its target. Keeping the actual move here means both
	// paths use the same enabled, axis and bounds rules.
	//
	// @return `true` when the frame accepted a scroll gesture.
	bool Scroll(ecs::Store &store, ecs::Entity frame, float notches);

	// Tests a drawn command's rotated bounds and clip at a presentation point.
	// The collector transform is applied, including node-link hit padding. This
	// does not decide whether the command's collector or source accepts input.
	// @param store   The world containing the command source.
	// @param list    The draw list containing collector transforms.
	// @param command The command to test.
	// @param point   The pointer in presentation coordinates for its collector.
	// @return Whether the command contains the point.
	bool ContainsDrawCommand(
		const ecs::Store &store, const DrawList &list, const DrawCommand &command, const core::Vector2 &point
	);

	// The element under a point, or null.
	//
	// Walks `list` from the end, which is front to back, and returns the first
	// element that takes input and whose rectangle and clip both contain the
	// point.
	//
	// @param store The world, for the `Active` test and the class test.
	// @param list  The compiled list, in paint order.
	// @param point The pointer, in canvas pixels.
	// @return The element, or `NULL_ENTITY`.
	ecs::Entity Pick(const ecs::Store &store, const DrawList &list, const core::Vector2 &point);

	// The same test, restricted to one collector's own elements.
	//
	// **What a spatial canvas needs.** A pointer projected onto a surface has
	// landed on that surface and nowhere else, so a hit test that could return
	// an element of some other collector would be wrong rather than merely
	// unhelpful.
	//
	// @param store     The world, for the `Active` test and the class test.
	// @param list      The compiled list, in paint order.
	// @param collector Whose elements to consider.
	// @param point     The pointer, in that collector's canvas pixels.
	// @return The element, or `NULL_ENTITY`.
	ecs::Entity PickInCollector(
		const ecs::Store &store, const DrawList &list, ecs::Entity collector, const core::Vector2 &point
	);

	// The same test, restricted to collectors that draw on the screen.
	//
	// The counterpart of `PickInCollector`: a mouse at a window position must
	// not select an element that only exists on a billboard in the world.
	//
	// @param store The world, for the `Active` test and the class test.
	// @param list  The compiled list, in paint order.
	// @param point The pointer, in screen pixels.
	// @return The element, or `NULL_ENTITY`.
	ecs::Entity PickScreen(const ecs::Store &store, const DrawList &list, const core::Vector2 &point);

	// The visible screen element under a point, whether or not it takes input.
	//
	// This is the authoring counterpart to `PickScreen`: a decorative Frame or
	// TextLabel is transparent to game input and still needs to be selectable by
	// an editor. Spatial collectors stay excluded because this point belongs to
	// a screen canvas, not a projected surface.
	//
	// @param list The compiled list, in paint order.
	// @param point The pointer, in screen pixels.
	// @return The frontmost visible screen element, or `NULL_ENTITY`.
	ecs::Entity PickVisibleScreen(const DrawList &list, const core::Vector2 &point);

	// Every element under a point within one subtree, front to back.
	//
	// **`Pick`'s question without the `Active` filter and scoped to a
	// container**, which is what `PlayerGui:GetGuiObjectsAtPosition` asks: a
	// decorative `Frame` is transparent to *input* and is still an object that
	// is under the pointer, and a player asking what is under theirs must not be
	// told about somebody else's interface.
	//
	// **Ordered by `Resolved::Order`, which is the compile's own answer read
	// back rather than derived again.** `gui/AGENTS.md` refuses a second
	// traversal that re-decides what is on top, and this is why there does not
	// have to be one: `Compiled::Rebuild` writes each element's paint position
	// into its `Resolved`, so sorting by it descending *is* front to back. A
	// world nothing has compiled has every `Order` at zero, and `Resolved::Depth`
	// - which the layout writes - breaks the tie the way paint order would, with
	// the deeper element in front.
	//
	// @param store The world.
	// @param root  The container to search under, itself excluded. A `PlayerGui`
	//        at the call site this exists for.
	// @param point The position, in canvas pixels.
	// @param out   Filled in, front to back. Cleared first.
	// @return How many were found.
	// @since v0.18
	size_t ElementsAt(
		const ecs::Store &store, ecs::Entity root, const core::Vector2 &point, std::vector<ecs::Entity> &out
	);

	// Whether a screen point lands on a `ScreenGui` element that takes input.
	//
	// What a touch and a wheel report as `gameProcessedEvent`. A pressed mouse
	// learns the same thing from the router's events, but only one pointer
	// drives the router, every finger needs its own answer, and a wheel over a
	// still pointer makes no event. Takes input the way `Pick` decides it: a
	// `GuiButton`, a `TextBox`, or an `Active` element, including one switched
	// off with `Interactable`. So does a `ScrollingFrame` with scrolling on,
	// also at the end of its canvas. Spatial collectors are left out,
	// because a screen point is not on a surface in the world.
	//
	// @param store The world, after this frame's layout.
	// @param point The point, in window pixels.
	// @return `true` when an input-taking element is under the point.
	// @since v0.26
	bool ScreenTakesInputAt(const ecs::Store &store, const core::Vector2 &point);

	// The element a press at a screen point goes to, or none. An element that is
	// switched off with `Interactable` takes the press and does nothing with it, so it
	// is the answer too.
	//
	// @param store The world, after this frame's layout.
	// @param point The point, in window pixels.
	// @since v0.28
	ecs::Entity ScreenTargetAt(const ecs::Store &store, const core::Vector2 &point);

	// One element of the screen's interface that a person can see.
	//
	// @since v0.28
	struct ScreenElement {
		ecs::Entity Instance;
		// What is left of it inside its clip and the screen, in window pixels.
		core::Rect Visible;
		// Where it is in paint order. The higher is in front.
		int32_t Order = 0;
		// Whether a press on it does something.
		bool Interactive = false;
	};

	// Every visible element of every enabled `ScreenGui`, front to back.
	//
	// @param root Only elements under this one, or none for all.
	// @since v0.28
	void ScreenElements(const ecs::Store &store, ecs::Entity root, std::vector<ScreenElement> &out);

	// The same for one element, wherever it is in the tree.
	//
	// @return False when nothing of it is on the screen.
	// @since v0.28
	bool ScreenElementOf(const ecs::Store &store, ecs::Entity element, ScreenElement &out);

	// Where one pointer is part-way through a gesture: what it is over, what it
	// pressed, and the scroll bar, canvas or detector it is dragging.
	//
	// **None of it belongs in the store**, because nobody replicates where a mouse
	// is. What a drag produces, `Scrolling::CanvasPosition` or `Element::Position`,
	// is the world's.
	//
	// @since v0.27
	struct PointerGesture {
		ecs::Entity Over;
		// Everything else under the pointer that hears it come, go and move: the
		// elements above and behind `Over`, front first.
		std::vector<ecs::Entity> Trail;
		// The element the press began on, and the virtual row it stood for.
		//@{
		ecs::Entity Holding;
		ecs::Entity HoldingCollection;
		std::string HoldingKey;
		uint32_t HoldingIndex = UINT32_MAX;
		//@}

		// The scroll bar being dragged. `DragGrab` is where inside the thumb the
		// pointer took hold, so a bar does not jump under the cursor.
		//@{
		ecs::Entity Dragging;
		bool DragVertical = false;
		float DragGrab = 0.0f;
		//@}

		// The `UIDragDetector` being dragged through, and what it moves.
		//@{
		ecs::Entity Detector;
		ecs::Entity Dragged;
		core::Vector2 DragFrom;
		core::UDim2 DragStart;
		float DragAngle = 0.0f;
		//@}

		// The frame whose content a hand holds. Where it has been pulled to is
		// `gui::ScrollMotion`, which the layout reads.
		ecs::Entity Canvas;

		// The secondary button, and the element it went down on.
		//@{
		bool SecondaryWasDown = false;
		ecs::Entity SecondaryHolding;
		//@}

		// Where the press landed, which a finger's scroll is measured from.
		core::Vector2 PressedAt;
		core::Vector2 Last;
		bool WasDown = false;
		bool Started = false;
	};

	// Turns a polled pointer into events, and remembers enough to do it.
	//
	// Long-lived, one per canvas being driven. It holds the hover and the press
	// across frames - which is the whole of its state, and none of it belongs
	// in the store: rule 2 is about data another module also reads, and nobody
	// replicates where a mouse is.
	//
	// **The keyboard focus is the exception, and it is why `Update` takes a
	// mutable store.** Two modules read which `TextBox` is focused - this one, to
	// know whether a press changed it, and the scripting layer, for
	// `UserInputService:GetFocusedTextBox` - and L9 has no route to a router. So
	// the fact lives in `GuiServiceState::FocusedTextBox` and this class decides
	// it, which is rule 2 applied rather than avoided. Where a mouse is has one
	// reader and stays here.
	//
	// @since v0.8
	class Router : private PointerGesture {
	  public:
		// Keep Router and Store alive and prevent reentrant mutation during capture.
		// The nonzero host token must change whenever the owning Router is replaced.
		RouterCaptureWitness
		CaptureRouterContinuity(const ecs::Store &store, size_t byteBudget, uint64_t routerIncarnation) const;
		// Recomputes collectors and compares without allocating or mutating either object.
		bool MatchesRouterContinuity(
			const ecs::Store &store, const RouterCaptureWitness &witness, uint64_t routerIncarnation
		) const;
		// Copies the displayed GUI and prospective modal state.
		PointerFrame CapturePointerFrame(ecs::Store &store, const DrawList &list) const;
		// Includes initial Store and Router witnesses for delayed host input.
		PointerFrame CapturePointerFrameWithContinuity(
			ecs::Store &store, const DrawList &list, uint64_t routerIncarnation
		) const;
		// Revalidates a displayed hit against the live GUI before delivery.
		bool MatchesPointerFrame(
			ecs::Store &store, const DrawList &list, const PointerFrame &frame, const Pointer &pointer
		) const;
		// Validates a delayed untargeted semantic action without mutating Store or Router.
		// The host must also validate Store continuity and prevent reentrant mutation.
		bool MatchesSemanticFrame(
			ecs::Store &store,
			const DrawList &list,
			const PointerFrame &frame,
			const RouterCaptureWitness &continuity,
			uint64_t routerIncarnation,
			SemanticAction action
		) const;
		// Validates a delayed accessibility action and its captured collector.
		// The host must also validate Store continuity and prevent reentrant mutation.
		bool MatchesTargetedSemanticFrame(
			ecs::Store &store,
			const DrawList &list,
			const PointerFrame &frame,
			const RouterCaptureWitness &continuity,
			uint64_t routerIncarnation,
			ecs::Entity target,
			ecs::Entity expectedCollector,
			SemanticAction action
		) const;
		// Validates the displayed focused entry before delayed typing.
		// The host must first validate Store and Router continuity without reentrant mutation.
		bool
		MatchesTypingFrame(const ecs::Store &store, const DrawList &list, const PointerFrame &frame) const;
		// Validates a held canvas motion against the displayed frame and refreshed Router state.
		// The host must also validate Store continuity and prevent reentrant mutation.
		bool MatchesCapturedCanvasFrame(
			ecs::Store &store,
			const DrawList &list,
			const PointerFrame &frame,
			const Pointer &pointer,
			const RouterCaptureWitness &continuity,
			uint64_t routerIncarnation
		) const;
		// Validates a detector continuation with refreshed Store and Router continuity.
		bool MatchesCapturedDetectorFrame(
			ecs::Store &store,
			const DrawList &list,
			const PointerFrame &frame,
			const Pointer &pointer,
			const RouterCaptureWitness &continuity,
			uint64_t routerIncarnation
		) const;
		// Validates uncaptured hover without starting an interaction.
		// The host must first validate Store and Router continuity without reentrant mutation.
		bool MatchesIdlePointerFrame(
			ecs::Store &store,
			const DrawList &list,
			const PointerFrame &frame,
			const Pointer &pointer,
			const RouterCaptureWitness &continuity,
			uint64_t routerIncarnation
		) const;
		// Revalidates an authoring selection against the current draw list.
		bool MatchesVisibleFrame(
			ecs::Store &store, const DrawList &list, const PointerFrame &frame, const Pointer &pointer
		) const;
		// Works out what changed since the last call.
		//
		// **Mutable, because a press moves the keyboard focus** and that fact is
		// the world's rather than this object's - see the note above. The hover
		// and the press are copied onto the `GuiService` when they change, for
		// `GuiObject.GuiState`. A world with no `GuiService` is routed the same
		// way and keeps neither.
		//
		// @param store   The world.
		// @param list    The compiled list for this frame.
		// @param pointer Where the pointer is and whether it is down.
		// @return The events, in the order they happened. Valid until the next
		//         call - the vector is reused rather than reallocated, because
		//         this runs every frame and produces nothing most of them.
		std::span<const GuiEvent> Update(ecs::Store &store, const DrawList &list, const Pointer &pointer);

		// Routes one keyboard or controller action through the selected object.
		// This does not inspect platform key codes, keeping gui shared and tests
		// independent of a window backend.
		std::span<const GuiEvent>
		UpdateSemantic(ecs::Store &store, const DrawList &list, SemanticAction action);

		// Routes an accessibility action to one compiled semantic target. The
		// target must still be visible, interactable, and inside its collector's
		// active modal scope when this is called. This is deliberately separate
		// from selection navigation, which has no target identity.
		std::span<const GuiEvent>
		UpdateSemantic(ecs::Store &store, const DrawList &list, ecs::Entity target, SemanticAction action);

		// Applies one editing command to the NodeCanvas last pressed in. Nothing
		// happens, and false comes back, when no canvas has been pressed in since
		// a press landed elsewhere; a host then lets the key do whatever else it
		// does. An `Insert` produces a `NodeInsertRequested` event.
		//
		// @since v0.26
		bool UpdateNodeCanvas(ecs::Store &store, NodeCanvasAction action, std::vector<GuiEvent> &events);

		// The nodes selected on every NodeCanvas this router drives, for
		// `CompileRequest::NodeSelection`. Viewer state, like the hover.
		//
		// @since v0.26
		std::span<const ecs::Entity> NodeSelection() const;

		// Replaces the selection on `canvas`. Entities that are not its nodes are
		// ignored. For hosts and tests; a person selects with the pointer.
		//
		// @since v0.26
		void SelectNodes(const ecs::Store &store, ecs::Entity canvas, std::span<const ecs::Entity> nodes);

		// The NodeCanvas keyboard commands apply to, or null.
		//
		// @since v0.26
		ecs::Entity NodeCanvasFocused() const;

		// The element the pointer is over, or null.
		//
		// `GuiObject.GuiState` reads the same answer from the world, through
		// `PointerInteraction`.
		//
		// Feed this back into `CompileRequest::Hovered` so an
		// `AutoButtonColor` button lights up. That is a deliberate one-frame
		// loop: the hover is computed from the list the *previous* compile
		// produced, so a button that appears under a stationary pointer lights
		// up on the frame after it appears. One frame, and the alternative is a
		// compile that depends on its own output.
		ecs::Entity Hovered() const;

		// The element the button or a finger went down on, or null.
		ecs::Entity Pressed() const;

		// Forgets the hover and the press without emitting anything.
		//
		// For a caller whose canvas went away - a panel closed, a world
		// unloaded - where firing a `MouseLeave` at an element that no longer
		// exists would be worse than firing nothing.
		//
		// **The keyboard focus is deliberately not forgotten here**, and it
		// could not be: it belongs to the world rather than to this object, and
		// a router being torn down is not somebody having finished typing. A
		// caller that means to release it calls `gui::Focus` with a null entity.
		void Forget() {
			Over = ecs::NULL_ENTITY;
			Trail.clear();
			Holding = ecs::NULL_ENTITY;
			HoldingCollection = ecs::NULL_ENTITY;
			HoldingKey.clear();
			HoldingIndex = UINT32_MAX;
			Dragging = ecs::NULL_ENTITY;
			Detector = ecs::NULL_ENTITY;
			Dragged = ecs::NULL_ENTITY;

			// **The handle only.** A canvas the router forgets keeps whatever
			// `ScrollMotion` it had, so the rubber band still comes back - this
			// object is dropping a gesture, not undoing what the gesture did.
			Canvas = ecs::NULL_ENTITY;
			DropNodeCanvasGesture();
			SecondaryWasDown = false;
			SecondaryHolding = ecs::NULL_ENTITY;
			Fingers.clear();
		}

		// The fingers this router is following, as `Pointer::Finger`. What a caller
		// that takes the interface away cancels, one by one.
		std::vector<uint32_t> HeldFingers() const {
			std::vector<uint32_t> held;
			for (const FingerGesture &finger : Fingers)
				held.push_back(finger.Finger);
			return held;
		}

		// The `ScrollingFrame` whose bar is being dragged, or null.
		//
		// **A grabbed bar is not a pressed element and does not become one.** It
		// emits no `InputBegan` and no `Activated`, because nothing in the tree
		// was pressed - a scroll bar is chrome the frame draws rather than an
		// instance a script can connect to. Exposed so a host can tell "the
		// pointer is busy" from "the pointer is over nothing".
		//
		// @since v0.18
		ecs::Entity ScrollBarHeld() const {
			return Dragging;
		}

		// The frame whose content a drag is holding, or null.
		//
		// Beside `ScrollBarHeld` because it is the same question one gesture
		// along: a caller asking "is this pointer already busy" has to ask both.
		//
		// @return The frame, or null.
		// @since v0.17
		ecs::Entity CanvasHeld() const {
			return Canvas;
		}

		// The `UIDragDetector` a gesture is running through, or null.
		//
		// @since v0.18
		ecs::Entity DragHeld() const {
			return Detector;
		}

		// The NodeCanvas a drag is moving a node of, panning or pulling a wire
		// across, or null. A press that has not yet travelled is still a click
		// and does not count.
		//
		// @since v0.26
		ecs::Entity GraphHeld() const;

		// The wire being pulled across a NodeCanvas, for `CompileRequest::Wire`.
		//
		// @since v0.26
		NodeCanvasWire NodeWire() const;

		// The nodes or group being dragged across a NodeCanvas, for
		// `CompileRequest::Drag`. Their positions are written when it ends.
		//
		// @since v0.26
		NodeCanvasDrag NodeDrag() const;

		// The dropdown open on a NodeCanvas, for `CompileRequest::Menu`.
		NodeCanvasMenu NodeMenu() const;

		// Whether this pointer has a target or capture in its permitted collectors.
		// This read-only query uses the current draw list and does not dispatch events.
		// @param store   The world containing the controls.
		// @param list    The current paint-ordered commands.
		// @param pointer The projected pointer, operation, and collector restriction.
		// @return Whether this collector should receive the pointer.
		bool WantsPointer(const ecs::Store &store, const DrawList &list, const Pointer &pointer) const;

		// The collector owning the current pointer capture, or null when none is held.
		// Modal changes are applied by the next Update.
		// @param finger `Pointer::Finger` of the pointer asked about.
		ecs::Entity CapturedCollector(const ecs::Store &store, uint32_t finger = 0) const;

		// Whether the primary button was down in the last pointer this router was
		// given, whatever it landed on. A pointer that is down while this is
		// false begins a press.
		bool PrimaryHeld(uint32_t finger = 0) const {
			return GestureOf(finger).WasDown;
		}

	  private:
		// One finger on the glass.
		struct FingerGesture {
			uint32_t Finger = 0;
			PointerGesture Gesture;
		};
		std::vector<FingerGesture> Fingers;

		// The mouse's gesture, a finger's, or an empty one for a finger that has
		// not landed.
		const PointerGesture &GestureOf(uint32_t finger) const;

		// Moves the keyboard focus to what a press or a finger's tap landed on.
		void FocusPressed(ecs::Store &store, const DrawList &list, const Pointer &pointer, ecs::Entity found);

		// Gives a finger that has travelled from a press to the scrolling frame
		// around it. Returns whether one took it.
		bool ScrollInstead(ecs::Store &store, const DrawList &list, const Pointer &pointer);

		// Takes hold of one scrolling frame's content at a canvas point.
		void HoldCanvas(ecs::Store &store, ecs::Entity frame, const core::Vector2 &point);

		// Turns one pointer sample into events; `Update` without its last step.
		void Route(ecs::Store &store, const DrawList &list, const Pointer &pointer);
		// Copies the hover and the press onto the world's `PointerInteraction`.
		//
		// Only when they changed here, so two routers on one world do not undo each
		// other.
		void PublishInteraction(ecs::Store &store);
		void DropNodeCanvasGesture();
		detail::NodeCanvasEditor &Editor();
		// Follows the secondary button on a NodeCanvas: a drag pans, a click
		// asks for the insert menu. Returns true while it owns the pointer.
		bool RouteSecondary(ecs::Store &store, const DrawList &list, const Pointer &pointer);
		void CollectCaptureState(const ecs::Store &store, detail::CaptureStateStorage &storage) const;
		PointerDecision DecidePointer(ecs::Store &store, const DrawList &list, const Pointer &pointer) const;
		bool
		MatchesPointerScene(ecs::Store &store, const DrawList &list, const PointerDecision &decision) const;
		// Starts a drag if the press landed on something with a detector.
		//
		// @return Whether one began.
		bool BeginDrag(ecs::Store &store, const DrawList &list, const Pointer &pointer);

		// Moves the dragged element to follow the pointer.
		void ContinueDrag(ecs::Store &store, const core::Vector2 &point);

		// Applies a wheel turn to whatever under the pointer can take it.
		//
		// @return The frame that scrolled, or null.
		ecs::Entity Wheel(ecs::Store &store, const DrawList &list, const Pointer &pointer);

		// Moves a held bar's canvas to follow the pointer.
		void DragBar(ecs::Store &store, const core::Vector2 &point);

		// Takes hold of a scrolling frame's content, so a drag moves the canvas.
		//
		// **Only when the pick found nothing active**, which is the rule that
		// keeps a button inside a scrolling list clickable: a press that landed
		// on something a script can react to belongs to that thing, and only a
		// press on the frame's own background is a scroll gesture.
		//
		// @param store   The world.
		// @param list    What was drawn, for the frame's clip rectangle.
		// @param pointer The press and its collector restriction.
		// @return `true` when a frame took the press.
		// @since v0.17
		bool BeginCanvasDrag(ecs::Store &store, const DrawList &list, const Pointer &pointer);

		// Moves the held canvas to follow the pointer.
		//
		// Past the end the movement is resisted rather than refused, and how far
		// it may go is `Scrolling::Elastic`. See `gui::ScrollMotion`.
		//
		// @param store The world.
		// @param point Where the pointer is now.
		// @since v0.17
		void DragCanvas(ecs::Store &store, const core::Vector2 &point);

		// Lets go of the held canvas, so the rubber band starts coming back.
		//
		// @param store The world.
		// @since v0.17
		void ReleaseCanvas(ecs::Store &store);
		void SyncModals(ecs::Store &store, const DrawList &list);
		ecs::Entity CollectorOf(const ecs::Store &store, ecs::Entity entity) const;
		ecs::Entity ModalFor(ecs::Entity collector) const;
		bool AllowsModal(const ecs::Store &store, ecs::Entity entity) const;
		void CancelCaptureInCollector(ecs::Store &store, ecs::Entity collector);

		// A modal only owns the collector that contains its scope. Screen and
		// spatial canvases may coexist in one draw list, so one global modal would
		// turn a dialog on a surface into an invisible screen-wide input shield.
		struct ModalContext {
			ecs::Entity Collector;
			ecs::Entity Modal;
			ecs::Entity NextModal;
			ecs::Entity FocusBeforeModal;
			ecs::Entity SelectionBeforeModal;
			bool Seen = false;
		};

		static constexpr size_t MAX_MODAL_CONTEXTS = 64;
		struct ModalPreview {
			std::array<ModalContext, MAX_MODAL_CONTEXTS> Contexts{};
			size_t Count = 0;
			bool Overflow = false;
		};
		ModalPreview PreviewModals(const ecs::Store &store, const DrawList &list) const;

		std::vector<GuiEvent> Events;
		std::vector<ModalContext> ModalContexts;
		bool ModalOverflow = false;
		// --- the node canvas editor --------------------------------------------
		//
		// Selection, undo history, clipboard and the press in flight on each
		// NodeCanvas this router drives. A press holds a transient ang mirror of
		// the canvas and the angview interaction over it; what it produces -
		// element positions, the canvas pan, links, nodes - is the world's.
		// Shared rather than unique only so the router keeps its implicit copies
		// with an incomplete type; nothing copies a router mid-gesture.
		//
		// @since v0.26
		std::shared_ptr<detail::NodeCanvasEditor> Graph;

		// The pointer whose press the editor is following. The others leave it be.
		uint32_t GraphFinger = 0;

		// What `PublishInteraction` last wrote.
		//@{
		ecs::Entity PublishedHover;
		ecs::Entity PublishedPress;
		//@}
	};
}
