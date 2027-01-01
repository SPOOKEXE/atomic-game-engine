# Characters

Everything that makes a body walk, look, animate and belong to somebody. The
navigation and AI plan owns navigation and behaviour; it hands characters
intent through the driver lease described here.

| Document | Owns |
|---|---|
| This file | How the pieces connect, the C++/Luau split, tick order, data ownership |
| [runtime.md](runtime.md) | Characters, intent, driver leases, roster and possession, spawning, outfits, movement, states, simulation LOD |
| [player-scripts.md](player-scripts.md) | `PlayerModule`: `CameraController`, `ControlModule`, `CharacterController`, how they are installed and bound |
| [animation.md](animation.md) | Rig and bones, tracks, markers, masks, additive layers, sync groups, Luau animation graphs, default controllers, animation LOD |

## The split

**C++ owns mechanism. Luau owns policy.** Anything a game might want to change
(how a camera orbits, which key walks, how fast a body accelerates, which state
it is in, which clip plays) is a Luau module a game can read, fork and edit.
Anything that must be fast, deterministic across machines or shared by every
policy (storage, collision sweeps, transport, prediction and reconciliation,
replication, track playback, pose blending, skinning) stays in the engine.

| Concern | Engine (C++) | Default script (Luau) |
|---|---|---|
| Who drives a body | `CharacterIntent` row, driver lease, possession transaction | `ControlModule` writes the local player's intent; bots and scripts write through a lease |
| Camera | `Camera` row, `CameraSubject`, `CutCamera`, portal transit facts | `CameraController`: classic, first person, shift lock, scriptable, zoom, occlusion |
| Movement | Capsule `MoveCharacter` sweep (slide, step, snap, slope), prediction buffer and replay | `CharacterController.Motor`: speed, acceleration, gravity use, jump, `AutoRotate`, which tuning applies |
| State | `CharacterState` row (name, previous, elapsed, revision), change queue | `CharacterController.States`: ordered policy, custom states, requests |
| Animation | Tracks, fades, markers, masks, additive, sync groups, sampler, skinning | `AnimationGraph` library and `CharacterController.Animate` |
| Spawning | Player-free factory, outfit presets, `LoadCharacter` spawn policy | Games call `CharacterService:CreateCharacter` or `Player:LoadCharacter` |
| Fidelity | `SimulationTier` per character, tick-multiple scheduling | Motor and graph read the tier and skip optional work |

There is no C++ fallback for any policy row. A world whose
`StarterPlayer.CharacterController` is nil, or names a module that fails to
load or returns no `Step`, has characters that fall under gravity through the
same capsule sweep and stand where they land: they never walk, jump, turn or
change state. There is no second, hidden controller.

## How the pieces connect

```text
 client (local player only)                         authority (server, studio play, offline host)
 --------------------------                         ---------------------------------------------
 UserInputService ─┐                                 replication input ─┐
                   v                                                    v
 ControlModule ── Player:Move(dir) ─> local intent ─> MoveInput{dir, facing, jump, tick, possession rev}
     │                                    │                             │
     │                                    v                             v  validated against Players
     │                     prediction: CharacterController.Step   CharacterIntent row (lease: Player)
     │                       on the predicted copy (same module)        │      ^       ^
     v                                    │                             │      │       └ bots, scripts, replay
 CameraController <── predicted root ─────┘                             v      │         (lease: Bot / Script / Replay)
   reads Camera.CameraType,                                fixed tick: CharacterController.Step(ctx)
   writes Camera.CFrame                                       Motor -> ctx:Move(velocity)  ──> physics::MoveCharacter
                                                              States -> ctx:SetState(name)       (capsule sweep, step, snap)
                                                                    │
                                                                    v  commit: Transform, Motion, CharacterState
                                                           CharacterController.Animate(ctx)
                                                              AnimationGraph -> track weights, speeds, sync
                                                                    │
                                                                    v
                                                           Animator / AnimationTrack rows ──> clock: time, fades,
                                                                    │                          markers, sync groups
                                                                    v  replication
                                                           client presentation: sample, blend, mask, bones,
                                                           limbs, skin palettes (render)
```

