# Player scripts

The default Luau policy for cameras, controls, movement, state and animation
selection. It mirrors Roblox's `PlayerModule`: ordinary instances saved in the
place that a game can read, fork, edit or delete. The engine primitives these
modules call are in [runtime.md](runtime.md) and [animation.md](animation.md).

## Instance tree

```text
StarterPlayer
|-- StarterPlayerScripts
|   |-- PlayerScriptsLoader          [LocalScript]
|   `-- PlayerModule                 [ModuleScript]
|       |-- CameraController         [ModuleScript]
|       |-- ControlModule            [ModuleScript]
|       |-- CharacterController      [ModuleScript]
|       |   |-- Motor                [ModuleScript]
|       |   |-- States               [ModuleScript]
|       |   `-- Animate              [ModuleScript]
|       |-- AnimationGraph           [ModuleScript]
|       `-- Animations               [ModuleScript: builds the default clips]
`-- StarterCharacterScripts          [empty by default]
```

`StarterPlayer` properties:

| Property | Default | Meaning |
|---|---|---|
| `CharacterController` | `PlayerModule.CharacterController` | `ModuleScript` reference the engine binds for `Step` and `Animate` |
| `LoadDefaultPlayerScripts` | true | Install `PlayerModule` into a world that lacks one |
| `CharacterOutfit` | `"Default"` | Outfit preset for `LoadCharacter` |
| `CameraMaxZoomDistance`, `CameraMinZoomDistance`, `CameraMode`, `DevEnableMouseLock` | 400, 0.5, `Classic`, true | Copied to each `Player` on join; the player's copy is read by `CameraController` |
| `DevComputerMovementMode`, `DevTouchMovementMode` | `UserChoice`, `UserChoice` | Copied to each `Player` on join; the player's copy is read by `ControlModule` |

Each player's `PlayerScripts` receives a copy of `StarterPlayerScripts` on join.
`PlayerScriptsLoader` runs on that client: it requires `PlayerModule`
(retrying for up to 300 frames while a networked client's module source
arrives) and calls `PlayerModule:Start()`, which enables the camera, the
controls and the chat key once.

Where a script runs (`script::ScriptsIn`, `script::ClientScriptsIn`):

- A `LocalScript` runs on a client under its own `Player` (`PlayerScripts`,
  `PlayerGui`, `Backpack`), inside the character it drives, or under
  `ReplicatedFirst`. Never on a server: a dedicated server and Studio's Play
  and Run authorities start with the server role only. A single-process
  offline host is server and client at once and follows the same rule, so a
  `LocalScript` in `Lighting` or `Workspace` runs nowhere.
- A `Script` runs on a server under `Workspace`, `ServerScriptService` or a
  player's `Backpack`. In `ServerStorage`, `ReplicatedStorage`,
  `ReplicatedFirst`, `Lighting`, `SoundService`, the `Starter*` containers or
  with no parent it does not run. `Script.RunContext` is not implemented, so
  every `Script` follows Roblox's Legacy rule.
- `ModuleScript`s run only when required, wherever they are.

The selection is redone when the tree changes, so a script moved into one of
these containers starts and one moved out stops.

## `PlayerModule`

```lua
local PlayerModule = require(player.PlayerScripts.PlayerModule)
PlayerModule:Start()        -- the loader's call; later calls do nothing
PlayerModule:GetCameras()   -- CameraController
PlayerModule:GetControls()  -- ControlModule
PlayerModule:ToggleChat()   -- shows or hides the default chat window
```

The `ToggleChat` [input action](../../../engine/INPUT_ACTIONS.md) (Tab until a game's map or
a player says otherwise) calls `ToggleChat()`. It flips `PlayerGui.Chat.Window.Visible`
and leaves `PlayerGui.Chat.Enabled` to the game, so a chat the game turned off stays
off. The window starts hidden. The button in the top left corner of the screen flips the
same property. Tab does nothing while a text box has the keyboard. "/" shows a hidden
window and focuses its entry. A red dot on the button marks a message that came while
the window was hidden.

`GetCameras():SetEnabled(false)` unbinds the camera step;
`GetControls():Disable()` stops writing intent (the character reads neutral).
`CharacterController` and `AnimationGraph` are plain modules with no client
state; they are required by the engine binding and by `Animate`.

