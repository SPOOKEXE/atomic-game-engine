# Input actions

A game asks for `Jump`, not for the space bar. An input action map says which
controls ask for which action, a context says when, and a player's own profile
says what they press instead.

[INPUT.md](INPUT.md) is the way from the OS to a GUI element and to
`UserInputService`. This guide starts where that one writes the world's keys.

## The parts

| Part | Where |
|---|---|
| The map | `InputActionMap` instances under `ReplicatedStorage`, as JSON in `Value` |
| The controls | paths such as `keyboard/w`, `gamepad/stick/left`, `virtual/TouchControls/Main/Jump` |
| When actions are live | contexts, by priority |
| What a player changed | their profile, kept on their own machine |
| Who is playing | up to eight local players, each with their own devices |

The engine has a map of its own, and a project's maps lie over it in name order.
An action or context of the same name replaces the earlier one whole. A map that
does not parse is left out with one warning.

## A map

```json
{
  "version": 1,
  "name": "Racer",
  "contexts": [
    {"name": "Gameplay", "active": true},
    {"name": "Driving", "priority": 10},
    {"name": "Menu", "priority": 100, "modal": true}
  ],
  "actions": [
    {
      "name": "Steer", "type": "Vector2", "contexts": ["Driving"],
      "bindings": [
        {"up": "keyboard/w", "down": "keyboard/s", "left": "keyboard/a", "right": "keyboard/d"},
        {"control": "gamepad/stick/left", "processors": [{"type": "RadialDeadzone", "min": 0.15}]}
      ]
    },
    {
      "name": "Horn", "contexts": ["Driving"],
      "bindings": ["keyboard/h", {"control": "gamepad/button/west", "interaction": {"type": "Tap", "ticks": 12}}]
    }
  ]
}
```

An action has a `type`: `Boolean` (the default), `Scalar`, `Vector2`, `Vector3`
or `Pose`. Its bindings each give that value, and `aggregation` joins them:
`Highest`, `Latest` or `Sum`.

A binding is a path, or an object with one of these shapes:

| Shape | Fields |
|---|---|
| One control | `control` |
| Two on one axis | `positive`, `negative` |
| Four directions | `up`, `down`, `left`, `right` |
| Six directions | `right`, `left`, `up`, `down`, `backward`, `forward` |
| One after another | `sequence`, `stepTicks` |
| Another action | `action` |

Directions held against each other cancel, or the last pressed wins with
`"opposing": "Latest"`. A diagonal is cut to a length of one unless `normalize`
is false. `modifiers` must be held too, and `exact` refuses the binding while
some other modifier is down. `whileProcessed` lets it count while a text box or a
GUI element has the device.

`processors` run in order: `Deadzone`, `RadialDeadzone`, `Normalize`, `Invert`,
`Scale`, `Clamp`, `Exponent`, `Curve`, `Threshold`, `SwapAxes`.

`interaction` says when a held control counts: `Press`, `Release`, `Hold`, `Tap`,
`MultiTap` or `Repeat`. Time is in simulation ticks, so a frame rate never turns a
tap into a hold.

`id` names a binding inside its action. A player's change is saved under it, so
give one to a binding before you reorder them. A renamed action lists its old
names in `aliases`.

## Controls

| Path | Value |
|---|---|
| `keyboard/w` | the key the layout calls W |
| `keyboard/scancode/w` | the key where W is on a US board |
| `mouse/button/primary`, `mouse/delta`, `mouse/wheel/y`, `mouse/position` | |
| `gamepad/button/south`, `gamepad/dpad/up`, `gamepad/stick/left`, `gamepad/trigger/right` | sticks are up positive |
| `joystick/button/0`, `joystick/axis/0`, `joystick/hat/0` | a controller without a known layout |
| `touch/primary/contact`, `touch/primary/position`, `touch/primary/delta`, `touch/count` | |
| `virtual/<definition>/<instance>/<field>` | published by software, such as a [virtual device](VIRTUAL_DEVICES.md) |

A stick, a pointer and a hat also have `/x` and `/y`.

## Contexts

An action is live while one of its `contexts` is. `active` contexts are live from
the start. A game pushes the others and pops them by the token it was given.

The context with the higher priority hears a control first. An action that is
`Active` in its use of a control (`consume`, the default) takes it from every
context below. `Performed` takes it once the action performs, and `Never` leaves
it. A `modal` context stops every control.

A button that is still held when its context goes live does nothing until it is
let go. Closing a menu with a button never fires what that button does in the
game.

## Ticks and frames

An action is read in two views. A tick reads what was true for that tick: a press
and release between two ticks still count once, and the same input gives the same
ticks at any frame rate. A frame reads the newest levels, for a camera.

A tick that saw a tap reads the action as on, although the key is up again.

Losing focus, unplugging a pad, popping a context and changing a binding end an
action as `Cancelled`, never as `Completed`.

## The engine's own map

| Action | Type | Keys and mouse | Pad |
|---|---|---|---|
| `Move` | Vector2, up is forward | WASD, arrows | left stick |
| `Jump` | Boolean | Space | south button |
| `Look` | Vector2 | | right stick |
| `PointerLook` | Vector2 | mouse motion | |
| `Zoom` | Scalar | I, O | |
| `ZoomStep` | Scalar | wheel | |
| `ShiftLock` | Boolean | either Shift | |
| `Fire` | Boolean | left button | right trigger |

They are all in the context `Gameplay`. A project replaces one by naming it.

## Virtual controls

Software that acts as a device opens a source and publishes typed values:

```cpp
inputactions::InputActions *actions = inputactions::ActionsOf(store);
const DeviceHandle pedal = actions->OpenSource({
	.Definition = "Pedals", .Instance = "Left", .Fields = {{"Force", ValueKind::Scalar}},
});
actions->Publish(pedal, *actions->FieldOf(pedal, "Force"), ActionValue::Of(0.4f));
actions->CloseSource(pedal);
```

`virtual/Pedals/Left/Force` is then a control like any other. A map may name it
before the source exists. `CancelSource` and `CloseSource` let go of everything
the source held.

## Limits

A map holds at most 1024 actions, 128 contexts, 32 bindings an action, 8192
bindings and 1 MiB of source. A player has at most 64 pushed contexts. Between
two ticks 1024 events wait. When more come, every control is let go rather than
one release being lost, and the monitor counts it.

## Where the code is

| Step | Code |
|---|---|
| SDL to devices and typed events | `input::DeviceAdapter`, inside `input::Translator` |
| Events into a world | `inputactions::FeedInputActions`, from `Client::WriteInput` and `Editor::DrivePlayer` |
| Map source, canonical form, checks | `engine/inputactions/Map.hpp` |
| Evaluation | `inputactions::InputActions` |
| World resource, systems, `InputActionMap` | `engine/inputactions/World.hpp` |

`just input-fuzz` runs hostile maps, profiles and event streams against them.
