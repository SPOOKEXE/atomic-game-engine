# Input plan

**Status: the parts here are open.** Actions, devices, touch controls, rumble, profiles and the Studio panel are built
([input actions](../engine/INPUT_ACTIONS.md)), as are scripted devices ([virtual devices](../engine/VIRTUAL_DEVICES.md))
and the [device emulator](../engine/DEVICE_EMULATOR.md). Ready-made devices, bridge version 2 and the emulator's body
devices are on the roadmap for v0.29. The rest has no version. Checked against `8ef3b6cb4` on 2027-01-02.

Headsets, trackers, suits and their permissions are the [VR and body devices plan](vr-and-devices.md). Phones are the
[Android and iOS plan](MOBILE.md).

## Rules that bind what is missing

- SDL types, instance ids and window pointers stay in `mono.engine/input`. Nothing of them goes to a world, a save, a
  script, a recording or a message. The event loop stays on the thread that owns the window.
- `scene::InputState` keeps its pinned layout. A new kind of device gets a resource of its own.
- Text is never rebuilt from key presses. Committed text, text being composed and keys are three paths.
- The simulation reads one sample a tick. Time in a hold, a tap or a sequence is ticks.
- Every queue, table and list has a limit and a counter for what did not fit.
- Output such as rumble or light is a path of its own with limits. It is not input with a minus sign. It ends with the
  focus, the device, the world and its owner.
- A script cannot claim to be hardware. An action's value never decides anything on a server: only a checked intent
  does.
- No serial number, device path or address in a log, a save or a file. A salted hash stays on the machine.
- Steady input allocates nothing, and a closed panel reads nothing.

## Not checked on real devices

No physical pad, joystick, pen or touch screen was tried, and no Windows or macOS run. The tests use made-up SDL events
on Linux. What is needed is a table with a row for each device, way to connect, system and what was seen:

| Family | What to check |
|---|---|
| Xbox, DualShock, DualSense, Switch Pro and other pads SDL knows | found at the start, plugged in later, button names, back after a loss by cable and by Bluetooth, motors, let go on focus loss |
| joysticks, flight sticks, wheels | numbered controls, the calibration, a control past the limits is ignored |
| pen | pressure, tilt, eraser, barrel buttons, one stroke is one press |
| touch screen | the controls, gestures beside a held stick |
| camera hands through `hand_tracker.py --camera` | the way from a real camera. The recording in the repository is synthetic |

## Text input

| Missing | Evidence | Matters because |
|---|---|---|
| SDL is never told where the text box is | no `SDL_SetTextInputArea` in the tree. `Client.cpp` calls `SDL_StartTextInput` alone | the list of candidates of an input method is not beside the box, and a phone's keyboard covers it ([K10](MOBILE.md#known)) |
| A played world in Studio does not show text being composed | the client fills `GuiFrameInput::Composition`, and `Editor::RouteViewportGuiKeyboard` in `mono.studio/src/Overlay.cpp` fills only `KeyPresses`, `Controllers` and `Edits` | Japanese or Chinese typed in Studio Play appears only when it is committed, unlike in the client |

Done when Japanese text can be composed in a `TextBox` of both programs, with the candidates beside the box, and
losing the focus half way commits nothing.

## Devices

**Joysticks without a known layout.**

- Actions read 32 buttons, 16 axes and 4 hats (`Control.hpp`). `UserInputService` reads the first 16 buttons, 6 axes and
  hat 0 as if they were a pad's (`Translate.cpp`), so button 0 looks like the south button. That is a guess and not a
  layout. There is no page where a person says which control is which, and no reading of a mapping file.
- Force feedback for wheels and sticks: no haptic call of SDL is used.

**Pads.**

- The touchpad and the motion sensors of a pad are not read. `GyroscopeEnabled` and `AccelerometerEnabled` always answer
  false.
- The colour light is not set. Triggers that push back are not either: each maker has its own commands, and SDL has none
  in common.
- Prompts name a pad's buttons by place, "Pad South", on every model. A DualSense, an Xbox pad and a Switch pad each
  print something else there. The model is known (`ModelOf`), so names or pictures for each family could come from it.

**Keys and mouse.**

- `UserInputService` has three mouse buttons and the vertical wheel. Side buttons and the sideways wheel reach named
  actions only. It has no signals for a pen.
- The default map binds `keyboard/w`, `a`, `s`, `d` by letter, because that is what `Enum.KeyCode.W` means in a script.
  On a layout such as AZERTY those letters are not together. `keyboard/scancode/w` exists, and the default map could use
  it. Open question: that changes what the map says about the key, so the prompt must show the letter that is printed
  there.
- A pad does nothing while another program has the focus. To allow it would need a setting of the host, off at the
  start.

## Touch

- **A gesture in one part of the screen.** All gestures are for the whole screen. Nothing in the engine asks for a part.
- **Pressure.** `scene::TouchEvent` has no field for it.
- **A control that is neither a button nor a stick.** `TouchControlKind` has those two. A game draws its own wheel and
  publishes it with `OpenControls`.

## Actions

- **`SimulationUse`, `DefaultValue` and `NetworkPolicy` of an action.** Every action has a tick and a frame view, rests
  at zero, and stays on the client. What crosses is the character's intent and a game's own remotes. They are worth
  adding only with something that reads them, such as a declared intent for vehicles. Such a message needs a version,
  limits for each number, the tick it answers, and a check of who drives what.