## `CameraController`

Runs on the local client, bound with
`RunService:BindToRenderStep("CameraController", Enum.RenderPriority.Camera, step)`.
Each frame it reads `workspace.CurrentCamera` (`CameraType`, `CameraSubject`,
`CameraSubjectAutomatic`) and the local player's camera settings, and writes
`CurrentCamera.CFrame`.

| `CameraType` | Behaviour |
|---|---|
| `Custom`, `Follow` | Orbit the subject's head (1.5 m above the root, times portal scale). Right-drag or a locked pointer turns it (`GetMouseDelta`, 0.0035 rad per pixel), a one-finger drag that lands on no GUI and is not the thumbstick's turns it (0.006 rad per pixel), the right stick turns it, the wheel, held `I`/`O` and a pinch of two such fingers (the distance at its start over how far they spread) zoom between `Player.CameraMinZoomDistance` and `CameraMaxZoomDistance`. Pitch stops just short of straight up and down. |
| `Scriptable`, `Fixed`, `Attach`, `Watch`, `Track` | Hands off: the pose is a script's. The module releases the pointer and the facing it set |

Inside the orbit:

- **First person** is the zoom at its minimum, or `Player.CameraMode =
  LockFirstPerson`. The eye sits on the head. The renderer hides the body when
  the eye is within a metre of the drawn head (`render::SelectFirstPersonBody`).
- **Shift lock** toggles on `LeftShift` or `RightShift` while
  `Player.DevEnableMouseLock` is true. The eye moves 1.75 m to the camera's
  right.
- First person and shift lock set `UserInputService.MouseBehavior =
  LockCenter` and call `Player:SetFacingDirection` with the camera's level
  heading every frame, so the authority turns the body. Leaving them restores
  `Default` and sends a zero facing.