1. **Input becomes intent.** On a client, `ControlModule` reads keys and sticks,
   calls `Player:Move(direction, true)` and sets `Humanoid.Jump`. The engine
   sends that as `game::MoveInput` with the possession revision, once per input
   tick. On the authority the message is checked against the sender's
   `PlayerCharacters` revision and written into the `CharacterIntent` row under
   the player's lease.
2. **Intent becomes movement.** On the fixed tick the authority calls the bound
   `CharacterController.Step(ctx)` once per due character (every tick at
   `Full`, every 2nd, 4th or 8th tick at lower tiers). The motor decides a
   velocity and facing and asks the engine to move the capsule. The state
   policy commits one state. The engine commits transform, velocity, ground
   facts and state together.
3. **The client predicts with the same module.** The predicting client calls
   the same `Step` on a copy of its own character's state for each unacknowledged
   input, using the replica's collision geometry. Reconciliation replays from
   the authoritative rows; past 32 unacknowledged inputs it snaps instead. Because both sides run one Luau function over the
   same rows, editing the module changes both sides at once.
4. **State becomes animation.** After the commit the authority calls
   `CharacterController.Animate(ctx)`. The default uses the `AnimationGraph`
   library to turn committed state and speed into persistent track weights,
   speeds and sync groups. Tracks replicate and clients sample them; the
   predicting client also runs `Animate` on its newest predicted state, on
   local tracks drawn in place of the authority's.
5. **The camera follows what is drawn.** `CameraController` runs on
   `RunService:BindToRenderStep` at camera priority, reads the local player's
   active character (the predicted root on a networked client) and writes
   `workspace.CurrentCamera.CFrame`. Shift lock writes `FacingDirection` into
   the intent, so the authority turns the body.

## Tick and frame order

```text
fixed tick (authority)
  apply validated inputs -> CharacterIntent (a player's intent lapses after 0.25 s)
  PreSimulation
    character.link            rig links
    character-control         local player's request -> intent (authority-hosted client)
    animation.clip-timelines  decode clip lengths and markers per buffer revision
    animation.root-motion     root motion drives -> ctx.RootMotion
    character.tier            CharacterFidelity: tier, reason, interval
    character.step            CharacterController.Step per due character
                              (Motor + States, MoveCharacter sweeps, commit;
                              the roots are skipped by IntegrateMotion and CCD)
    character.animate         CharacterController.Animate per stepped character
  Simulation
    physics.simulation        integrate other bodies, solve (the root is kinematic)
    advance-animation-tracks  track time, fades, sync groups, marker events
  script-heartbeat            RunService.Heartbeat, marker and state signals fire
  publish replication

client frame
  input, chat, gui
  script-render-stepped       BindToRenderStep in priority order (Input 100,
                              Camera 200, Character 300), then RenderStepped
  presentation                sample and blend tracks, masks, bones, limbs, skin palettes
```

Prediction runs inside the client's input submission, not as a system: one
`Step` per unacknowledged input after an authoritative update, and one per new
input otherwise.

## Data ownership

