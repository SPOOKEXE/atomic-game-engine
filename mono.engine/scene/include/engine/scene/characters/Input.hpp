#pragma once

// What the player is doing, as a world can see it.
//
// **This exists because `input` is `client` and `script` is `shared`.**
// `engine::input` owns the SDL event pump and sits at L12; a script binding is at
// L9 and may not name it. So `UserInputService` cannot read the module that
// produces its data - the state has to come to rest somewhere both can see, and
// that place is a resource on the world.
//
// The shape follows from that. **This module holds no SDL type and pumps
// nothing**: the client translates events and writes here, exactly as it walks
// `scene::Sound` rows and drives `engine::audio`. `scene` is where a fact about
// the world lives; who produced it is somebody else's business.
//
// **Keys are named, never scancoded.** `KeyCode` is Roblox's `Enum.KeyCode` in
// spelling and its ordinals are this file's own - a script says
// `Enum.KeyCode.Space` and never a number, and the number is free to move because
// nothing writes it down. The one thing that *would* pin it is a saved keybinding
// file, and there is not one; when there is, it saves names.
//
// **A server has one of these and it is empty, which is the point.** A world
// ticks the same systems whoever hosts it, so a character controller reading
// input compiles and runs on a headless server and simply finds nothing pressed.
// What crosses from a real client is `replication`'s business and not this
// file's.
//
// @tier L7 · shared

#include <engine/core/types/Vector2.hpp>
#include <engine/core/types/Vector3.hpp>

#include <cstdint>
#include <string_view>

namespace engine::scene {

	// A key, by name.
	//
	// **Roblox's `Enum.KeyCode` names, and a subset of them.** Every member here
	// is one the client's translation layer can produce; a name that mapped to
	// nothing would be offering an author completion for a key that never fires.
	//
	// The ordinals are this file's own and are free to move - nothing serialises
	// one. Scripts say `Enum.KeyCode.Space`.
	//
	// @since v0.10
	enum class KeyCode : uint16_t {
		Unknown = 0,

		A,
		B,
		C,
		D,
		E,
		F,
		G,
		H,
		I,
		J,
		K,
		L,
		M,
		N,
		O,
		P,
		Q,
		R,
		S,
		T,
		U,
		V,
		W,
		X,
		Y,
		Z,

		Zero,
		One,
		Two,
		Three,
		Four,
		Five,
		Six,
		Seven,
		Eight,
		Nine,

		Space,
		Return,
		Escape,
		Backspace,
		Tab,
		LeftShift,
		RightShift,
		LeftControl,
		RightControl,
		LeftAlt,
		RightAlt,

		Up,
		Down,
		Left,
		Right,

		F1,
		F2,
		F3,
		F4,
		F5,
		F6,
		F7,
		F8,
		F9,
		F10,
		F11,
		F12,
		// "/", which opens the default chat entry.
		Slash,

		// The keyboard bitset ends here. Controller buttons live in
		// `ControllerState`, so adding them does not move `InputState`'s saved
		// layout.
		KeyboardCount,

		ButtonA = KeyboardCount,
		ButtonB,
		ButtonX,
		ButtonY,
		ButtonL1,
		ButtonR1,
		ButtonL2,
		ButtonR2,
		ButtonL3,
		ButtonR3,
		ButtonStart,
		ButtonSelect,
		DPadUp,
		DPadDown,
		DPadLeft,
		DPadRight,
		Thumbstick1,
		Thumbstick2,

		// Not a key. The count, for the bitset below.
		Count,
	};

	// A mouse button or a wheel, in the same space as a key.
	//
	// **Separate from `KeyCode` rather than appended to it**, which is Roblox's
	// split and is the one that keeps `IsKeyDown` honest: a caller asking whether
	// a key is down should not be able to pass a mouse button and get an answer.
	//
	// @since v0.10
	enum class MouseButton : uint8_t {
		Left = 0,
		Right = 1,
		Middle = 2,