- **Occlusion** casts `workspace:Raycast` from the head toward the eye. It
  looks through every player's character, parts tagged `IgnorePoppercam`,
  parts with `CanCollide` off and parts with `Transparency` of 0.25 or more
  (stepping out of each part's box, at most 16 casts). A wall
  pulls the eye in front of it at once and is faded with
  `SetLocalTransparency(0.6)`; when it clears, the eye eases back out.
- **Wormholes.** `workspace:GetWormholeArm(head, -look * length)`
  (`physics::TraceWormholeArm`) marches the arm through the first mouth it
  enters, as `physics::TraverseWormholeCameras` carries the eye. The arm is
  cast up to `EntryDistance`, then from `ExitPosition` along `ExitDirection`
  for `ExitLength`; a blocker there sets the arm to `EntryDistance` plus the
  throat plus the far reach. A wall behind the near mouth does not pull the
  arm in; one past the far mouth does. An arm that ends inside the throat is
  not cast past the entry.
- **Cross-world mouths.** An arm that leaves through a stand-in also gets
  `ExitWorld`; its exit is in the far world's coordinates, because the
  stand-in sits where the far mouth is. The script cannot cast in another
  world, and the worlds tick and present on separate lanes, so the binding
  (`physics::AskWormholeArm`) records the far piece in
  `scene::WormholeFarCasts`, one per stand-in. Between ticks the client
  (`client::ServeWormholeFarCasts`) resolves each named world the way a
  wormhole face is resolved, casts the piece there with
  `physics::RaycastWormholeFarCast` (no triggers, no `IgnorePoppercam`), and
  stores the hit. The next frame's arm gets `FarDistance`, the old hit's
  plane met along the new piece, and the camera stops `OCCLUSION_MARGIN`
  short of it. The answer is one frame old and nothing in the far world is
  faded. A far world that lives only in another process (its faces come from
  a remote producer) gets no answer, so the arm is not pulled in; that needs
  the producer to answer casts as it answers cameras. Studio's play loop does
  not serve far casts yet.
- **Subject.** While `CameraSubjectAutomatic` is true the module sets
  `CameraSubject` to the local player's active character's `Humanoid` (and puts
  the flag back), so respawns, possession swaps and characters that arrive over
  the wire are followed. A `Humanoid` subject is followed at its `RootPart`.
  The root is read with `BasePart:GetRenderCFrame()`, which on a predicting
  client is the prediction (`scene::RenderPose`).
- **A new subject** adopts the camera's current pose: yaw and pitch from its
  look, zoom from its distance to the head (when within 60 m). A camera carried
  in from another world by a `CameraContinuation`, or a respawn, continues
  rather than jumps. The first character the module picks itself starts the
  camera behind it (12 m, pitched 0.3 rad down), whatever pose the host left
  the camera in.
- **Portal transit.** `BasePart:GetPortalTransit()` returns the root's
  `(serial, transform, scale)`. When the serial moves, the orbit's basis turns
  by the change in rotation and lengths take the new scale.

Module API: `Enable`, `Disable`, `SetEnabled(on)`, `IsEnabled()`, `GetMode()`
and `SetMode("Classic" | "FirstPerson" | "ShiftLock")`, `GetZoomLimits()`.

Camera policy lives only here. The engine holds the `Camera` row
(`CameraType` is a stored property on it), `CameraSubject`, `CutCamera`,
`CameraContinuation` (pose, lens and subject only) and the portal transit facts.

## `ControlModule`

Runs on the local client, bound at `Enum.RenderPriority.Input`, so it reads the
camera the previous frame placed. Each frame it sums:

- the `Move` [input action](../../../engine/INPUT_ACTIONS.md) as a camera-space move
  (X right, Z back): `W`/`S`/`A`/`D`, the arrows and the left stick until a game's
  map or a player says otherwise,
- every source added with `AddSource(name, fn)`, where `fn()` returns a
  camera-space move and whether to jump,

clamps it to unit length and calls `Player:Move(move, true)`. The `Jump` action
(Space and the A button) sets `Humanoid.Jump = true` while held and `false` on
release. The touch thumbstick and jump button are
[touch controls](../../../engine/INPUT_ACTIONS.md#touch-controls) of the engine's map, which
ask for the same two actions.
`WindowFocusReleased` stops all input until `WindowFocused`, under the hosts'
own key clearing. Each script runtime takes the focus edges against the focus
it last reported, not against the host's previous frame, so a gain on a frame
that ran no tick still reaches it. `Disable()` sends a zero move and releases the jump once;
`RemoveSource(name)` drops a source.

`ControlModule` never moves anything itself. What it writes is the local
request (`scene::LocalMoveIntent`):

- `Player:Move(direction, relativeToCamera)` on the local player records the
  move, turned by the active camera's yaw about the character's up axis when
  `relativeToCamera`, and stamps the portal crossing it was read against. On the
  authority, on another player, it steers that player's active character
  through the player's lease (or as `Humanoid:Move` when the player does not
  possess it).
- `Humanoid.Jump` on the local active character holds the jump and latches one
  tap until a tick takes it, so a tap between two ticks is not lost. A replica
  accepts that write (and refuses it on anyone else's humanoid).
- `Player:SetFacingDirection(direction)` records the facing; zero clears it.

A networked client and Studio Play send the request each tick as
`game::MoveInput` (`game::ReadLocalMove`, with the possession revision), and
clear the jump latch once it is on the wire. An authority-hosted client with a
`LocalPlayer` writes it into `CharacterIntent` through the player's lease each
tick (`scene::ApplyLocalIntent`, the `character-control` system). A world with
`LoadDefaultPlayerScripts = false` has no `PlayerModule`, so nothing writes the
request and nothing places the camera.

### Touch and click-to-move

On a touch screen (`UserInputService.TouchEnabled`), or after the first
`TouchStarted`, the module builds `PlayerGui.TouchGui`: a `ScreenGui` with the map's touch
controls, laid out inside the device's safe area. Each button is `<name>Button` and each
stick `<name>Base` and `<name>Knob`, so the engine's own two are `JumpButton`,
`ThumbstickBase` and `ThumbstickKnob`. The jump button is 70 points on a phone and 120 on a
screen whose short side is over 500. The module only draws: `InputActionService` says where
each control is and which finger has it. They are plain instances. A game restyles them in
place, or puts its own `TouchGui` with those names in `PlayerGui` first and the module uses
it. A button that was moved is pressed where it is. `LastInputTypeChanged` to `Touch` shows the controls and to the
keyboard or mouse hides them.

| `Player.DevTouchMovementMode` | Touch control |
|---|---|
| `UserChoice`, `DynamicThumbstick` | A finger landing in the left two fifths of the lower two thirds (the bottom two fifths of an upright screen), not on a GUI element, becomes the stick's centre |
| `Thumbstick` | The stick stays at the bottom left; a finger within two radii of it takes it |
| `ClickToMove` | No stick or jump button, and the map's other controls stay; a `TouchTap` not on the GUI walks to the tapped point |
| `Scriptable` | No touch controls and no touch movement |

| `Player.DevComputerMovementMode` | Keyboard and mouse |
|---|---|
| `UserChoice`, `KeyboardMouse` | The keys walk |
| `ClickToMove` | The keys walk, and a left click under 0.3 s not on the GUI walks to the clicked point |
| `Scriptable` | The keys do not walk or jump |

Click-to-move casts a ray from `CurrentCamera` through the point (its
`FieldOfView` and `ViewportSize`) with `workspace:Raycast`, and walks in a
straight line to the hit with `Player:Move(direction, false)` until within 1 m
along the ground. It finds no path around obstacles. Any key, stick or thumb
input cancels it. `ControlModule:MoveTo(point)` sets the same target, and
`GetTouchGui()` returns the `ScreenGui`. `OwnsTouch(input)` says whether a finger
is the stick's or the jump button's, which is how `CameraController` knows the
fingers that are its own: one of those turns and two zoom, so a thumb on the stick
and a finger looking around are never a pinch.

Touch is engine input, not mouse emulation: `input::Translator` drops SDL's
`SDL_TOUCH_MOUSEID` mouse events and records each finger in
`scene::TouchState`, a ring of finger events and gestures that each script
runtime reads up to its own count, so a tap between two ticks is not lost. Each
finger also presses the 2D interface on its own. `UserInputService` fires
`TouchStarted`, `TouchMoved` and `TouchEnded` (one `InputObject` per finger, with
`UserInputType.Touch`), `InputBegan`, `InputChanged` and `InputEnded` for each
finger, and the gestures `TouchTap`, `TouchTapInWorld`, `TouchLongPress`,
`TouchPan`, `TouchPinch`, `TouchRotate` and `TouchSwipe`. `gameProcessedEvent` is
true when the finger landed on a `ScreenGui` element that takes input
(`gui::ScreenTakesInputAt`). The `emulate_touch` control tool injects fingers
through the same path, in the client and on a Studio panel's emulated device.

### `RunService:BindToRenderStep`

`BindToRenderStep(name, priority, fn)` and `UnbindFromRenderStep(name)` exist in
Luau and JavaScript. `priority` is a number or an `Enum.RenderPriority` member
(`First` 0, `Input` 100, `Camera` 200, `Character` 300, `Last` 2000); this
engine's `EnumItem` has no `.Value`, so the member itself is passed. Bound
functions run lowest priority first, equal priorities in bind order, inside the
client's `script-render-stepped` system; `RenderStepped` connections fire after
all of them. Rebinding a name replaces it.

## `CharacterController`

A `ModuleScript` returning:

```lua
return {
    Step = function(ctx) ... end,     -- fixed tick: movement and state
    Animate = function(ctx) ... end,  -- after commit: track weights and speeds
}
```

The default composes its children; `Motor.Step` returns whether it jumped and
whether it is climbing, which `States.Step` reads:

```lua
local Motor = require(script.Motor)
local States = require(script.States)
local Animate = require(script.Animate)

return {
    Step = function(ctx)
        local jumped, climbing = Motor.Step(ctx)
        States.Step(ctx, jumped, climbing)
    end,
    Animate = Animate.Step,
}
```

### Binding

`game::StartWorldScripts` installs `script::InstallCharacterController` beside
every world's runtime. The binding requires the module named by
`StarterPlayer.CharacterController` in the world's Luau runtime
(`Runtime::Luau()`: the main runtime, or the Luau companion of a JavaScript
world) and caches its `Step` and `Animate`. The binding belongs to the runtime
(`Runtime::CharacterController()`), so it lives exactly as long as the
functions it holds; the world names that runtime in the
`script.CharacterControllerHost` resource, which `character.step` sets each
tick and a snapshot restores empty, and prediction finds the binding through
it:

- **Authority** (server, Studio play, offline host): `character.tier` decides
  each character's tier, then `character.step` (PreSimulation, after
  `character.link`, `character-control` and `animation.root-motion`, before
  the physics step) runs `Step` for every due, enabled humanoid whose root has
  a collider and is simulated (a root parked in a wormhole throat is the
  throat's), then commits. `character.animate` follows it and runs `Animate`
  for every `Full` character and every other one that stepped this tick. A
  replica runs none of them.
- **Predicting client**: `script::PredictCharacter` calls `Step` for the local
  active character during prediction and replay, through the replica world's
  own binding, and `script::AnimatePredictedCharacter` calls `Animate` once
  after each new predicted step.

Both sides require the same replicated `ModuleScript`, so editing it changes
both. Choices a server script makes at run time with `Animate.SetGraph` and
`SetClip` cross as data in `ReplicatedStorage.AnimateGraph` (see
[animation.md](animation.md#prediction)). The binding fingerprints the
controller and every `ModuleScript` under its parent (`PlayerModule`, which holds `AnimationGraph` and `Animations`) by
source key each tick; when the property or any of those sources changes, it
drops those modules from the require cache and binds again, taking effect on
that tick. A replica binds once every one of those modules has its program
row, so a join that delivers the instances first binds quietly on arrival
instead of reporting a missing file. If the property is nil, or the module errors on require or
returns no `Step`, characters only fall: level velocity is dropped, gravity
carries them down through `MoveCharacter`, ground facts commit and the state
never changes. A load error is logged once per binding revision
(`CharacterControllerBinding::LastError` keeps it); prediction falls the same
way. A runtime error in `Step` (including a write to the read-only `ctx`, or a
yield) leaves that character's rows unchanged for the tick and is logged once
per revision.

### The `Step` contract

`ctx` is one reused, read-only table per runtime, refilled for each character
and tick.

| Field | Type | Meaning |
|---|---|---|
| `CFrame` | `CFrame` | Root pose at tick start (or after the last `ctx:Move`) |
| `Velocity` | `Vector3` | Committed velocity, relative to the support |
| `Grounded` | `boolean` | Walkable support, or held between steep faces |
| `GroundNormal` | `Vector3` | Support normal. When airborne, the steep face it slides down, or up |
| `ExternalVelocity` | `Vector3` | Knockback and impulses, already decayed |
| `Intent` | table | `MoveDirection`, `FacingDirection`, `Jump` |
| `State`, `Previous` | `string` | Current and previous `CharacterState` names |
| `StateElapsed` | `number` | Seconds in the state |
| `Requests` | array | Pending `ChangeState` names, oldest first |
| `Disabled` | set | `Disabled[name]` is true for a disabled state |
| `DeltaTime` | `number` | The ticks since this character's last step times the fixed step: one fixed step at `Full` and while predicting, more for a tiered character |
| `Predicting` | `boolean` | True on the client, during prediction and replay |
| `Tier` | `string` | `"Full"`, `"Reduced"` or `"Coarse"` from `character.tier` ([runtime.md](runtime.md#simulation-lod)); always `"Full"` while predicting. A `Dormant` character is not stepped |
| `Gravity` | `Vector3` | `workspace.Gravity` as an acceleration |
| `RootMotion`, `RootMotionYaw` | `Vector3`, `number` | This tick's root-motion velocity and turn rate |
| `Water` | table or nil | Water the character is in or could reach: `Height` over the middle of the capsule, `Depth`, `Velocity`, `Normal`, and the capsule's `HalfHeight` and `Radius`. Nil on dry land and with `CanSwim` off |
| `Humanoid` | table | `WalkSpeed`, `SwimSpeed`, `JumpPower`, `JumpHeight`, `UseJumpPower`, `AutoRotate`, `StepHeight`, `MaxSlopeAngle`, `GroundSnapDistance`, `HipHeight`, `Health`, `MaxHealth` |

| Method | Effect |
|---|---|
| `ctx:Move(velocity)` | Sweeps the capsule by `velocity * DeltaTime` through `MoveCharacter` (slide, step, snap, slope); updates `CFrame`, `Velocity`, `Grounded`, `GroundNormal`; returns `{ { Instance, Normal, Climbable } }` |
| `ctx:SetState(name)` | Stages one state; the last call wins |
| `ctx:Face(direction)` | Stages the root's yaw toward a level direction |

Nothing is written until `Step` returns; the engine then commits root,
velocity, ground facts, facing and state together, consumes the jump and
every request `ctx.Requests` showed, keeps `ClimbingAffordance` on the root
while the committed state is `Climbing`, and pushes dynamic bodies the last
move hit.

**`Step` must be a pure function of `ctx`.** Prediction replays it many times
for one input, so it:

- writes no instances, attributes or globals and fires no events
- keeps no state in upvalues between calls
- reads no clock, random source without an explicit seed, or other characters
- yields never; a yield is an error

The read-only `ctx` refuses writes. `CharacterControllerBinding::CheckPurity`
runs each authority `Step` twice on copies of one frame and reports a
difference in staged output; it is off by default. Side effects belong in
`Animate`, in `StateChanged` handlers, or in ordinary server scripts.

### `Motor`

Default movement (`CharacterController/Motor.luau`), tuned from the top of the
file:

- target horizontal velocity = `Intent.MoveDirection * WalkSpeed`
- ground: reach it at `GroundAcceleration` and brake at
  `GroundDeceleration`, both immediate by default as Roblox's walk is
- air: `AirAcceleration` (30 m/s2) toward the same target
- jump: when `Intent.Jump`, `Grounded`, not `Dead` or `Physics` and `Jumping`
  not disabled, vertical speed is `JumpPower`
- gravity: `ctx.Gravity` while airborne and not climbing
- add `ExternalVelocity` and `RootMotion`, then `ctx:Move` once
- climbing: when a hit is `Climbable` and the walk pushes into it, a second
  `ctx:Move` rises at the pushing speed and `Climbing` follows
- swimming: in `ctx.Water` over the chest, a path of its own: afloat at
  `FloatLine`, along `Intent.MoveDirection` in three dimensions, carried by the
  water, out over an edge no higher than `LedgeHeight` ([WATER.md](../../../engine/WATER.md#swimming))
- facing: `Intent.FacingDirection` when set, otherwise the walk when
  `AutoRotate`, turned at most `TurnSpeed` (18 rad/s) per second while
  `Tier` is `Full`, plus `RootMotionYaw`
- `Dead`, `Physics` or no health: no walk, no jump, no turn

`StepHeight`, slope and ground snap are geometric and live in `MoveCharacter`,
so a forked motor keeps them for free.

### `States`

The ordered policy in [runtime.md](runtime.md#default-state-policy), as
`States.List` entries `{ Name, Test(ctx, jumped, climbing), Residence?,
Cooldown? }` evaluated after the motor. Games add entries, reorder them or
replace the file.

### `Animate`

Runs on the authority after commit, never for a `Dormant` character, and on
the predicting client once after each new predicted step of its own character
(never per replayed input). Its `ctx` is a fresh table: `Character`,
`Animator` (under the `Humanoid`), `Graph` (a per-character table the runtime
keeps until the humanoid is gone), `State`, `StateElapsed`, `CFrame` (the
committed or predicted root), `Velocity`, `Grounded`, `DeltaTime` (the step's
span), `Tier` and `Predicting`. While predicting, the tracks it loads are the
client's own ([animation.md](animation.md#prediction)). The default
builds one `AnimationGraph` runtime per character on first call from
`PlayerModule.Animations` and drives it from `State`, the velocity in the
character's frame (facing from `CFrame`, `Intent.FacingDirection` or the root
part) and `Tier`. Game code plays actions with `Animate.PlayAction(character,
clip, options)` and `Animate.StopAction`. Details in
[animation.md](animation.md#default-controllers).

## `StarterCharacterScripts`

Empty by default. On every spawn the factory clones each child into the new
character model before `CharacterAdded` fires; `Script`s run on the server,
`LocalScript`s run on the owning client. Removing the character destroys them.
Unlike Roblox, `Animate` and `Health` are not placed here: animation is chosen
by `CharacterController.Animate` on the authority, and health regeneration is a
`Humanoid` property.

Client scripts that need the character use the player events, not this folder:

```lua
local player = game:GetService("Players").LocalPlayer
local function onCharacter(character) ... end
if player.Character then onCharacter(player.Character) end
player.CharacterAdded:Connect(onCharacter)
```

`ActiveCharacterChanged` fires on possession swaps that do not spawn.

## Installation

Sources are embedded in the engine as Luau strings, so a binary with no assets
folder can install them.

`script::InstallDefaultPlayerScripts` adds the tree when
`StarterPlayer.LoadDefaultPlayerScripts` is true, writes each source into
`SourceCache` under an `engine/PlayerModule/` key unless the place carries that
key, and points a nil `StarterPlayer.CharacterController` at the installed
`PlayerModule.CharacterController`. It is idempotent and does nothing in a
replica. Studio, the server, the offline client and `examples::LoadScene` call
it on every world they create or load.

- **New world.** The inserted instances are ordinary and save with the place.
- **Loaded world.** A place that already has `StarterPlayerScripts.PlayerModule`
  is untouched; an edited copy stays edited. A place without one, with the flag
  true, gets the defaults inserted at load (not saved unless the place is
  saved).
- **Opt out.** `LoadDefaultPlayerScripts = false` installs nothing.
  `CharacterController` may still point at any module.
- **Updates.** Engine updates never overwrite a saved `PlayerModule`. A Studio
  "Reset PlayerModule to engine default" action is later.

### JavaScript worlds

A world whose scripts are JavaScript uses the Luau defaults. Engine default
scripts (source keys under `engine/`) are left out of the one-language check,
and the main JavaScript runtime owns and steps a companion Luau runtime that
runs them: it sees the same instances, `UserInputService`, `RunService` and
`workspace.CurrentCamera`, and the binding calls its `Step` and `Animate`
(`Runtime::Luau()` finds it). The binding runs Luau only, so a JavaScript world
replaces the controller with another Luau module, or sets the camera to
`Scriptable` and disables controls; binding a JavaScript controller module is
later. The companion runtime starts only when a Luau default is present. A
JavaScript example scene loaded by `examples::LoadScene` gets a companion that
runs no scripts and only holds the controller binding, so its characters walk.
With `LoadDefaultPlayerScripts = false` the characters only fall (see
[Binding](#binding)).

## Tests

- Binding (`engine.game.charactercontroller`): walking along intent, jump and
  land with `StateChanged` in order, `AutoRotate` and an intent's facing, a
  dead character, requests and disabled states, a nil property, an error in
  `Step`, an edited `Motor` taking effect on the next tick, a JavaScript
  world through its companion, two characters, a `Climbable` wall, and a
  replay of a scripted input run landing where the authority did.
- Later: tests for a require error, a missing `Step` and the purity check's
  upvalue and instance-write cases.
- Camera (`engine.game.playermodule`): orbit and pitch clamp, zoom to first
  person, shift lock facing reaches intent, `Scriptable` left alone, occlusion
  pulls the eye in and eases back out.
- Controls (`engine.game.playermodule`): WASD relative to the camera reaches
  the authority's intent through the move-input codec, focus loss stops
  movement, `Player:Move` on the server steers the active character, a thumb
  in the lower left walks and the jump button jumps, a pinch zooms and a
  right-half drag turns the camera, a wall past a wormhole's far mouth
  pulls the arm in while one behind the near mouth does not, and a wall past
  a cross-world mouth's far mouth, in the far world, pulls it in once the
  far cast is answered and lets it ease out when removed.
- Touch input (`engine.input.translate`, `engine.scripthost` `[touch]`,
  `engine.control` input tools): fingers, taps, pinches, focus loss and
  synthetic cancellation in the translator; the five touch signals in both
  languages, marked when a finger lands on a button; `emulate_touch`
  validation.
- Defaults (`[script][defaults]` and `engine.game.defaultplayerscripts`):
  installed once with the `CharacterController` reference, the flag off
  installs nothing, a place's own `PlayerModule` is left alone, an edited copy
  survives save and load, and a JavaScript world runs them in the companion
  runtime.
- Studio Play (`studio.playlink`): key events into the editor's translator,
  `Editor::DriveCamera` and the replica's own `PlayerScriptsLoader` walk and
  jump the authority's character from a panel that was unselected first, at
  two drawn frames per tick.