- **Smoothing and pixel density as processors.** Refused for now. Smoothing makes every turn late, no action of the
  engine wants it, and a script can smooth what it reads. Fingers are in points already, and a mouse counts and has no
  pixels.
- **Two or more keyboards or mice** are one device each, for one player.

## More than one player on a client

Up to eight local players have their own pads, contexts, profiles and actions. They share one character and one picture,
because a client has one `LocalPlayer`. Missing are a character and an intent for each, a camera and a part of the
window for each ([camera plan](camera-and-feel.md)), and the focus of the interface for each. Possession is the
[character plan](characters.md)'s.

Rules: one pad drives one player. A player who leaves lets go of everything and does not destroy the character. A change
of character gives the old one a neutral intent in the same step.

## Measuring and recording

- **Delay past the tick.** The trace and the bench give p50, p95, p99 and worst from an event to its tick and to the
  tick's end. Nothing measures from there to the picture, the server or its correction. Report the local answer apart
  from the way to the server and back.
- **A file of what the actions said**, with contexts and revisions. A saved trace is the physical one. The Monitor shows
  what the actions make of it when it is played.
- **What a trace and the test button cannot press**: fingers, a pen, side buttons of a mouse, a joystick without a
  layout, and a virtual device.

## Virtual devices

Not built. Today each game writes its own schema for a hand or a tracker, and a program on the bridge can send but not
receive.

### Ready-made devices and outputs

**Ready-made definitions**, as one shared Luau module, so that a game, a recording, a program and later an XR runtime
agree on the names. All fit the limit of 32 values:

| Definition | Values | Fed by |
|---|---|---|
| `TrackedHand`, one for each hand | 26 joint poses, tracked, pinch, grip | MediaPipe, the emulator, OpenXR hands |
| `BodyTrackers`, one for a person | 17 poses, one for each tracker role | OSC trackers such as SlimeVR, the emulator, OpenXR trackers |
| `Gaze`, one for a person | a pose, and whether it is good enough to aim by | the emulator, OpenXR eye gaze |

A full set for one person is four devices of the 32. The [VR and body devices plan](vr-and-devices.md#named-devices) has
the roles, the formats and the order of work (its N2). A MediaPipe hand has 21 landmarks and no wrist position in the
room: joints it does not have stay at their default and say so by their validity.

**Outputs over the bridge.** A program may offer an output in its hello and then gets lines that say what to play. Suits
such as OWO need this, since their SDK does not run everywhere we do. The hello of today refuses a member it does not
know, so this is feed version 2, and version 1 keeps working. A script still cannot claim an output. The effects are in
[body haptics](vr-and-devices.md#body-haptics) (slice H3), the person's switches and limits in the
[device permissions](vr-and-devices.md#device-permissions).

### Limits worth lifting

- A device's `Profile` is given by the script each time. A person's calibration is not kept between runs, as the one of
  a pad is.
- Only the script that made a device may write to it. There is no way to hand that right to another script on purpose.
- 21 devices can drive actions at once, and 32 can exist.
- A definition is made by a script only. The first design also let a project carry definitions as content. Nobody has
  asked for it since.

## Emulator: more headset classes and body devices

Not built (N3 of the [VR and body devices plan](vr-and-devices.md#order-for-these-devices)). Presets keep naming a class
and not a product.

| Preset | Picture for each eye | Stands for |
|---|---|---|
| `vr-standalone`, today | 2064 x 2208 | Quest 3 |
| `vr-standalone-square` (new) | 2160 x 2160 | Steam Frame |
| `vr-pc`, today | 1440 x 1600 | Index, Vive Pro Eye |
| `vr-pc-early` (new) | 1080 x 1200 | the first Rift, Vive |
| `vr-pc-dense` (new) | 2560 x 2560 | Bigscreen Beyond 2 |

The fields of view of the new ones have to be read from a runtime or the maker before they are written down.

Options for a headset, each writing the [ready-made devices](#ready-made-devices-and-outputs) as a real source would:

- **Trackers:** a standing, sitting and walking body with 3, 6, 8 or 17 trackers, and a button that loses one.
- **Suit:** a made-up one that can be plugged in and pulled out, to walk through the
  [permissions](vr-and-devices.md#device-permissions).
- **Gaze:** the mouse while a key is held. Off is the start, as it is on a real headset.
- **Fingers:** open, point, pinch and fist.
- **Haptics:** the virtual vest of [body haptics](vr-and-devices.md#haptics-slices) (H2).

Also open: the client refuses a headset, because only Studio has a pose to give it. Lens distortion and lopsided
projections are not emulated. They come with a real runtime.

## Not doing

- Actions as a graph of nodes. Actions and bindings are rows in order, and a table shows types and conflicts better.
- Profiles in a cloud, keys heard while another program has the focus, made-up hardware for the operating system.
- Recording typed text, or sending a map of raw actions to the server.
- Studio's own shortcuts on the same map. A game binding may not stop Save, and a shortcut may not appear in
  `UserInputService`.

## Tried and refused

| Idea | Why |
|---|---|
| A binary file for a map | the map is JSON in an instance, in one fixed order, so any diff tool compares it. A diff view in the panel adds nothing |
| HTTP for the device bridge | a program pushes lines over a local TCP port. A script has no HTTP server, and asking again and again adds delay |
| A queue that keeps only the newest sample | not needed, and it loses a tap |
| A fake gamepad for a virtual device | its controls have names of their own, and a game could not tell them apart |