		// Not a button. The count.
		Count,
	};

	// Where one input came from, which is what `Enum.UserInputType` names.
	//
	// **A superset of `MouseButton`, sharing its first three ordinals**, and the
	// overlap is deliberate rather than a coincidence to be tidied away:
	// `UserInputService:IsMouseButtonPressed` takes an `Enum.UserInputType` and
	// casts the ordinal it resolves straight to a `MouseButton`, so the buttons
	// have to come first and keep their numbers. The `static_assert`s in
	// `Input.cpp` are what hold that rather than a comment.
	//
	// The sources that are not mouse buttons exist because an `InputObject` has to be able
	// to say where an event came from, and `MouseButton1..3` can only describe a
	// click - a key press, a pointer move and a wheel notch had no spelling at
	// all. Roblox's `Enum.UserInputType` is longer than this; every member absent
	// here is one nothing in this engine can produce, which is `KeyCode`'s own
	// rule about offering completion for a key that never fires.
	//
	// @since v0.16
	enum class InputSource : uint8_t {
		MouseButton1 = 0,
		MouseButton2 = 1,
		MouseButton3 = 2,

		Keyboard = 3,
		MouseMovement = 4,
		MouseWheel = 5,
		Gamepad1 = 6,
		Gamepad2,
		Gamepad3,
		Gamepad4,
		Gamepad5,
		Gamepad6,
		Gamepad7,
		Gamepad8,
		// A finger on a touch screen. Every contact reports as this one source;
		// `TouchEvent::Contact` tells contacts apart.
		Touch,

		// Not a source. The count.
		Count,
	};

	// How the pointer behaves while the game has focus.
	//
	// @since v0.10
	enum class MouseBehavior : uint8_t {
		// Free to move and visible. The ordinary case.
		Default = 0,

		// Held at the centre and hidden, which is what a first-person or
		// shift-locked camera needs: the pointer stops existing and its *motion*
		// becomes the camera's input.
		LockCenter = 1,

		// Held where it is and hidden. What a drag-to-rotate gesture wants, so
		// the pointer is back where it started when the drag ends.
		LockCurrentPosition = 2,
	};

	// Every key and button, as bits.
	//
	// **A bitset rather than an array of bools**, because this is copied into a
	// snapshot and compared frame to frame: 96 keys as bytes is 96 bytes and as
	// bits is 12, and the frame-to-frame compare that produces `InputBegan` is
	// then a handful of integer XORs rather than a loop.
	//
	// @since v0.10
	struct KeyBits {
		// One bit per `KeyCode`, in ordinal order.
		uint64_t Words[(static_cast<size_t>(KeyCode::KeyboardCount) + 63) / 64] = {};

		// Whether a key's bit is set.
		//
		// @param key The key.
		// @return `true` when it is down.
		bool Has(KeyCode key) const {
			const auto index = static_cast<size_t>(key);
			return index < static_cast<size_t>(KeyCode::KeyboardCount) &&
				   (Words[index / 64] & (1ull << (index % 64))) != 0;
		}

		// Sets or clears a key's bit.
		//
		// @param key  The key.
		// @param down Whether it is down.
		void Set(KeyCode key, bool down) {
			const auto index = static_cast<size_t>(key);
			if (index >= static_cast<size_t>(KeyCode::KeyboardCount)) {
				return;
			}
			const uint64_t bit = 1ull << (index % 64);
			if (down) {
				Words[index / 64] |= bit;
			} else {
				Words[index / 64] &= ~bit;
			}
		}

		// Reports whether any bit is set.
		//
		// @return `true` when at least one key is down.
		bool Any() const {
			for (const uint64_t word : Words) {
				if (word != 0) {
					return true;
				}
			}
			return false;
		}
	};

	// The stable controller slots exposed as `Gamepad1` through `Gamepad8`.
	//
	// @since v0.21
	inline constexpr size_t MAX_CONTROLLERS = 8;

