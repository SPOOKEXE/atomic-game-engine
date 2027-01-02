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
`MultiTap`, `Repeat` or `SlowPress`. Time is in simulation ticks, so a frame rate never
turns a tap into a hold. A `SlowPress` counts when the control is let go after longer than
its `ticks`, so a `Tap` and a `SlowPress` of the same ticks share one control and never
both count. `Hold` counts while it is still held.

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
| `touch/primary/contact`, `touch/primary/position`, `touch/primary/delta`, `touch/count` | the first finger, wherever it is |
| `touch/tap`, `touch/hold`, `touch/swipe/left`, `touch/drag`, `touch/pinch` and more | see [Gestures](#gestures) |
| `pen/tip`, `pen/eraser`, `pen/button/1` to `pen/button/5`, `pen/near` | see [A pen](#a-pen) |
| `pen/position`, `pen/delta`, `pen/pressure`, `pen/tilt`, `pen/rotation`, `pen/distance`, `pen/slider`, `pen/squeeze` | |
| `virtual/<definition>/<instance>/<field>` | published by software, such as a [virtual device](VIRTUAL_DEVICES.md) |

A stick, a pointer, a hat and the tilt of a pen also have `/x` and `/y`.

### A pen

A pen on a tablet or a screen is a device of its own, from the first time it comes
near. It belongs to the player who has the mouse.

| Control | Value |
|---|---|
| `pen/tip`, `pen/eraser` | the end that touches |
| `pen/button/1` to `pen/button/5` | the buttons on the barrel |
| `pen/near` | whether the pen is over the surface, touching or not |
| `pen/position`, `pen/delta` | as the mouse has them |
| `pen/pressure`, `pen/distance`, `pen/slider` | 0 to 1 |
| `pen/squeeze` | -1 to 1, on pens that sense the grip |
| `pen/tilt` | how far it leans to the right and toward the bottom of the view, 1 for flat |
| `pen/rotation` | how far it is turned about itself, 1 for half a turn clockwise |

```json
{"name": "Paint", "contexts": ["Canvas"], "bindings": ["pen/tip", "mouse/button/primary"]},
{"name": "Weight", "type": "Scalar", "contexts": ["Canvas"], "bindings": ["pen/pressure"]}
```

A pen is also the mouse: it moves the pointer, its tip is the primary button, and the
first four barrel buttons are the others. So it works in a game and an interface that
never heard of one. While a live action reads the control of the pen, the mouse press
or motion made from it counts as used, as if the interface had taken it, and one
stroke is one press. `whileProcessed` on a binding hears it all the same.

A tablet that cannot tell a value never sends it, and the control rests at zero. A pen
taken away in the middle of a stroke ends it as `Cancelled`.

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
| `ToggleChat` | Boolean | Tab | |
| `Fire` | Boolean | left button | right trigger |

They are all in the context `Gameplay`. A project replaces one by naming it.

## From a script

`InputActionService` is for client scripts, in Luau and in JavaScript.

```luau
local InputActionService = game:GetService("InputActionService")

InputActionService:AddMap({
	contexts = { { name = "Boat", priority = 10 } },
	actions = {
		{ name = "Horn", contexts = { "Boat" }, bindings = { "keyboard/h", "gamepad/button/west" } },
	},
})
local token = InputActionService:PushContext("Boat")
InputActionService:GetActionSignal("Horn", "Performed"):Connect(function()
	print("press " .. (InputActionService:GetBindingDisplay("Horn") or "nothing") .. " to honk")
end)
-- On leaving the boat.
InputActionService:PopContext(token)
```

What a script adds lies over the project's own maps and goes when the scripts end.
A project's `InputActionMap` is read when the first script asks, and again on the tick
after one is added or changed.
`GetActionValue` answers with the tick's sample, and in a render step with the
newest input. Transitions arrive before `Heartbeat`, in the order they happened.
`InputBegan` and the rest of `UserInputService` are unchanged and hear the same
devices, up to a frame earlier.

A `player` argument is a local player from 1 to 8. `AddLocalPlayer` makes one and
`AssignDevice` gives them a pad. `DeviceActivated` says that somebody pressed a
device that is nobody's.

## Joining

A map can let a second person in by itself:

```json
"join": {"action": "Ready", "players": 4}
```

The first pad is the first player's and every other pad waits. A press of a pad button that
`Ready` is bound to adds a local player and gives them the pad at the next tick, and does
nothing else, though it is held on. `DeviceAssigned` tells the game. `players` is how many
there may be, 8 without it. `"firstPadWaits": true` leaves the first pad waiting too, for a
game whose first player is at the keyboard.

Only a button counts, by itself: a trigger, a stick or a binding with `modifiers` does not
ask to join. Without `join` a pad is the first player's while there is one player, and waits
for `AssignDevice` once there are more.

A pad keeps its player:

| After | Whose the pad is |
|---|---|
| It was unplugged and is back | the same player's |
| The game was closed and runs again | the same player's as soon as that player is here: added by the game, or by a press of the join action |
| Another pad was given to that player before this one was touched | nobody's, and it may join |
| `RemoveLocalPlayer`, or `AssignDevice` to nobody | nobody's, and it is not remembered |

`devices.json` beside the players' [changes](#what-a-player-changes) holds this for every
game on the machine. A pad with a serial number is known by a salted hash of it, which means
nothing on another machine. Two pads of one model without one cannot be told apart, and take
that model's players in the order they come.

## Touch controls

The buttons and sticks of a touch screen are rows of the map too. The engine's map has two,
`Thumbstick` for `Move` and `Jump` for `Jump`:

```json
"touch": [
  {"name": "Fire", "action": "Fire", "label": "Fire",
   "anchor": [1, 1], "offset": [-160, -60], "size": 70,
   "large": {"offset": [-280, -150], "size": 110}},
  {"name": "Jump", "offset": [-60, -140]},
  {"name": "Thumbstick", "hidden": true}
]
```

| Field | What it is |
|---|---|
| `name` | what later maps change it by, and the control `virtual/TouchControls/Main/<name>` |
| `type` | `Button`, held while a finger is on it, or `Stick`, a `Vector2` that is up positive |
| `action` | the action it asks for. The action gets a binding to it, unless it has one |
| `label`, `icon` | what a button says, or the picture it shows |
| `anchor`, `offset` | a point of the safe area as fractions, and the control's centre from there |
| `size` | how wide and high it is |
| `area` | where a thumb brings a stick up: `x`, `y`, width and height as fractions. A stick without one stays in its place |
| `large`, `portrait` | what is different on a screen whose short side is over 500 points, and on an upright one |
| `hidden` | takes away a control of an earlier map |

Lengths are in points, as a `ScreenGui`'s offsets are. A row changes only what it says, so
the `Jump` above keeps its action, its label and its size. What it says of every screen
replaces the exceptions an earlier map made. A control that does not fit is moved inward, and
one drawn smaller than 44 points is still hit within 44.

A control is on the screen while its action is live, so a button for `Honk` comes and goes
with the context of the car. A finger belongs to the control it landed on until it lifts, and
the control lets go when its action's context, the window's focus or the control itself goes
away. Something of the interface in front of a control has the finger first.

The default player scripts draw them in `PlayerGui.TouchGui` on a touch screen or after the
first touch: a button is `<name>Button`, a stick `<name>Base` and `<name>Knob`. A game that
puts its own instances with those names there first has its own look, and a button is pressed
where it is drawn. `Player.DevTouchMovementMode` keeps its meaning.

```luau
for _, control in InputActionService:GetTouchControls() do
	print(control.Name, control.Position, control.Held)
end
InputActionService:SetTouchControls({ Hidden = { "Jump" }, FixedSticks = true })
```

A game without the default scripts turns them on with `SetTouchControls({ Enabled = true })`
and draws them from `GetTouchControls` in a render step. `IsTouchControl(input)` says whether
a finger is a control's, so that a camera leaves it alone.

`OpenControls` is for a control that is none of these, such as a wheel: it opens a device
whose values a script sets.

### Buttons from ContextActionService

`BindAction` with `true` for its touch button makes an `ImageButton` in
`PlayerGui.ContextActionGui`, in the first free place around the jump button, up to seven.
The gui is shown on a touch screen. `SetTitle`, `SetImage` and `SetPosition` change it and
`GetButton` gives it to a script. Its press and release call the handler as a key would.

### Gestures

A finger that no control and nothing of the interface has makes gestures. They are controls,
so an action binds them:

| Control | Value |
|---|---|
| `touch/tap` | a press, at the end of a short touch |
| `touch/hold` | held once a finger has stayed for half a second, until it lifts |
| `touch/swipe/left`, `/right`, `/up`, `/down` | a press, when one finger goes 60 points and lifts within 24 ticks |
| `touch/point` | where one finger is |
| `touch/drag` | how far one finger moved, once it is 12 points from where it landed |
| `touch/pan` | how far two or more moved together |
| `touch/pinch` | the change in distance between two, as a power of two: 1 for twice as far |
| `touch/rotate` | the turn of two about each other, 1 for half a turn clockwise |

```json
{"name": "Zoom", "type": "Scalar", "aggregation": "Sum", "bindings": ["touch/pinch"]}
```

A thumb on a stick and a finger on the view are not a pinch. The gesture signals of
`UserInputService` still tell of every finger. There is no gesture for one part of the screen
only.

### What a player sets

The controls page has the size of the touch controls (`TouchScale`, 0.5 to 2), how solid they
are (`TouchOpacity`, 0.1 to 1) and the two sides changed over for a left-handed player
(`TouchMirrored`).

The tests use synthetic fingers. No physical touch screen was tried.

## Rumble

```luau
local token = InputActionService:PlayRumble({ Low = 0.8, High = 0.2, Seconds = 0.3 })
InputActionService:StopRumble(token)
```

`Low` is the heavy motor, `High` the light one, and `LeftTrigger` and `RightTrigger` are
motors in the triggers, which few pads have. Each is from 0 to 1. An effect lasts at most
5 seconds, and a player has at most 16 at once. Effects that overlap do not add up: each
motor runs as hard as the strongest asks.

It runs on the pad the player used last. The token is nil when that has no motors, or when
the player last pressed a key or a mouse button, so a pad left on a table stays quiet.
`Device` names a pad from `GetDevices` instead, whose `Rumble` and `TriggerRumble` say what
it has. The player's `RumbleStrength`, on the controls page as **Rumble**, turns every
effect down or off.

The motors stop with the effect, the script, the pad, its player, the window's focus and
the client's menu, and a quarter of a second after the world's ticks stop. An effect that
was only paused goes on when the ticks do. A server script cannot rumble: send the client a
remote. Triggers that push back are not supported, because each maker has its own commands
for them and SDL has none in common.

The tests use SDL's virtual pads. No physical pad was tried.

## What a player changes

A player's bindings lie over the map and never change it. The client keeps them in
`input` beside the content store, one file for each map name and local player, and
Studio's Play uses the same files. `--input-profiles DIR` picks another folder and
`--input-profiles none` keeps nothing. A run that is `--headless` or has a set length
reads none, so that it plays the same everywhere.

A file is found by the map's name. Give each project's map one, or its players' changes
are kept under `Default` with those of every other project without a name.

| After | A player's changes |
|---|---|
| Another map, and back | are read again |
| Another model of pad | stay, with what is kept for that model over them |
| A binding moved within its action | stay, by the binding's `id` |
| An action was renamed, with `aliases` | follow it |
| A binding or action was removed | wait in the file until it is back |
| A pad was unplugged, or another took its slot | stay: they are the player's and not the pad's |
| The file cannot be read whole | what can be is used, and the old file is kept as `.bak` |

In the client, **Esc**, then **Controls**, lists every binding. An axis that drives two
directions is one row until one of them gets a control of its own. Enter waits for the new
control, and Delete puts a row back. When the control already does something else in a
context that can be live at the same time, the page asks: take it, swap the two, use
it for both, or change nothing. A game with its own page uses `BeginRebind`,
`GetRebind` and `ResolveRebind`. `"rebindable": false` keeps an action off both.

The page also has what a player needs of every game: sticks swapped or inverted, a
dead zone, sensitivities, longer holds and taps, and holding an action turned into
pressing it on and off. `"toggleable": true` offers the last for an action. With the
sticks swapped, prompts and bindings name the stick the player really uses.

Two settings are for a player who cannot hold two controls at once. They work on the
`modifiers` of a binding, for keys and for a pad.

| Setting | `SetAccessibility` | What it does |
|---|---|---|
| Tap a modifier to hold it | `StickyModifiers` | A modifier tapped alone counts as held until the chord it is for has been pressed and let go, or until it is tapped again |
| Modifier counts after release | `ChordSeconds`, up to 2 | A modifier that was just let go still counts for a chord that begins within this time, and for as long as that chord is held |

An `exact` binding hears such a modifier as held too, so one press never does both.
Losing focus, unplugging the device and rebinding let go of it.

### One model of pad

A second pad may have its buttons elsewhere, or a stick that is too quick. The first row of
the controls page turns from **every device** to each model of pad the player has. What is
changed there counts only on pads of that model, over what is changed for every device: its
bindings, sticks swapped or inverted, the dead zone, the stick sensitivity and rumble.

The model of the pad the player used last decides, from the press that takes it up. The
keyboard and the mouse change nothing about it.

```luau
local model = InputActionService:GetDevices()[4].Model -- "045e:0b13"
InputActionService:SetBinding("Jump", "Pad", { Controls = { "gamepad/button/east" }, Model = model })
InputActionService:SetAccessibility({ StickDeadzone = 0.3, Model = model })
InputActionService:SetAccessibility({ Model = model, Reset = { "StickDeadzone" } })
```

`GetBindings` and `ResetBindings` take the model as their last argument, where `""` is what
counts on every other device. `BeginRebind` with a `Model` listens to that model alone. A
model is the maker's and the product's number. Two pads of one model cannot be told apart by
it, and a pad that names neither number nor mapping has none.

**Calibrate this pad**, on the same page, is for a stick that rests beside its centre or
does not reach the end, and for a trigger that never opens. The player leaves the pad alone
for a second, then turns each stick all the way round and pulls each trigger. An axis that
was not moved keeps the end it had, and a pad that reads true needs no correction and gets
none. Delete forgets it.

A calibration is about the pad and not the game, so the machine has one file for it,
`devices.json` beside the profiles, and every player and game uses it. It corrects what
actions read. `UserInputService` still gives what the pad reports.

### In the player's language

`displayName`, `category` and the names of controls, such as `Space`, are looked up in the
game's [localization tables](LOCALIZATION.md) as a label's text is. `GetActions`,
`GetBindings`, `GetBindingDisplay` and the controls page give the translation, and
`BindingsChanged` fires when the player changes the language, so a prompt is read again.

```csv
Key,Source,de
,Pick up,Aufheben
,Space,Leertaste
input.Jump,Jump,Springen
input.Hop,Jump,Hopsen
```

The key `input.` and the action's name tells two actions apart that read alike in the source
language. The controls page has only ASCII letters: it writes `Größe` as `GROSSE`, and a
name in Cyrillic, Greek or Japanese as the game wrote it. The page's own words are English,
as the rest of that menu is.

### One hand

A one-handed scheme is part of the map and needs no setting: put the other keys in an
action of their own, in a context that is not live from the start and has a higher
priority, and let the usual action read it.

```json
{"name": "OneHandWalk", "type": "Vector2", "contexts": ["OneHanded"], "bindings": [
  {"scheme": "OneHanded", "up": "keyboard/i", "down": "keyboard/k", "left": "keyboard/j", "right": "keyboard/l"}]},
{"name": "Move", "type": "Vector2", "contexts": ["Gameplay"], "bindings": [
  {"up": "keyboard/w", "down": "keyboard/s", "left": "keyboard/a", "right": "keyboard/d"},
  {"action": "OneHandWalk"}]}
```

`EnableContext("OneHanded", true)` from the game's own settings page turns it on for one
local player, and takes those keys from everything else. The keys can be rebound like any
other.

While the page waits for a control, no named action happens. `UserInputService` still
reports the press, and `GuiService.MenuIsOpen` is true.

## In Studio

**Windows > Engine > Input Actions** has the maps of the open world.

| Tab | What it is for |
|---|---|
| Map | actions, contexts and bindings as tables, with every check of the map; undo works |
| Touch | the [touch controls](#touch-controls) on the screen of a phone or a tablet, either way up. Dragging one writes its row, and the list under them names what is covered, does not fit or is too small |
| Conflicts | the pairs of bindings one press drives, and whether both can be live at once. The table above them counts them by context and scheme, and a cell narrows the list to its own |
| Monitor | the played world's values, contexts, devices and drop counters, and a button that presses a binding |
| Trace | each event, the tick that took it, how long it waited, and whether a binding or the interface took it. Above them the p50, p95, p99 and worst wait of the last 2048 events. A trace can be [saved and played](#a-trace-as-a-file) |
| Profile | what the player changed, and what in it no longer has a binding |

On the Touch tab a change counts for every screen, except where the map already says something
else for this sort. "Only on large screens" or "Only on upright screens" keeps it for that
sort alone. "Script buttons" shows the places `ContextActionService` uses.

Renaming an action there adds the old name to `aliases`. Import and Export use the same
JSON as `Value`. The live tabs show the world of the viewport in focus while it plays.
Exporting a project stops at a map the game would ignore, and names each mistake in it.

The trace has two waits. "To its tick" is by the clock, from the event to the frame that
ran its tick, so a slow frame shows. "To the tick's end" is in simulation time, and is at
most one tick. Neither says when the result was on the display, which the engine does not
measure.

**test** in the Monitor gives the played view the focus and presses the binding you pick
for as long as its interaction needs, through the same path as
[automation](AUTOMATION.md). It presses keys, the three mouse buttons, motion, the wheel
and a pad. A finger, a mouse's side button, an unmapped joystick and a virtual device it
does not.

### A trace as a file

With **Record** on, **Save** writes what the picked player pressed as JSON, one step a line:
the tick, the control and its value. **Play a file** presses it all again in the played
world, tick for tick, through the same emulated devices as **test**. It stops when the view
loses the input, and says how many steps it could not play: fingers, a pen and the side
buttons of a mouse cannot be emulated. The pointer moves as far as it did, from wherever it
is, so a click on a button of the screen may miss.

The file has no device and no account in it, but it has every key the game heard. A key the
interface took, such as a line of chat, is left out. Playing the same input does not make the
same game: other players, physics and random numbers are not in the file. The panel says so
when the map has changed since.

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

A profile keeps changes for at most 64 models of pad, and a machine as many calibrations.

A trace file holds at most 4096 steps over ten minutes. A map holds at most 24 touch controls, 1024 actions, 128 contexts, 32 bindings an action, 8192
bindings, 64 fields in one object and 1 MiB of source. A player has at most 64 pushed contexts. Between
two ticks 1024 events wait. When more come, every control is let go rather than
one release being lost, and the monitor counts it.

## Left out on purpose

| Not there | Why |
|---|---|
| Smoothing as a processor | it makes every turn late. A script that wants it smooths the value it reads |
| Scaling by pixel density | fingers are in points already, and a mouse counts and has no pixels |
| An action that is sent to the server | the server gets the character's intent and a game's own remotes, and checks both |
| Text as the value of an action | text has a path of its own, which knows about layouts and input methods |
| Actions as a graph | rows in order show types and conflicts better |

What is still missing is in the [input plan](../system-plans/input.md).

## Where the code is

| Step | Code |
|---|---|
| SDL to devices and typed events | `input::DeviceAdapter`, inside `input::Translator` |
| Events into a world | `inputactions::FeedInputActions`, from `Client::WriteInput` and `Editor::DrivePlayer` |
| Touch controls: rows and places, then fingers | `engine/inputactions/TouchLayout.hpp`, `TouchSurface.hpp` |
| Trace files | `engine/inputactions/Trace.hpp` |
| Effects to a pad's motors | `InputActions::PlayRumble`, `input::RumbleOutput` |
| Map source, canonical form, checks | `engine/inputactions/Map.hpp` |
| Evaluation | `inputactions::InputActions` |
| World resource, systems, `InputActionMap` | `engine/inputactions/World.hpp` |

`just input-fuzz` runs hostile maps, profiles, device files and event streams against them.