| Data | Row | Saved | Replicated | Writer |
|---|---|---|---|---|
| Intent and lease | `CharacterIntent` on the `Humanoid` | snapshot | no (input message) | lease holder, through the engine |
| Movement tuning | `Humanoid` (`WalkSpeed`, `JumpPower`, `StepHeight`, `MaxSlopeAngle`, `AutoRotate`, ...) | yes | yes | authority scripts |
| Movement output | `Transform`, `Motion`, `Humanoid` ground facts | snapshot | yes | `CharacterController.Step` on the authority |
| State | `CharacterState` on the `Humanoid` | snapshot | yes | `States` policy through `ctx:SetState` |
| Roster and active possession | `PlayerCharacters` on the `Player` | runtime snapshot | yes | `Players` transactions |
| Outfit preset name | `CharacterOutfit` on the character model | yes | yes | `MakeCharacter` |
| Simulation tier | `CharacterFidelity` on the `Humanoid` | snapshot | no | `character.tier` |
| Tier distances | `CharacterFidelitySettings` world resource | snapshot | yes | `CharacterService:SetFidelitySettings` |
| Tracks, markers, masks, sync | `AnimationTrack` rows | yes | yes | `Animate` or game scripts |
| Camera mode and pose | `Camera` row (`CameraType`, `CFrame`) | type only on authored cameras | no for the player's eye | `CameraController` |

## Customising

- **Edit the module.** The default scripts are ordinary instances saved into
  the place. Change `PlayerModule.CharacterController.Motor` and the server and
  the predicting client both run the edited copy.
- **Replace the module.** Point `StarterPlayer.CharacterController` at another
  `ModuleScript` that returns `{ Step = ..., Animate = ... }`.
- **Take the camera.** Set `Camera.CameraType = Enum.CameraType.Scriptable`,
  or require `PlayerModule` and call `:GetCameras():SetEnabled(false)`.
- **Take the controls.** `require(PlayerModule):GetControls():Disable()`.
- **Drive a character from a script or bot.**
  `CharacterService:AcquireDriver(character, "Bot")` returns a lease token (or
  nil while another driver holds it);
  `CharacterService:SetIntent(character, token, move, jump, facing)` writes
  intent while the token is current. `Humanoid:Move` and `Humanoid.Jump`
  on the authority take a script lease implicitly when the character has no
  other driver.
- **Turn the defaults off.** `StarterPlayer.LoadDefaultPlayerScripts = false`
  stops the engine adding `PlayerModule` to a world that lacks one.

## Status

| Area | State |
|---|---|
| Intent, leases, roster, possession | built in v0.26.2 |
| Player-free factory, `CharacterService`, outfit presets | built in v0.26.2 |
| Capsule sweep with step height and slope limit | built in v0.26.2 |
| `PlayerModule` defaults, install by Studio, server, offline client and examples | built in v0.26.2 |
| Luau camera and controls, `BindToRenderStep`, local move request | built in v0.26.2 |
| Touch input, touch thumbstick and jump button, pinch and drag camera, click-to-move, movement modes, camera occlusion through wormholes, cross-world mouths included | built in v0.26.2 |
| Luau motor, states, `Step`/`Animate` binding, prediction replay | built in v0.26.2 |
| R6 bones, track API, markers, masks, additive, sync | built in v0.26.2 |
| Luau animation graphs and default controllers | built in v0.26.2 |
| Animation prediction for the local character, with server graph and clip choices replicated to it | built in v0.26.2 |
| Simulation and animation LOD tiers | built in v0.26.2 |
| Crowd and joint-chain stress demos | built in v0.26.2 |
| Studio tier labels, Simulation inspector (tier, animator tracks), joint cap view | built in v0.26.2 |
| Intent actions and acknowledgements, shared-control mixer, outfit editing (`ApplyOutfit`, registered presets, textures, scale), a `StarterCharacter` model | later, see [runtime.md](runtime.md#later) |
| JavaScript controller modules, Studio "Reset PlayerModule" | later, see [player-scripts.md](player-scripts.md) |
| Ragdolls that get up where there is room, seats that drive a vehicle | built in v0.27.0, see [runtime.md](runtime.md#ragdoll-handoff) |
| Motion matching, retargeting, inertial transitions, compressed clips, held feet, faces | built in v0.28.0, see [new-addons.md](../archive/new-addons.md) |
| Swimming | built in v0.28.0, see [WATER.md](../../engine/WATER.md#swimming) |
| Layered clothing, tracked poses, node-graph authoring | later, see [runtime.md](runtime.md#later) and [animation.md](animation.md#later) |