	// A standardized gamepad button, or the corresponding raw joystick button.
	//
	// @since v0.21
	enum class ControllerButton : uint8_t {
		A,
		B,
		X,
		Y,
		LeftShoulder,
		RightShoulder,
		LeftTrigger,
		RightTrigger,
		LeftStick,
		RightStick,
		Start,
		Select,
		DPadUp,
		DPadDown,
		DPadLeft,
		DPadRight,
		Count,
	};

	// A standardized gamepad axis, normalized to a float by the input adapter.
	//
	// @since v0.21
	enum class ControllerAxis : uint8_t {
		LeftX,
		LeftY,
		RightX,
		RightY,
		LeftTrigger,
		RightTrigger,
		Count,
	};

	// One connected gamepad or raw joystick, normalized for a world.
	//
	// @since v0.21
	struct ControllerSlot {
		// Current, previous and tick-latched standardized button bits.
		//@{
		uint32_t Buttons = 0;
		uint32_t PreviousButtons = 0;
		uint32_t PressedButtons = 0;
		//@}

		// Current and previous normalized axis values.
		//@{
		float Axes[static_cast<size_t>(ControllerAxis::Count)] = {};
		float PreviousAxes[static_cast<size_t>(ControllerAxis::Count)] = {};
		//@}

		// Current and previous connection state.
		//@{
		bool Connected = false;
		bool PreviousConnected = false;
		//@}

		// Whether SDL recognized this as a standardized gamepad.
		bool Mapped = false;

		// Keeps the serialized layout explicitly initialized.
		uint8_t Reserved = 0;

		// Reports whether a button is currently held.
		bool IsDown(ControllerButton button) const {
			return (Buttons & (1u << static_cast<uint8_t>(button))) != 0;
		}

		// Reports a button's up-to-down edge in this frame.
		bool WasPressed(ControllerButton button) const {
			const uint32_t bit = 1u << static_cast<uint8_t>(button);
			return (Buttons & bit) != 0 && (PreviousButtons & bit) == 0;
		}

		// Reports a button's down-to-up edge in this frame.
		bool WasReleased(ControllerButton button) const {
			const uint32_t bit = 1u << static_cast<uint8_t>(button);
			return (Buttons & bit) == 0 && (PreviousButtons & bit) != 0;
		}
	};

	// Controller input is separate from `InputState` so its addition does not
	// rewrite the established keyboard and pointer save layout.
	//
	// @since v0.21
	struct ControllerState {
		// Stable Gamepad1 through Gamepad8 slots.
		ControllerSlot Slots[MAX_CONTROLLERS];

		// Retains button presses until the simulation tick consumes them.
		void LatchPresses() {
			for (ControllerSlot &slot : Slots) {
				slot.PressedButtons |= slot.Buttons & ~slot.PreviousButtons;
			}
		}

		// Clears every retained button press after a simulation tick.
		void ConsumeTaps() {
			for (ControllerSlot &slot : Slots) {
				slot.PressedButtons = 0;
			}
		}

		// Reports whether at least one controller slot is connected.
		bool AnyConnected() const {
			for (const ControllerSlot &slot : Slots) {
				if (slot.Connected) {
					return true;
				}
			}
			return false;
		}

		// Reports whether a connection, button or axis changed this frame.
		bool HasFrameEvents() const {
			for (const ControllerSlot &slot : Slots) {
				if (slot.Connected != slot.PreviousConnected || slot.Buttons != slot.PreviousButtons) {
					return true;
				}
				for (size_t axis = 0; axis < static_cast<size_t>(ControllerAxis::Count); axis++) {
					if (slot.Axes[axis] != slot.PreviousAxes[axis]) {
						return true;
					}
				}
			}
			return false;
		}
	};

	// Returns the script-facing key name for a standardized button.
	KeyCode KeyOf(ControllerButton button);

