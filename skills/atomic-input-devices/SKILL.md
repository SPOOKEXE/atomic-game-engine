---
name: atomic-input-devices
description: Input in the Atomic engine - keys, mouse, touch, gamepads, input action maps, rebinding, rumble, VR, virtual devices and playing as another device. Use when reading controls, binding actions, adding touch or pad support, or feeding input from a program.
---

# Input and devices

Input belongs to one client. It is not saved or sent: a server hears only character moves, tool
uses and the remotes a game fires.

## Which API

| You want | Use |
|---|---|
| Named actions a player can rebind, that work on keys, pad and touch | `InputActionService` and `InputActionMap`. Prefer it for gameplay. |
| Claim a key for a while, with Roblox style priority | `ContextActionService` |
| The raw device: what is down, pointer position, gestures, pads | `UserInputService` |
| Input from software: a tracker, a wheel, a model, a test | `VirtualDeviceService` |

## Raw input

| You want | Use | Facts |
|---|---|---|
| Presses and motion | `UserInputService` (`UserInputServiceType`): `InputBegan`, `InputChanged`, `InputEnded` | Handler gets an `InputObject` (`KeyCode`, `UserInputType`, `UserInputState`, `Position`, `Delta`) and whether the interface took it. |
| Poll | `IsKeyDown`, `GetKeysPressed`, `IsMouseButtonPressed`, `GetMouseLocation`, `GetMouseDelta` | Pixels from the window's top left. |
| Mouse | `MouseBehavior` (Default, LockCenter, LockCurrentPosition), `MouseIconEnabled`, `MouseDeltaSensitivity` | A locked pointer is hidden. |
| What the player uses | `PreferredInput`, `GetLastInputType`, `LastInputTypeChanged`, `KeyboardEnabled`, `TouchEnabled`, `GamepadEnabled` | Swap prompts on change. |
| Gamepads | `GetConnectedGamepads`, `GetGamepadState`, `IsGamepadButtonDown`, `GamepadConnected` | 8 slots, `Enum.UserInputType.Gamepad1` onward. |
| Touch gestures | `TouchStarted`, `TouchMoved`, `TouchEnded`, `TouchTap`, `TouchTapInWorld`, `TouchLongPress`, `TouchPan`, `TouchPinch`, `TouchRotate`, `TouchSwipe` | Long press is half a second. |
| Focus and typing | `WindowFocused`, `WindowFocusReleased`, `GetFocusedTextBox` | Everything reads released when focus is lost. |
| Claim inputs | `ContextActionService` (`ContextActionServiceType`): `BindAction`, `BindActionAtPriority`, `UnbindAction`, `UnbindAllActions` | Higher priority hears first. Return `Enum.ContextActionResult.Pass` to let it on; nil sinks. |
| A touch button for a claim | third argument true; `SetTitle`, `SetImage`, `SetPosition`, `GetButton` | Up to 7. `GetBoundActionInfo` answers a `BoundActionInfo`. |

## Input actions

| You want | Use | Facts |
|---|---|---|
| Declare | `InputActionService` (`InputActionServiceType`): `AddMap`, `CreateAction`, `CreateContext`, `AddBinding`; or an `InputActionMap` under `ReplicatedStorage` with JSON in `Value` | Types Boolean, Scalar, Vector2, Vector3, Pose. A same name replaces the earlier one whole. |
| Controls | `keyboard/w`, `keyboard/scancode/w`, `mouse/button/primary`, `gamepad/stick/left`, `touch/pinch`, `pen/pressure`, `virtual/<definition>/<device>/<field>` | Composite bindings: two or four directions, sequences, modifiers. |
| Shape the value | `processors`: Deadzone, RadialDeadzone, Normalize, Invert, Scale, Clamp, Exponent, Curve, Threshold, SwapAxes | In order. |
| When it counts | `interaction`: Press, Release, Hold, Tap, MultiTap, Repeat, SlowPress | Time in ticks. |
| Read | `GetActionValue`, `GetActionState`, `IsActionActive`, `GetActionSignal(name, transition)`, `ActionPerformed` and its siblings | Started, Performed, Changed, Completed, Cancelled. |
| Modes | `PushContext`, `PopContext(token)`, `EnableContext`, `GetActiveContexts` | Higher priority takes the control. `modal` stops all below. |
| Prompts | `GetBindingDisplay`, `GetBindings`, `BindingsChanged` | Translated by localization tables. |
| Rebinding | `BeginRebind`, `GetRebind`, `ResolveRebind` (Replace, Swap, KeepBoth, Cancel), `CancelRebind`, `RebindChanged`, `SetBinding`, `ResetBindings`, `GetConflicts` | Saved per map name on the player's machine. The client menu's Controls page does it too. |
| Accessibility | `SetAccessibility`: dead zone, swap or invert sticks, toggles instead of holds, `StickyModifiers`, `ChordSeconds`, touch size | Per pad model with `Model`. Calibration is on the Controls page. |
| Local players | `AddLocalPlayer`, `AssignDevice`, `GetDevices`, `DeviceActivated`; map `join` | Up to 8. |
| Touch controls | map `touch` rows (Button, Stick), `GetTouchControls`, `SetTouchControls`, `IsTouchControl` | Default player scripts draw them. |
| Your own control | `OpenControls`, `SetControl`, `ReleaseControls`, `CloseControls` | Publishes `virtual/...` values from a script. |
| Rumble | `PlayRumble({Low, High, Seconds})`, `StopRumble` | 0 to 1, at most 5 s. Nil when the last used device has no motors. |

