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
| `DefaultOutfit` | `"Default"` | Outfit preset for `LoadCharacter` |
| `CameraMaxZoomDistance`, `CameraMinZoomDistance`, `CameraMode`, `DevEnableMouseLock` | 400, 0.5, `Classic`, true | Copied to each `Player` on join; the player's copy is read by `CameraController` |
| `DevComputerMovementMode`, `DevTouchMovementMode` | `UserChoice` | Read by `ControlModule` |

`PlayerScriptsLoader` is three lines: `require(script.Parent.PlayerModule)`.
Each player's `PlayerScripts` receives a copy of `StarterPlayerScripts` on join;
the loader runs on that client and starts the camera and controls.

## `PlayerModule`

```lua
local PlayerModule = require(player.PlayerScripts.PlayerModule)
PlayerModule:GetCameras()   -- CameraController
PlayerModule:GetControls()  -- ControlModule
```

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
| `Custom`, `Follow` | Orbit the subject's head (1.5 m above the root, times portal scale). Right-drag or a locked pointer turns it (`GetMouseDelta`, 0.0035 rad per pixel), the right stick turns it, the wheel and held `I`/`O` zoom between `Player.CameraMinZoomDistance` and `CameraMaxZoomDistance`. Pitch stops just short of straight up and down |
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
  looks through the character, parts tagged `IgnorePoppercam` and parts with
  `CanCollide` off (stepping out of each part's box, at most 16 casts). A wall
  pulls the eye in front of it at once and is faded with
  `SetLocalTransparency(0.6)`; when it clears, the eye eases back out. The arm
  is not carried through a wormhole mouth (the C++ poppercam's `MarchArm` is
  deleted with it).
- **Subject.** While `CameraSubjectAutomatic` is true the module sets
  `CameraSubject` to the local player's active character's `Humanoid` (and puts
  the flag back), so respawns, possession swaps and characters that arrive over
  the wire are followed. A `Humanoid` subject is followed at its `RootPart`.
  The root is read with `BasePart:GetRenderCFrame()`, which on a predicting
  client is the prediction (`scene::RenderPose`).
- **A new subject** adopts the camera's current pose: yaw and pitch from its
  look, zoom from its distance to the head (when within 60 m). A camera carried
  in from another world by a `CameraContinuation`, or a respawn, continues
  rather than jumps.
- **Portal transit.** `BasePart:GetPortalTransit()` returns the root's
  `(serial, transform, scale)`. When the serial moves, the orbit's basis turns
  by the change in rotation and lengths take the new scale.

Module API: `Enable`, `Disable`, `SetEnabled(on)`, `IsEnabled()`, `GetMode()`
and `SetMode("Classic" | "FirstPerson" | "ShiftLock")`, `GetZoomLimits()`.

The C++ `scene::CameraController` resource, `CameraMode`, `PlaceCamera`,
`UpdateCameraControl`, `FollowPortalTransit`, `FollowOwnCharacter` and
`physics::UpdatePoppercam` are deleted. The engine keeps the `Camera` row
(`CameraType` is a stored property on it), `CameraSubject`, `CutCamera`,
`CameraContinuation` (pose, lens and subject only) and the portal transit facts.

## `ControlModule`

Runs on the local client, bound at `Enum.RenderPriority.Input`, so it reads the
camera the previous frame placed. Each frame it sums:

- `W`/`S`/`A`/`D` and the arrows as a camera-space move (X right, Z back),
- the left stick of the active gamepad (the last one used, else the first
  connected; dead zone 0.2),
- every source added with `AddSource(name, fn)`, where `fn()` returns a
  camera-space move and whether to jump,

clamps it to unit length and calls `Player:Move(move, true)`. Space or the A
button sets `Humanoid.Jump = true` while held and `false` on release.
`WindowFocusReleased` stops all input until `WindowFocused`, under the hosts'
own key clearing. `Disable()` sends a zero move and releases the jump once;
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

Touch and click-to-move are not built: there is no touch input in the engine
yet, and `DevComputerMovementMode` is not read.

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

The default composes its children:

```lua
local Motor = require(script.Motor)
local States = require(script.States)
local Animate = require(script.Animate)

return {
    Step = function(ctx)
        Motor.Step(ctx)
        States.Step(ctx)
    end,
    Animate = Animate.Step,
}
```

### Binding

The engine requires the module named by `StarterPlayer.CharacterController`
and caches its `Step` and `Animate`:

- **Authority** (server, Studio play, offline host): in its own script context,
  at `character.step` for every due character, and at `character.animate`.
- **Predicting client**: in the client's script context, `Step` only, for the
  local active character during prediction and replay.

Both sides require the same replicated `ModuleScript`, so editing it changes
both. Rebinding happens when the property changes or the module's source
revision changes; the new functions take effect at the next tick boundary.
If the property is nil, the module errors on require, or it returns no `Step`,
characters stand under gravity and the error is reported once per revision.
A runtime error in `Step` leaves that character's committed rows unchanged for
the tick and is reported once per character per revision.

### The `Step` contract

`ctx` is a fresh view built by the engine for one character and one tick.

| Field | Type | Meaning |
|---|---|---|
| `CFrame` | `CFrame` | Root pose at tick start (or after the last `ctx:Move`) |
| `Velocity` | `Vector3` | Committed velocity |
| `Grounded` | `boolean` | Walkable support |
| `GroundNormal` | `Vector3` | Support normal, up when airborne |
| `ExternalVelocity` | `Vector3` | Knockback and impulses, already decayed |
| `Intent` | table | `MoveDirection`, `FacingDirection`, `Jump` |
| `State` | `string` | Current `CharacterState.Name` |
| `StateElapsed` | `number` | Seconds in it |
| `Requests` | table | Pending `ChangeState` requests and disabled states |
| `DeltaTime` | `number` | Fixed step times tier interval |
| `Predicting` | `boolean` | True on the client, during prediction and replay |
| `Tier` | `string` | `Full`, `Reduced`, `Coarse` |
| `Humanoid` | table | Read-only tuning: `WalkSpeed`, `JumpPower`, `JumpHeight`, `UseJumpPower`, `AutoRotate`, `StepHeight`, `MaxSlopeAngle`, `HipHeight`, `Health`, `MaxHealth` |

| Method | Effect |
|---|---|
| `ctx:Move(velocity)` | Sweeps the capsule by `velocity * DeltaTime` through `MoveCharacter` (slide, step, snap, slope); updates `ctx.CFrame`, `Velocity`, `Grounded`, `GroundNormal`; returns the hit list |
| `ctx:SetState(name)` | Stages one state change; the last call wins |
| `ctx:Face(direction)` | Stages root yaw toward a horizontal direction |

Nothing is written until `Step` returns; the engine then commits root,
velocity, ground facts, facing and state together.

**`Step` must be a pure function of `ctx`.** Prediction replays it many times
for one input, so it:

- writes no instances, attributes or globals and fires no events
- keeps no state in upvalues between calls (anything persistent is a row field
  that arrives in `ctx`)
- reads no clock, random source without an explicit seed from `ctx`, or other
  characters
- yields never; a yield is an error

A debug build checks this by running `Step` twice on the same `ctx` copy and
comparing staged output. Side effects belong in `Animate`, in event handlers
for `StateChanged`, or in ordinary server scripts.

### `Motor`

Default movement, Roblox-feeling and short enough to read:

- target horizontal velocity = `Intent.MoveDirection * WalkSpeed`
- ground: accelerate toward target quickly (Roblox-style near-instant),
  brake to zero with no input
- air: same target with reduced control
- jump: when `Intent.Jump` and `Grounded` and the state allows, set vertical
  speed from `JumpPower` or `JumpHeight`
- gravity: `workspace.Gravity` passed through `ctx`, applied when not grounded
- add `ExternalVelocity`, then `ctx:Move(velocity)` once
- facing: `Intent.FacingDirection` when set (shift lock, first person),
  otherwise the move direction when `AutoRotate`, otherwise unchanged
- `Tier ~= "Full"`: skip turn smoothing

`StepHeight`, slope and ground snap are geometric and live in `MoveCharacter`,
so a forked motor keeps them for free.

### `States`

The ordered policy in [runtime.md](runtime.md#default-state-policy), as a list
of `{ name, test, residence, cooldown }` entries evaluated after the motor.
Games add entries, reorder them or replace the file.

### `Animate`

Runs on the authority after commit, never during prediction. `ctx` here adds
`Animator` (the character's `Animator`) and `Graph` (a per-character table the
engine keeps for `Animate`, unlike `Step`). The default builds one
`AnimationGraph` per character on first call from `PlayerModule.Animations`
and drives it from `State`, horizontal speed and `Tier`. Details in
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

- **New world.** Creating a world (Studio new place, `World.new`, a server with
  no place file) inserts the tree above when `StarterPlayer.LoadDefaultPlayerScripts`
  is true. The inserted instances are ordinary and save with the place.
- **Loaded world.** A place that already has `StarterPlayerScripts.PlayerModule`
  is untouched; an edited copy stays edited. A place without one, with the flag
  true, gets the defaults inserted at load (not saved unless the place is
  saved).
- **Opt out.** `LoadDefaultPlayerScripts = false` installs nothing.
  `CharacterController` may still point at any module.
- **Updates.** Engine updates never overwrite a saved `PlayerModule`. Studio
  offers "Reset PlayerModule to engine default" as an explicit action.

### JavaScript worlds

A world whose scripts are JavaScript still uses the Luau defaults. The engine
runs them in a companion Luau runtime in the same world: it sees the same
instances, `UserInputService`, `RunService` and `workspace.CurrentCamera`, and
the binding calls its `Step` and `Animate`. JavaScript scripts may replace any
of it by pointing `StarterPlayer.CharacterController` at a JavaScript module
exporting `Step` and `Animate` with the same contract, or by setting the camera
to `Scriptable` and disabling controls. The companion runtime starts only when
a Luau default is present.

## Tests

- New world: tree installed once; reload does not duplicate; flag false
  installs nothing; edited module survives save and load.
- Binding: nil property, require error, missing `Step`, runtime error in `Step`
  each produce the documented fallback and one report.
- Purity: the debug double-run catches an upvalue counter and an instance
  write.
- Prediction: an edited `Motor` (doubled `WalkSpeed` multiplier) changes
  server and predicted client alike, with no correction beyond tolerance.
- Camera (`engine.game.playermodule`): orbit and pitch clamp, zoom to first
  person, shift lock facing reaches intent, `Scriptable` left alone, occlusion
  pulls the eye in and eases back out.
- Controls (`engine.game.playermodule`): WASD relative to the camera reaches
  the authority's intent through the move-input codec, focus loss stops
  movement, `Player:Move` on the server steers the active character.
- JavaScript world: defaults run in the companion runtime; a JavaScript
  controller module replaces them.