	// The most touch contacts tracked at once. A finger past this is ignored
	// until one of the tracked ones lifts.
	//
	// @since v0.26
	inline constexpr size_t MAX_TOUCHES = 10;

	// How many touch events a world keeps for readers that run less often than
	// input is written. A reader more than this far behind loses the oldest.
	//
	// @since v0.26
	inline constexpr size_t TOUCH_EVENT_CAPACITY = 64;

	// What one touch event reports.
	//
	// @since v0.26
	enum class TouchEventKind : uint8_t {
		// A finger landed.
		Started,
		// A finger moved.
		Moved,
		// A finger lifted or the platform cancelled it.
		Ended,
		// A finger lifted soon after landing, without travelling far or pinching.
		Tap,
		// Two fingers moved apart or together.
		Pinch,
	};

	// Where a pinch is, as `Enum.UserInputState` spells it.
	//
	// @since v0.26
	enum class TouchGesturePhase : uint8_t {
		Begin,
		Change,
		End,
	};

	// One touch edge or gesture, in window pixels.
	//
	// Contact events (`Started`, `Moved`, `Ended`, `Tap`) describe one finger.
	// A `Pinch` describes two: `Position` and `Other` are the two fingers.
	//
	// @since v0.26
	struct TouchEvent {
		// The finger's position, or the first pinching finger's.
		core::Vector2 Position;
		// Motion since this finger's previous event.
		core::Vector2 Delta;
		// Where the finger landed. Read by the script pump to decide whether
		// the touch began on the 2D interface.
		core::Vector2 StartPosition;
		// The second pinching finger. Zero for a contact event.
		core::Vector2 Other;
		// A pinch's distance over its distance when it began.
		float Scale = 1.0f;
		// How fast `Scale` changed, per second.
		float Velocity = 0.0f;
		// A per-finger number, stable from `Started` to `Ended`. Never zero.
		uint32_t Contact = 0;
		TouchEventKind Kind = TouchEventKind::Started;
		TouchGesturePhase Phase = TouchGesturePhase::Begin;
		// Explicit padding, so a save carries no unwritten bytes.
		uint8_t Reserved[2] = {};
	};

	// The touch screen, as a world can see it.
	//
	// **A ring of events rather than a set of contacts with `Previous` twins.**
	// A finger can land and lift between two script ticks, and a tap is nothing
	// but that. Each reader keeps the count it last read up to, so nothing is
	// read twice and nothing is missed until it falls `TOUCH_EVENT_CAPACITY`
	// behind. The client writes a whole copy each frame; nothing in a world
	// appends.
	//
	// Separate from `InputState` so touch does not move that type's saved
	// layout, which is `ControllerState`'s reason too.
	//
	// @since v0.26
	struct TouchState {
		// Event `n` (counting from zero) is at `Events[n % TOUCH_EVENT_CAPACITY]`.
		TouchEvent Events[TOUCH_EVENT_CAPACITY];
		// Events ever written.
		uint64_t Written = 0;
		// Fingers down now.
		uint32_t Active = 0;
		// Whether the machine has a touch screen or a touch has been seen.
		// `UserInputService.TouchEnabled`.
		bool Enabled = false;
		// Explicit padding, so a save carries no unwritten bytes.
		uint8_t Reserved[3] = {};

		// Appends one event, overwriting the oldest once the ring is full.
		void Push(const TouchEvent &event) {
			Events[Written % TOUCH_EVENT_CAPACITY] = event;
			Written++;
		}

		// The event numbered `index`, which must be in `[Oldest(), Written)`.
		const TouchEvent &At(uint64_t index) const {
			return Events[index % TOUCH_EVENT_CAPACITY];
		}

		// The oldest event still held.
		uint64_t Oldest() const {
			return Written > TOUCH_EVENT_CAPACITY ? Written - TOUCH_EVENT_CAPACITY : 0;
		}
	};

