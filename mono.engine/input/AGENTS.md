# input - module invariants

L12, `client` tier. Turns SDL events into `scene::InputState`,
`scene::ControllerState` and `scene::TouchState`. It says what is held and never
decides what a key means.

## Keys and events

- `KeyOf` in `Translate.cpp` is the only map from an SDL keycode to
  `scene::KeyCode`. The host's shortcuts are the `BINDINGS` table in
  `mono.client/src/Actions.cpp`. Do not scatter `SDLK_` tests through a frame loop.
- Named, rebindable game actions are `inputactions`' (L8), which this module feeds.
- This module does not pump events. Some platforms need the loop on the window's
  thread, so a `Poll()` here works on Linux and fails on macOS.
- An unmapped key is dropped with a `debug` line. Run with `--log input=debug` to
  see which key to add.

## Devices

- `DeviceAdapter` turns each event the translator handled into a `PhysicalEvent`
  with a time and a device. It watches; it may not change what the rows read.
- Stick and trigger values come from the rows the translator has just written, so
  the two cannot disagree. `AxisValue` is the one conversion.
- A key gives its letter first and its place on the board right after.
- `PlaceOf` is the only map from a scancode to a key.
- A pad that gains a mapping is a new device, because its controls have new names.
- A press held by a person and by automation is one press.
- `AutomationDriver` and the control tools build emulated events with
  `BuildAutomationEvent`, so an emulated key is one key whoever asked. The events go
  to a translator and never to the operating system.
- Nothing here logs or keeps a device path, and a serial number only as a hash
  salted with a number the host gives (`SetSalt`), or with one of this run.
- A pen is a device of its own and the mouse as well, because the platform sends both.
  The mouse's copy is marked `FromPen`, and the finger copy is dropped.

## Motors

- `RumbleOutput` is the only code that runs a pad's motors. What they should do is
  `InputActions::Rumble`'s to say.
- SDL is given short holds that are renewed, never a long one, so a host that hangs
  leaves nothing running.

## Edges need a roll

- `BeginFrame` copies each live field into its `Previous` twin: keys, buttons,
  focus, last source and the controller slots. `InputBegan`, `WindowFocused`,
  `LastInputTypeChanged` and the rest compare those pairs.
- A new field read as an edge needs its own roll. Without one the signal fires every
  frame. Test it with two presses.
- Deltas and typed text are cleared, not rolled.
- Whatever `HandleEvent` consumes stamps `LastSource`, a key release included. A
  focus change does not, since it is not a device.

## Text

- `TypedText` is what was spelled, and key bits are which keys moved. Both arrive
  for one keystroke.
- It is UTF-8. Never index or cut it by bytes.
- It stays here because `InputState` is a trivially copyable component.
  `client::Client` hands it to `gui::Type` once a frame.
- SDL sends none until the host calls `SDL_StartTextInput`. The client does so while
  a `TextBox` has focus.
- `ReleaseAll` drops it with the other deltas.

## Touch

- `HandleEvent` drops SDL's synthetic mouse events (`SDL_TOUCH_MOUSEID`), and
  `HandleFinger` records fingers in `TouchState`.
- The first finger moves `MousePosition`. A finger never sets a `Buttons` bit and
  never drives `PrimaryHeld`, which are the mouse's, or each click would fire twice.
- Every finger queues its own `PrimaryPointerSample`s, named by `Finger`, so each
  presses its own GUI button. `Finger`, `TouchEvent::Contact` and the GUI router's
  pointer id are one number; 0 is the mouse.
- Gestures are read off all held fingers: tap, long press, pan, swipe, and pinch
  with rotate. A long press needs `Advance` called with the host's clock each frame.
- `TouchState` is a ring with a write count and needs no roll.
- `ReleaseAll` and `CancelSyntheticInput` end fingers with `Ended`, or a held
  thumbstick sticks.

`engine.input.translate`, `engine.input.devices`, `engine.input.rumble` and
`engine.input.automation` cover all of this without a window or a device.
