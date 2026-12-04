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
| `CameraMaxZoomDistance`, `CameraMinZoomDistance`, `CameraMode` | 400, 0.5, `Classic` | Read by `CameraController` |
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

Runs on the local client, bound with `RunService:BindToRenderStep("Camera",
Enum.RenderPriority.Camera.Value, step)`. It reads
`workspace.CurrentCamera.CameraType`, `CameraSubject` and the local player's
active character (`Player.Character`, which on a predicting client is the
predicted root), and writes `CurrentCamera.CFrame` and `Focus`.

| Mode | Behaviour |
|---|---|
| Classic (`Custom`) | Orbit at a zoom distance turned by right-drag or the mouse when locked; wheel and `I`/`O` zoom between the `StarterPlayer` limits |
| First person | Reached by zooming to the minimum or by `CameraMode = LockFirstPerson`; body turns with the camera |
| Shift lock | Over-the-shoulder offset; writes `FacingDirection` to intent so the authority turns the body |
| Scriptable | Does nothing; a script owns `CFrame` |
| `Follow`, `Attach`, `Fixed`, `Track`, `Watch` | Roblox camera types, implemented in the same module |

Occlusion uses `workspace:Raycast` from subject to camera with the character
excluded and pulls the camera in. Portal transit reads the engine's
`CameraSubject` transit facts (basis and scale) so the orbit survives a portal
crossing. Gamepad and touch thumbsticks feed the same orbit.

The C++ `scene::CameraController` resource and `CameraMode` enum are deleted.
The engine keeps the `Camera` row, `CameraSubject`, `CutCamera` and the portal
transit facts.

## `ControlModule`

Runs on the local client at `Enum.RenderPriority.Input`. It reads
`UserInputService` (WASD and arrows, gamepad left stick, touch thumbstick and
jump button, by `Dev*MovementMode` and the user's choice), converts the 2D
input to a world direction relative to `CurrentCamera.CFrame` yaw, and calls
`Player:Move(direction)` and sets `Humanoid.Jump` on press. The engine turns
those into the `MoveInput` message with facing, sequence and possession
revision. `ControlModule` never moves anything itself.

Click-to-move and other schemes are alternative controller submodules selected
by `DevComputerMovementMode`; they still end in `Player:Move`.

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
- Camera: classic orbit and zoom, first-person transition at minimum zoom,
  shift lock turns the body through intent, `Scriptable` leaves `CFrame` alone,
  portal crossing keeps orbit, subject follows a possession swap.
- Controls: keyboard, gamepad and touch produce the same intent;
  `Disable()` yields neutral intent.
- JavaScript world: defaults run in the companion runtime; a JavaScript
  controller module replaces them.