	// The `Enum.UserInputState` member a pinch phase reports as.
	const char *Describe(TouchGesturePhase phase);

	// What the player is doing this frame.
	//
	// A resource: there is one player at a keyboard and nothing iterates them.
	//
	// **Both `Down` and `Previous` are kept**, because the difference between them
	// is what `InputBegan` and `InputEnded` are. Deriving the edges where the
	// events arrive would put the answer in the client, where a script cannot
	// reach it, and would make "was this key down last frame" a question only one
	// module could ask.
	//
	// @since v0.10
	struct InputState {
		// Which keys are down now.
		KeyBits Down;

		// Which were down when the previous frame's input was written.
		KeyBits Previous;

		// Which keys have gone down since a tick last consumed the edges.
		//
		// **The frame/tick mismatch, made a field instead of a workaround.**
		// `Down` and `Previous` answer "was this pressed *this frame*", and a
		// frame is the wrong unit for anything the simulation acts on: frames
		// outnumber ticks, so a key tapped and released between two ticks was
		// pressed on a frame no tick ever looked at. A jump read that way is
		// dropped about two times in three, and both hosts had independently
		// grown the same private latch to hide it - `PlayLink::PendingJump` and
		// `client::Client::PendingJump`, each bypassing `InputState` entirely
		// and each having to be wired to its own character by hand.
		//
		// **Sticky until `ConsumeTaps`**, which is what makes it correct rather
		// than merely longer-lived: the writer ORs every frame's press edge in
		// here, and the tick that acts on it clears it. Nothing is read twice
		// and nothing is missed.
		//
		// `WasKeyPressed` deliberately does *not* consult this - a script's
		// `InputBegan` is a per-frame event and must stay one. `WasKeyTapped`
		// is the tick-shaped question.
		KeyBits Pressed;

		// Where the pointer is, in pixels from the top-left of the window.
		core::Vector2 MousePosition;

		// How far it moved since the last frame, in pixels.
		//
		// **Carried rather than derived from two positions**, because under
		// `LockCenter` the position does not change - the pointer is held at the
		// centre and only the motion is real. A camera that differenced positions
		// would stop turning the moment it locked, which is exactly when it needs
		// to turn.
		core::Vector2 MouseDelta;

		// How far the wheel has turned since the last frame, in notches.
		float WheelDelta = 0.0f;

		// `UserInputService.MouseDeltaSensitivity`: the scale
		// `GetMouseDelta` applies. Written by scripts and kept across the
		// host's per-frame overwrite, like `Behaviour`.
		float MouseDeltaSensitivity = 1.0f;

		// Pointer motion since the client's scripts last rendered a frame, in
		// pixels. `LatchPresses` adds each input write's `MouseDelta`, and the
		// render-stepped barrier clears it, so a camera script that runs once per
		// presented frame sees every input write's motion even when input is
		// written more often than frames are presented.
		core::Vector2 FrameMouseDelta;

		// Which mouse buttons are down, one bit each.
		uint8_t Buttons = 0;

		// Which were down last frame.
		uint8_t PreviousButtons = 0;

		// Which buttons have gone down since a tick last consumed the edges.
		//
		// **`Pressed`, one field along, and it was missing for exactly as long
		// as a mouse button had nothing acting on it.** The frame/tick argument
		// above `Pressed` is about a *key*, and it is about a key only because
		// jump was the first thing a simulation acted on: frames outnumber
		// ticks, so a click that began and ended between two ticks happened on
		// a frame no tick ever looked at, and roughly two clicks in three are
		// lost. The input loss went unnoticed while no gameplay consumed clicks.
		//
		// **Taken out of `Reserved` rather than added to the end**, so `sizeof`
		// is still 56 and no save format moved. The byte was already being
		// written; it simply had no name.
		//
		// @since v0.15
		uint8_t PressedButtons = 0;