The engine's own map has `Move`, `Jump`, `Look`, `PointerLook`, `Zoom`, `ZoomStep`, `ShiftLock`,
`ToggleChat` and `Fire` in the context `Gameplay`.

## Devices

| You want | Use | Facts |
|---|---|---|
| A custom device | `VirtualDeviceService:DefineDevice` gives a `VirtualDeviceDefinition`; `CreateDevice` gives a `VirtualDevice` | Singleton or Multiple. Types Boolean, Scalar, Vector2, Vector3, Pose. 32 fields, 32 devices. |
| Feed and clean | `PushData`, `PreprocessData`, `SetProfile` (Scale, Offset, Deadzone, Press and Release, DebounceTicks) | Applied next tick. A bad sample is refused whole and fires `OnError`. |
| Watch | `OnDataReceived`, `OnValueChanged`, `OnStatusChanged`, `GetStatus`, `GetDiagnostics` | `StaleAfterTicks` puts values back to defaults. |
| From another program | run with `--device-bridge PORT`; `CreateDevice(name, {ExternalSource = ...})` | JSON lines on 127.0.0.1 with a token. `scripts/devices/atomic_devices.py`. |
| VR | `VRService`: `VREnabled`, `GetUserCFrame(Enum.UserCFrame.Head)`, `GetUserCFrameEnabled`, `RecenterUserHeadCFrame`, `UserCFrameChanged` | Only Studio's device emulator supplies a headset. No XR runtime. |
| Play as a phone or console | `client --device phone-notch --landscape` | Also `panel`, `phone-island`, `phone-compact`, `phone-android`, `tablet-10`, `tablet-11`, `tablet-13`, `console-1080`, `console-handheld`, `pc-ultrawide`, `pc-handheld`. Studio also has `vr-standalone`, `vr-pc`; the client refuses a headset. |
| A script that plays | `AutomationService` in client scripts | `TapKey`, `Click`, `TouchTap`, `SetThumbstick`. The game cannot tell it from a person. See `atomic-studio-plugins`. |

## Rules that catch mistakes

- `InputActionService` is for client scripts. A server cannot rumble or read actions: use a remote.
- A button held when its context goes live does nothing until released.
- Losing focus, unplugging or popping a context gives `Cancelled`, never `Completed`.
- A virtual device's first sample opens its controls. A button already pressed there starts no action.
- Under `client --script` a virtual device's values do not reach actions; that host never installs
  the device step. A project's world (`game::StartWorldScripts`) does.
- Only the script that made a virtual device may `PushData`; others get `NotOwner`.
- A `--headless` run, or one of set length, reads no player binding files.

## Not in the engine

`MouseIcon`, `GetStringForKeyCode`, accelerometer, gyroscope, a player mouse object, adaptive
triggers, an XR runtime.

## Examples

- [Actions.client.luau](examples/Actions.client.luau) (with [Actions.luau](examples/Actions.luau)): a map, a context and a signal.
- [RawInput.client.luau](examples/RawInput.client.luau) (with [RawInput.luau](examples/RawInput.luau)): priorities and `Pass`.
- [HandDevice.client.luau](examples/HandDevice.client.luau) (with [HandDevice.luau](examples/HandDevice.luau)): a virtual device going stale.
- [TouchButtons.client.luau](examples/TouchButtons.client.luau) (with [TouchButtons.luau](examples/TouchButtons.luau)): touch controls from a map.

## Read next

- [INPUT.md](../../docs/engine/INPUT.md): from the OS to the interface, and who gets a click.
- [INPUT_ACTIONS.md](../../docs/engine/INPUT_ACTIONS.md): every map field, gestures, pen, Studio panel.
- [VIRTUAL_DEVICES.md](../../docs/engine/VIRTUAL_DEVICES.md): definitions, the bridge, record and replay.
- Demos: `InputActions` (contexts and rebinding), `VirtualHands` (two hands over the bridge).
- Source: `mono.engine/input` (SDL to world state), `mono.engine/inputactions` (maps and evaluation).
