# input - module invariants

L12, `client` tier. Turns SDL events into `scene::InputState`,
`scene::ControllerState` and `scene::TouchState`. It says what is held and never
decides what a key means.

## Keys and events

- `KeyOf` in `Translate.cpp` is the only map from an SDL keycode to
  `scene::KeyCode`. The host's shortcuts are the `BINDINGS` table in
  `mono.client/src/Actions.cpp`. Do not scatter `SDLK_` tests through a frame loop.
- A game-facing action map would belong here, over `scene::KeyCode`.
- This module does not pump events. Some platforms need the loop on the window's
  thread, so a `Poll()` here works on Linux and fails on macOS.
- An unmapped key is dropped with a `debug` line. Run with `--log input=debug` to
  see which key to add.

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
- The first finger moves `MousePosition` and drives `PrimaryHeld`, so a tap presses
  a GUI button. It never sets a `Buttons` bit, or each click would fire twice.
- `TouchState` is a ring with a write count and needs no roll.
- `ReleaseAll` and `CancelSyntheticInput` end fingers with `Ended`, or a held
  thumbstick sticks.

`engine.input.translate` covers all of this without a window.