		// How the pointer should behave.
		//
		// **Written by a script and read by the client**, which is one of the two
		// fields here that travel in that direction.
		// `UserInputService.MouseBehavior` is a property an author sets, and the
		// client applies it to the window on the next frame - so this resource is
		// the seam in both directions rather than a one-way report.
		MouseBehavior Behaviour = MouseBehavior::Default;

		// Whether the pointer is drawn at all.
		//
		// **The second field travelling towards the window**, and it is separate
		// from `Behaviour` because Roblox's two are: a menu wants the pointer
		// visible and free, an inventory screen wants it visible while the camera
		// stays locked, and folding the two into one enum would make
		// `MouseIconEnabled = false` unspellable without also changing how the
		// pointer moves.
		//
		// **`LockCenter` hides it regardless**, because a pointer held at the
		// centre of the window is not a pointer any more - see the client's
		// `SDL_SetWindowRelativeMouseMode` call, where relative mode owns the
		// cursor and this is the request that applies to every other mode.
		bool MouseIconEnabled = true;

		// Which device produced the most recent input, and which produced the one
		// before it.
		//
		// **A pair for `WasFocusGained`'s reason**: `LastInputTypeChanged` is an
		// *edge*, and an edge is the difference between two frames. Deriving it in
		// whoever pumps the events would put the answer in the client, where a
		// script cannot reach it.
		//
		// **`Keyboard` on a world nobody has touched**, rather than a fourth
		// "None" member nothing else in the engine can produce. Roblox answers
		// `Enum.UserInputType.None` there and this engine has no such member for
		// the reason `InputSource` gives - every member is one something can
		// produce - so the honest default is the device a headless world would
		// have if it had one, and the *edge* is what a script watches anyway.
		//@{
		InputSource LastSource = InputSource::Keyboard;
		InputSource PreviousLastSource = InputSource::Keyboard;
		//@}

		// Whether the window has keyboard focus.
		//
		// **Everything reads as released when it does not**, and the client is
		// what enforces that: alt-tabbing away while holding W must not leave a
		// character walking forever, which is the bug every engine ships once.
		bool Focused = true;

		// Whether it had focus when the previous frame's input was written.
		//
		// **The third `Previous` field, and it is here for the reason the other
		// two are**: `UserInputService.WindowFocused` and `WindowFocusReleased`
		// are *edges*, and an edge is the difference between two frames. Deriving
		// it in whoever pumps the events would put the answer in the client, where
		// a script cannot reach it, and would make "did we have focus last frame"
		// a question only one module could ask.
		//
		// **Taken out of `Reserved` rather than added to the end**, so `sizeof` is
		// still 64 and a save written before this reads back unchanged. The bytes
		// were already being written; they simply had no name.
		bool PreviousFocused = true;

		// Explicit padding, so the object representation a snapshot writes holds
		// no uninitialised bytes.
		//
		// **It has to reach the end or it is not doing the job it is here for.**
		// The members above end at 89 and the type aligns to 8, so seven declared
		// bytes are what stops the compiler inserting seven nobody named - and
		// those would be written to a save file by `Column::Write`, which sends
		// `sizeof(T)` bytes and does not know which of them a member claimed.
		// This is the only component in the module where that was got wrong
		// once, and the rest are the reason the rule is worth keeping.
		//
		// **Seven, because `MouseDeltaSensitivity` and `FrameMouseDelta` grew
		// the object to 96 on purpose.** Twelve bytes did not fit in the three
		// that were left. A field taken out of here costs nothing; one added at
		// the end rewrites the layout `Column::Write` sends. `SIZE_IS_PINNED` in
		// `Input.cpp` is what checks it.
		uint8_t Reserved[7] = {};

		// Whether a key is down now.
		//
		// @param key The key.
		// @return `true` when it is down.
		bool IsKeyDown(KeyCode key) const {
			return Down.Has(key);
		}

		// Whether a key went down since the previous frame.
		//
		// @param key The key.
		// @return `true` on the frame it was pressed.
		bool WasKeyPressed(KeyCode key) const {
			return Down.Has(key) && !Previous.Has(key);
		}

		// Whether a key came up since the previous frame.
		//
		// @param key The key.
		// @return `true` on the frame it was released.
		bool WasKeyReleased(KeyCode key) const {
			return !Down.Has(key) && Previous.Has(key);
		}

		// Records this frame's press edges, so a tick can still see them, and
		// adds this write's pointer motion to `FrameMouseDelta`.
		//
		// **Called by whoever writes `Down`, once per frame, after it is
		// filled.** It is the writer's job rather than the reader's because
		// only the writer knows a frame happened: a reader that latched on its
		// own would collapse two presses in one tick into one.
		void LatchPresses() {
			for (size_t word = 0; word < sizeof(Down.Words) / sizeof(Down.Words[0]); word++) {
				Pressed.Words[word] |= Down.Words[word] & ~Previous.Words[word];
			}

			// **The buttons in the same call, because they are the same
			// mistake.** Two calls would be two things a writer has to remember
			// and one of them would be forgotten the first time somebody added a
			// second input path - which is precisely how `PlayLink::PendingJump`
			// and the client's own latch came to exist side by side.
			PressedButtons |= static_cast<uint8_t>(Buttons & ~PreviousButtons);
			FrameMouseDelta = FrameMouseDelta + MouseDelta;
		}

		// Whether a key went down since a tick last consumed the edges.
		//
		// **What a simulation should ask instead of `WasKeyPressed`.** A tap
		// that began and ended between two ticks is invisible to the frame-shaped
		// question and answered correctly by this one.
		//
		// **The latch alone, and deliberately not `|| WasKeyPressed(key)`.**
		// Folding the live frame edge in here would put a bit in the answer that
		// `ConsumeTaps` cannot clear, and ticks are not rationed to one per
		// frame: a host catching up runs several between two writes, and the
		// second would read the same press the first had just consumed. One
		// press, two jumps. `LatchPresses` already folds the current frame's
		// edge into `Pressed`, so nothing is lost by asking only the latch.
		//
		// @param key The key.
		// @return `true` when it was pressed since the last `ConsumeTaps`.
		bool WasKeyTapped(KeyCode key) const {
			return Pressed.Has(key);
		}

		// Forgets the latched press edges.
		//
		// **Once per tick, by the one consumer that acts on them.** Two callers
		// would mean the second never sees a tap the first cleared, which is the
		// dropped jump again with an extra step.
		void ConsumeTaps() {
			ConsumeKeyTaps();
			ConsumeButtonTaps();
		}

		// Forgets the latched key edges alone.
		//
		// Movement can clear a latched jump after submission without consuming
		// button presses that another input consumer may still need. `ConsumeTaps`
		// remains available to clear both kinds of press together.
		//
		// @since v0.15
		void ConsumeKeyTaps() {
			Pressed = KeyBits{};
		}

		// Forgets the latched button edges alone.
		//
		// @since v0.15
		void ConsumeButtonTaps() {
			PressedButtons = 0;
		}

		// Whether a mouse button went down since a tick last consumed the edges.
		//
		// **What a simulation should ask instead of `WasButtonPressed`**, for
		// the reason `WasKeyTapped` gives one field up: a click that began and
		// ended between two ticks is invisible to the frame-shaped question.
		//
		// The latch alone, deliberately, exactly as `WasKeyTapped` is - a host
		// catching up runs several ticks between two writes, and folding the
		// live frame edge in here would let the second read the same click the
		// first had just consumed. One click, two shots.
		//
		// @param button The button.
		// @return `true` when it was pressed since the last `ConsumeTaps`.
		// @since v0.15
		bool WasButtonTapped(MouseButton button) const {
			return (PressedButtons & (1u << static_cast<uint8_t>(button))) != 0;
		}

		// Whether a mouse button is down now.
		//
		// @param button The button.
		// @return `true` when it is down.
		bool IsButtonDown(MouseButton button) const {
			return (Buttons & (1u << static_cast<uint8_t>(button))) != 0;
		}

		// Whether a mouse button went down since the previous frame.
		//
		// @param button The button.
		// @return `true` on the frame it was pressed.
		bool WasButtonPressed(MouseButton button) const {
			const uint8_t bit = 1u << static_cast<uint8_t>(button);
			return (Buttons & bit) != 0 && (PreviousButtons & bit) == 0;
		}

		// Whether a mouse button came up since the previous frame.
		//
		// @param button The button.
		// @return `true` on the frame it was released.
		bool WasButtonReleased(MouseButton button) const {
			const uint8_t bit = 1u << static_cast<uint8_t>(button);
			return (Buttons & bit) == 0 && (PreviousButtons & bit) != 0;
		}

		// Whether the window took focus since the previous frame.
		//
		// @return `true` on the frame it was gained.
		bool WasFocusGained() const {
			return Focused && !PreviousFocused;
		}

		// Whether the window lost focus since the previous frame.
		//
		// **The frame this is true on is also the frame every held key reports
		// released**, because `input::Translator::ReleaseAll` clears `Down` and
		// leaves `Previous` alone. A listener therefore sees the focus change and
		// the releases it caused in the same pump, which is what makes the two
		// consistent rather than merely both present.
		//
		// @return `true` on the frame it was lost.
		bool WasFocusLost() const {
			return !Focused && PreviousFocused;
		}

		// Whether the player changed device since the previous frame.
		//
		// **What `UserInputService.LastInputTypeChanged` is**, and it is an edge
		// for the reason the two focus questions are: a place that swaps its
		// prompts between "press E" and "click here" wants the moment the answer
		// changed, not the answer.
		//
		// @return `true` on the frame the device changed.
		bool WasLastSourceChanged() const {
			return LastSource != PreviousLastSource;
		}

		// Whether this frame has anything an event-driven input service can fire.
		//
		// The script pumps used to discover the ordinary empty answer by asking
		// about every key and button separately. A world with a VM paid that scan
		// on every heartbeat even while the window was untouched. The state already
		// stores its edges as whole words, so the empty path is a handful of word
		// compares and does not enter either language runtime.
		bool HasFrameEvents() const {
			for (size_t word = 0; word < sizeof(Down.Words) / sizeof(Down.Words[0]); word++) {
				if (Down.Words[word] != Previous.Words[word]) {
					return true;
				}
			}
			return Buttons != PreviousButtons || MouseDelta.X != 0.0f || MouseDelta.Y != 0.0f ||
				   WheelDelta != 0.0f || Focused != PreviousFocused || LastSource != PreviousLastSource;
		}
	};

	// The name a key is known by.
	//
	// **Round-trips**, unlike `Describe(BodyKind)` - these are the names
	// `ecs::EnumTable` registers and a script compares against, so they are the
	// surface rather than a diagnostic.
	//
	// @param key The key.
	// @return A view valid for the lifetime of the process.
	const char *Describe(KeyCode key);

	// The key a name refers to.
	//
	// @param name The name, as `Describe` spells it.
	// @return The key, or `KeyCode::Unknown`.
	KeyCode KeyFromName(std::string_view name);

	// The name a mouse button is known by.
	//
	// **Delegates to `Describe(InputSource)` rather than holding a table of its
	// own**, because the two would be the same three strings and the pair that
	// drifts is the pair a script compares against.
	//
	// @param button The button.
	// @return A view valid for the lifetime of the process.
	const char *Describe(MouseButton button);

	// The name an input source is known by.
	//
	// **Round-trips**: these are the members `ecs::EnumTable` registers as
	// `Enum.UserInputType`, so they are the surface rather than a diagnostic.
	//
	// @param source The source.
	// @return A view valid for the lifetime of the process.
	const char *Describe(InputSource source);
}
