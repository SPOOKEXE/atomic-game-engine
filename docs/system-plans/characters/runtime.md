# Character runtime

The engine half of characters: what a character is, who may drive it, how it is
spawned and dressed, the capsule movement primitive, the state row, and
simulation LOD. Movement, state and animation *policy* are Luau modules
described in [player-scripts.md](player-scripts.md); animation playback is in
[animation.md](animation.md); how the pieces connect and tick is in
[README.md](README.md).

## Rules

1. The ECS owns every saved or replicated fact. No private table mirrors the
   store, and no Luau module keeps state between ticks outside rows it is
   handed.
2. The root capsule is the only simulated body of a default character. Limbs,
   accessories, bones and animation never become physics authorities.
3. Intent, state, motion, animation choice and pose output are separate steps
   with explicit rows between them.
4. C++ holds mechanism only: storage, validation, the capsule sweep,
   prediction and reconciliation, replication, track playback, skinning. There
   is no C++ movement, state or animation-selection policy and no hidden
   fallback controller. A character with no bound controller module does not
   move.
5. The authority commits movement and state on the fixed tick. Presentation may
   interpolate or throttle poses but never changes gameplay.
6. A state is a semantic fact (`Running`, `Freefall`). How a body moves in that
   state is motor code; several states may share one motor path.
7. The character subsystem has no `Player` reference, `Players` include, input
   rule, camera rule or respawn policy. `Players` is a consumer and adapter;
   the dependency never points back up.
8. References cross files and the wire as stable names or entity references.
   Declaration-order numbers stay process-local.

## Existing foundation

| Piece | Today | Target |
|---|---|---|
| `scene::Character` | Links model, root, humanoid and `Owner` | Drop `Owner`; links character-owned rows only |
| `scene::PlayerCharacter` | One `Player.Character` reference | Replaced by the `PlayerCharacters` roster on the `Player`; `Player.Character` reads its active entry |
| `scene::Humanoid` | Movement tuning, health, ground facts, `Height`, `GroundTolerance` | Tuning, health and committed ground facts; `Height` is derived from the collider |
| `scene::MakeCharacter` | Player-aware block character | Player-free factory with outfit presets and a real capsule |
| `scene::CharacterLimb` | Rigid limbs carried from the root | Gains `Bone`; limbs follow their bone ([animation.md](animation.md#bones-and-pose-binding)) |
| `scene::StepCharacters` | Deleted | `CharacterController.Motor` decides velocity |
| `physics::GroundCharacters` | Deleted | Ground facts come from `MoveCharacter` |
| `physics::ClipCharacterVelocity` | Deleted | The capsule sweep and slide |
| `scene::CameraController`, `CameraMode` | C++ camera policy resource | Deleted; `CameraController` is a Luau module |
| `game::MoveInput`, client prediction | Direction, jump, facing, possession revision; replay calls the bound Luau `Step` | Sequence numbers |
| `Animator`, `AnimationTrack`, `AnimationBuffer` | Playback, rig binding, procedural clips | Kept; extended in [animation.md](animation.md) |

The default root is an upright capsule (`ShapeKind::Capsule`), a kinematic
body tagged `CharacterRoot`: `physics::IntegrateMotion` and the continuous
sweep skip it because the controller's step moves it, and the solver still
sees it as a body that pushes and is not pushed.

## Default R6 tree

```text
Character [Model, Character, CharacterOutfit]
|-- HumanoidRootPart [Part, capsule Collider, simulated root, Skeleton]
|   `-- Root [Bone]
|       `-- Torso [Bone]
|           |-- Head [Bone]
|           |-- LeftShoulder [Bone]
|           |-- RightShoulder [Bone]
|           |-- LeftHip [Bone]
|           `-- RightHip [Bone]
|-- Head, Torso, Left Arm, Right Arm, Left Leg, Right Leg [Part, CharacterLimb with Bone]
|   (each arm also holds RightGripAttachment or LeftGripAttachment)
|-- Humanoid [Humanoid, CharacterIntent, CharacterState, CharacterFidelity]
|   `-- Animator [Animator]
`-- (StarterCharacterScripts copies, accessories)
```

There are no controller, sensor or state child instances. Policy lives in the
module bound by `StarterPlayer.CharacterController`; the rows above are what it
reads and what the engine commits.

### R6 dimensions

Named constants, one derivation:

```text
R6 height                 5.0 m
R6 capsule radius         1.0 m
R6 capsule half segment   1.5 m
total height              2 * (radius + half segment) = 5.0 m
skin width                0.1 m (10% of radius)
```

The constants are `R6_CAPSULE_RADIUS`, `R6_CAPSULE_HALF_SEGMENT` and
`CHARACTER_HEIGHT` in `scene/characters/Characters.hpp`; the skin is
`physics::CHARACTER_SKIN_FRACTION` of the radius. The capsule stays upright.
`Collider::Extent` is the single source of radius and half segment, and
`MoveCharacter` finds the feet from it. The root part is invisible and its
`Part` size is the capsule's full bounds for selection and Studio handles. The
six visible parts are non-simulated and non-colliding.

## Character intent

`CharacterIntent` is the only gameplay input a character consumes. It is a row
on the `Humanoid`, not saved and not replicated (clients send input messages).

| Field | Meaning |
|---|---|
| `MoveDirection` | Desired world-space direction, length at most 1 |
| `FacingDirection` | Desired facing, zero for "motor decides" (`AutoRotate`) |
| `Jump` | Press edge, consumed by the tick that reads it |
| `Look` | Optional aim direction |
| `Actions` | Bounded named action requests (id, name, source tick, driver token, lease generation) |
| `Sequence`, `SourceTick` | Monotonic per driver; stale or reordered writes are refused |
| `Expiry` | Tick after which the row reads as neutral |
| `Lease` | Current driver kind (`Player`, `Bot`, `Script`, `Replay`), token and generation |

The row holds no pointer or player id. Missing or expired intent is neutral,
never the last movement repeated forever. The tick reads one committed snapshot,
so intent cannot change halfway through `Step`. Directions are normalised at
the boundary; zero is allowed, NaN and infinity are refused.

### Driver leases

Exactly one driver holds a character's lease. A lease is `(kind, token,
generation)`; writes carrying an old generation are refused and counted.

| Operation | Effect |
|---|---|
| `CharacterService:AcquireDriver(character, kind)` | Grants a token if the character has no driver or the caller outranks it by policy; bumps the generation |
| `CharacterService:SetIntent(token, move, jump, facing)` | Writes intent while the token is current |
| `CharacterService:ReleaseDriver(token)` | Writes neutral intent and clears the lease in one mutation |
| `Humanoid:Move(dir)`, `Humanoid.Jump` (authority) | Take a `Script` lease implicitly when no other driver holds one |
| Possession | `Players` revokes any lease and grants a `Player` lease atomically |

Shared control needs an explicit mixer that resolves one intent before the tick;
two writers never race on the row. Bots run on the server and emit
deterministic intent with explicit seeds; replays emit recorded intent. Neither
needs a fake `Player` or a different movement path.

### Actions and the AI seam

The [navigation and AI plan](../navigation-ai-system.md) owns behaviour,
navigation and the `BotController`. `BotController` holds a `Bot` lease and
writes one intent row per tick, with named actions in `Actions`. The character
side answers each request id with `Accepted`, `Refused`, `Running`,
`Completed`, `Cancelled` or `Failed`, a bounded reason and the source tick.
Acknowledgements for unknown ids, stale agent generations or old lease
generations are discarded. AI reads committed position, velocity, ground facts,
`CharacterState` and action results; it never writes transform, state, tracks
or bones. A lease change routes future intent only: it does not reset state,
cancel state work or restart animation.

| Case | Roster | Driver |
|---|---|---|
| NPC in an AI-only world | none; no `Players` service needed | `Bot` via `BotController` |
| Player's active character | in roster, active | `Player` |
| Player's idle roster character driven by a bot | in roster, not active | `Bot` |
| Cutscene or test | any | `Script` or `Replay` |

## Roster and possession

`Players` owns one relation table, the `PlayerCharacters` row on each `Player`:

- an ordered, bounded roster of live character models
- the active possessed character, or none
- the possession revision
- the player's spawn and respawn policy

Script surface: `Player:GetCharacters()`, `AddCharacter(character)`,
`RemoveCharacter(character)`, `SetActiveCharacter(character)`, and the events
`CharacterAdded`, `CharacterRemoving` (roster) and `ActiveCharacterChanged`
(control). `Player.Character` reads the active entry; assigning it runs the
same transaction.

A possession swap commits at the store mutation barrier:

1. Validate that the target is live, in the caller's roster, not possessed by
   another player, and that the caller has authority.
2. Release the old character's `Player` lease and write neutral intent.
3. Change the active relation and increment the revision.
4. Grant the new `Player` lease; the camera subject follows on the client
   because `CameraController` reads the active character.
5. Replicate the relation before accepting intent for the new revision.

The old character stays alive: it may idle, take a bot lease or be possessed
again. A character belongs to at most one roster and is possessed by at most
one player. Removing the active character revokes and selects no replacement
unless the player's policy does.

Client move messages carry the possession revision and sequence. The server
resolves the sender through `Players` and refuses intent whose revision is not
the sender's active possession. A client-supplied entity is never authority.

Health and death are character facts. `Players` observes the death of an active
character and applies that player's respawn policy. Anything else respawns only
when its own spawner or script asks.

## Spawning, outfits and `CharacterService`

The factory takes a description and a transform. It never takes a player, names
a model after one, or applies respawn policy. `Players`, bot spawners, scripts,
tests and authored worlds all call it.

```lua
local CharacterService = game:GetService("CharacterService")

local npc = CharacterService:CreateCharacter({
    Outfit = "Default",            -- preset name or a CharacterOutfit table
    CFrame = CFrame.new(0, 3, 0),
    Name = "Guard",
    Parent = workspace,            -- default workspace
})
local token = CharacterService:AcquireDriver(npc, Enum.DriverKind.Script)
CharacterService:SetIntent(token, Vector3.new(1, 0, 0), false, Vector3.zero)
```

| Call | Purpose |
|---|---|
| `CreateCharacter(desc)` | Build an R6 character from a preset or outfit; returns the model |
| `GetOutfitPresets()` | Names of built-in and registered presets |
| `RegisterOutfitPreset(name, outfit)` | Add a game preset (authority) |
| `ApplyOutfit(character, outfit)` | Transactional appearance change |
| `AcquireDriver`, `SetIntent`, `ReleaseDriver`, `GetDriver` | Lease API above |
| `Player:LoadCharacter()` | Player spawn policy: create from `StarterPlayer` settings or a `StarterCharacter` model, add to roster, possess |

`CharacterOutfit` on the model is the saved, replicated appearance:

- body colours per part
- classic shirt, pants and t-shirt texture references
- face texture
- body scale (uniform first, per-axis later)
- an ordered list of accessory references (attachment is Later)

Built-in presets (`Default`, `Blocky`, a few colour variants) ship as embedded
data, not files. `StarterPlayer.DefaultOutfit` names the preset
`LoadCharacter` uses; a `StarterCharacter` model under `StarterPlayer`
overrides it, as in Roblox.

Applying an outfit is an authority transaction: validate every reference first,
then change parts at one mutation barrier. A failed asset leaves the previous
outfit. The outfit revision invalidates attachment and skinning caches without
scanning unchanged characters.

On spawn the factory copies each child of `StarterPlayer.StarterCharacterScripts`
into the new model (see [player-scripts.md](player-scripts.md#startercharacterscripts)).

## Humanoid tuning and output

`Humanoid` keeps Roblox names and holds tuning plus committed facts. Units are
this engine's metres and `workspace.Gravity` of 9.81, not studs. The Luau motor
reads tuning through `ctx.Humanoid`; nothing in C++ interprets it except
`MoveCharacter`'s geometric limits.

| Property | Default | Read by |
|---|---|---|
| `WalkSpeed` | 16 m/s | Motor |
| `JumpPower` | 7 m/s (the `JumpSpeed` field; a 2.5 m apex) | Motor; `ctx.Humanoid.JumpHeight` is derived from it |
| `AutoRotate` | true | Motor |
| `StepHeight` | 1.0 m | `MoveCharacter` |
| `MaxSlopeAngle` | 53.13 degrees (a normal with 0.6 up) | `MoveCharacter` walkable test |
| `GroundSnapDistance` | 0.5 m | `MoveCharacter` |
| `HipHeight` | 5 (the `Height` field) | scripts only |
| `Health`, `MaxHealth` | 100 | State policy, `Players` |
| `MoveDirection` | read-only | committed intent direction |
| `Grounded`, `GroundNormal`, `ExternalVelocity` | read-only | committed by the step |

`GroundEntity` (the support the next step rides) is a committed field with no
script property. `FloorMaterial` is not built. `BasePart:ApplyImpulse` on a
character's root adds `impulse / mass` to `ExternalVelocity`; each step
decays it to a tenth per second (`script::EXTERNAL_VELOCITY_DECAY`) and the
motor adds what is left.

Every Roblox `Humanoid` member is meant to be classified in a checked-in
compatibility manifest; that manifest is not built yet. Tools stay on `Tool`,
`Backpack` and the grip path; `Humanoid:LoadAnimation` forwards to `Animator`.

`Humanoid:ChangeState(name)` and `SetStateEnabled(name, enabled)` write
requests and flags that the `States` module reads; they do not commit state
themselves. States are names (`"Running"`); `Enum.HumanoidStateType` is not
accepted yet.

## `MoveCharacter`

`physics::MoveCharacter` (`physics/MoveCharacter.hpp`) is the one movement
primitive. `ctx:Move(velocity)` calls it, and it never decides how fast to go.
It reads the store and writes nothing, so the authority, a predicting client
and a test get the same answer.

Input: the capsule's collider and root, the pose, the requested velocity, the
step's seconds, and `StepHeight`, `MaxSlopeAngle`, `GroundSnapDistance` and the
support the last step stood on. Output: the new pose, the resolved velocity
(relative to the support), the support's velocity, `Grounded`,
`GroundNormal`, `GroundEntity`, up to eight hits (entity, normal, `Climbable`),
the slide count and whether the move stepped.

1. Gather the solid colliders of both indexes in one box around the whole move
   (travel, a step's lift and the ground probe), sorted by entity id, and push
   the capsule out of anything it starts inside.
2. Add the support's carry: `v_linear + w x r` of the ground entity at the
   feet, and its yaw. A support that is gone carries nothing.
3. Sweep along the displacement and stop a skin (a tenth of the radius) short
   of the first solid hit, measured along the motion. Normals are measured
   again from the capsule's core segment, which stays a radius inside.
4. A steep face met while grounded and not rising, or any contact that stops
   the capsule dead (a rounded base on a ledge's edge): try up by
   `StepHeight` (headroom), forward, then drop the base sphere. Accept when
   the landing is walkable, higher than the start, and its contact no higher
   than `StepHeight` above the old feet; a probe dropped just inside a
   ledge's edge reads the face the rounded base rests on. Otherwise slide
   along a steep face level.
5. Slide: project the remainder onto the hit plane and repeat, at most three
   slides. Walking up a walkable slope keeps its pace; walkable ground only
   removes a fall from the velocity.
6. Not rising: sweep the base sphere down a skin plus `GroundSnapDistance`
   (a skin when the move started airborne) and settle 5 mm above walkable
   ground, measuring the last gap exactly so a resting capsule does not move.
   Rising never snaps, so a jump leaves the ground.

Several `ctx:Move` calls in one `Step` chain from the previous result; only the
first rides the support. The commit after `Step` writes `Transform`, `Motion`,
ground facts and `CharacterState` together.

Dynamic bodies: `physics::PushCharacterContacts` gives each dynamic body the
last move hit a speed change along the part of the requested velocity that
drove into it, at most `MAXIMUM_CHARACTER_PUSH_SPEED` (4 m/s) and shared by
mass against a 10 kg character, once per body per step, authority only. The
root stays a kinematic body in the broad phase for queries, triggers and
other bodies. Two characters moving into each other in one tick resolve by
step order (entity order).

Tuning is clamped at the property boundary: `StepHeight` and
`GroundSnapDistance` 0 to 100, `MaxSlopeAngle` 0 to 89.

## Prediction and reconciliation

The predicting client runs the same bound module the authority runs.

- `client::PredictLocalPlayerMove` advances the predicted copy
  (`LocalPlayerPrediction`: pose, velocity, humanoid, `CharacterState`) by
  one input with `script::PredictCharacter`, which builds `ctx` from the copy
  with `Predicting = true` and calls `Step`. `ctx:Move` sweeps against the
  replica's colliders; nothing in the store is written.
- On an authoritative update `client::ReconcileLocalPlayerPrediction` resets
  the copy to the acknowledged rows and replays `Step` for every
  unacknowledged input. More than `script::PREDICTION_REPLAY_WINDOW` (32)
  unacknowledged inputs snap to the authority instead.
- The visible root is the predicted root plus a decaying visual correction.
- A portal or wormhole crossing keeps its replay clock: inputs replayed in
  this world use `Step`; replays in another world's coordinates, or with no
  controller bound, carry the pose on at its velocity.

`Step` must be a pure function of `ctx` ([player-scripts.md](player-scripts.md#the-step-contract)).
Replays are bounded by the input window; beyond it the client snaps.

Only the local active character is predicted. Other characters interpolate
replicated rows.

## Character state

`CharacterState` on the `Humanoid` (`scene/characters/CharacterState.hpp`):

| Field | Meaning |
|---|---|
| `Name` | Stable `core::Name`, `"Idle"` before the first step |
| `Previous` | Previous name |
| `Elapsed` | Seconds in the current state (fixed-tick accumulated) |
| `Revision` | Increments on every change |
| `Requests` | Up to 4 `ChangeState` names, oldest first; every request a step saw is consumed |
| `Disabled` | Up to 8 names disabled by `SetStateEnabled(name, false)` |

Unknown custom names round-trip through save, replication and portal transfer
as text. The engine stores and replicates the row; `ctx:SetState(name)` is the
only writer of `Name`, and the last call in a step wins. At most one state
change commits per character per tick. Each change appends to the bounded
`CharacterStateEvents` resource (cleared each step); after the barrier each
script runtime reads it with a cursor and fires `Humanoid.StateChanged(old,
new)`, then `Jumping(false)` / `FreeFalling(false)` when leaving those states,
`Died()` entering `Dead`, `Jumping(true)` and `FreeFalling(true)` entering
them, and `Running(speed)` entering `Running` (or `Running(0)` entering `Idle`
from it), in Luau and JavaScript alike. `Humanoid:GetState()` returns the
name.

### Default state policy

The default `CharacterController.States` module evaluates `States.List` in
order and commits the first match:

1. `Dead` when `Health <= 0` (never disabled, ignores requests).
2. `Physics` while requested, and held until another request. The motor stops
   driving a `Dead` or `Physics` body.
3. A request from `ChangeState` for an enabled state.
4. `Climbing` while the motor pushes into a `Climbable` surface.
5. `Jumping` on the tick a grounded jump is accepted.
6. `Freefall` with no walkable support.
7. `Landed` for one tick after `Freefall`, `Jumping` or `Climbing`.
8. `Running` when grounded horizontal speed is above 0.1.
9. `Idle` otherwise.

An entry may declare `Residence` (seconds held once entered; only entries
above it may take over sooner) and `Cooldown` (seconds after leaving it,
measured from when the next state began). A disabled state is skipped. Ties are
list order. A game edits the list, adds states, or replaces the module.

Gameplay state and animation state stay separate: `Animate` may crossfade
freely without changing `CharacterState`, and animation completion can only
enqueue a request for the next tick.

## Simulation LOD

Each character carries `CharacterFidelity` on the `Humanoid`
(`scene/characters/Fidelity.hpp`). It is runtime state: a snapshot keeps it,
as it keeps `CharacterIntent`, so a restored world schedules the same ticks;
the wire never carries it (`LastStepTick` moves every step) and a portal
transfer leaves it for the destination to derive.

| Field | Meaning |
|---|---|
| `Tier` | `Full`, `Reduced`, `Coarse` or `Dormant` |
| `Reason` | `Possessed`, `Important`, `Promoted`, `Near`, `Far`, `Unobserved` or `Disabled` |
| `Interval` | Ticks between steps: 1, 2, 4 or 8 |
| `LastStepTick`, `StepTicks` | The tick of the last step and how many ticks it covered |
| `PromotedUntilTick` | Full is held through this tick |
| `Important` | Set by `CharacterService:SetImportant` |
| `LastHealth`, `StateRevision` | What the last pass saw, to notice damage and a state change |

`character.tier` runs on the authority before `character.step`
(`scene::UpdateCharacterFidelity`). For each enabled humanoid, in order:

1. `CharacterFidelitySettings.Enabled` off: `Full`, `Disabled`.
2. A `Player` lease (possessed): `Full`, `Possessed`.
3. `Important`: `Full`, `Important`.
4. Promoted: `Full`, `Promoted`. Health lower than last tick, or a state change
   into `Dead` or `Physics`, holds Full for `PromotionSeconds` (default 2);
   `CharacterService:Promote(character, seconds)` does the same explicitly.
5. No viewer: `Full`, `Unobserved`. Viewers are possessed characters' roots,
   plus the active camera where the world has a local player (a dedicated
   server's camera watches nothing).
6. Otherwise by distance to the nearest viewer: `Full` below
   `ReducedDistance` (25 m), `Reduced` below `CoarseDistance` (50 m), `Coarse`
   below `DormantDistance` (100 m), `Dormant` past it. A tier changes only once
   the distance is `Hysteresis` (3 m) past the boundary. Reason `Near` for
   Full, `Far` otherwise.

`CharacterService:SetFidelitySettings({ReducedDistance, CoarseDistance,
DormantDistance, Hysteresis, PromotionSeconds, Enabled})` writes the world's
`CharacterFidelitySettings` resource (distances must ascend);
`GetFidelitySettings()` reads it back. `CharacterService:GetFidelity(character)`
returns `{Tier, Reason, Interval}` and `Humanoid.SimulationTier` is the tier
name, both readable from Luau and JavaScript; a humanoid with no row (a
replica, or one not yet ticked) reads `Full`.

| Tier | `Step` | `Animate` | Track clock and markers | Presentation |
|---|---|---|---|---|
| `Full` | every tick | every tick | every tick | every frame |
| `Reduced` | every 2nd tick | on its step ticks | every tick | every 2nd tick |
| `Coarse` | every 4th tick | on its step ticks, base layer only | every tick | every 4th tick |
| `Dormant` | none; falls and lands every 8th tick | none, graph frozen | every tick | every 8th tick |

**Scheduling is by fixed tick only.** A character of interval `n` is due when
`(tick + phase) % n == 0`, the phase coming from its entity id, or when `n`
ticks have passed since its last step, so no character is ever staler than its
interval and every due character steps once per interval
(`scene::StepTicksDue`). `ctx.DeltaTime` is the ticks since its last step
times the fixed delta, at most `MAXIMUM_STEP_TICKS` (8), so a tiered
character covers the same ground and a promoted one catches up in one step.
`ctx.Tier` is filled; the default motor skips turn smoothing below `Full`.
Prediction always steps at `Full`.

A `Dormant` character does not run `Step`: it takes the same fall the engine
gives a world with no controller bound (level velocity dropped, gravity
through `MoveCharacter`, ground facts committed, no state change). It keeps
its intent, so it walks again once promoted or once a viewer comes near.

**Combat authority never waits for a tier.** `TakeDamage`, health and death
are written when they happen; the damage itself promotes the character on the
next `character.tier`, so the `Dead` state is decided by a Full step.

Metrics (`core::Metrics`, process-wide: with several worlds the last one ticked
wins): gauges `character.tier.full`, `.reduced`, `.coarse`, `.dormant`,
`character.step.stepped`, `character.step.microseconds` (wall time of the last
`character.step`) and `character.step.staleness_ticks` (the most ticks any step
that tick covered), and the counter `character.tier.promotions`.
`CharacterService:GetStatistics()` returns the gauges to a script, for display
only.

Not built: a per-world tier budget, a promotion budget per tick, waking on
contact, and Studio showing each character's tier.

## Save, replication and authority

| Data | Save | Replicate | Writer |
|---|---|---|---|
| `Humanoid` tuning, health | yes | yes | authority scripts |
| `CharacterIntent` | no | input message | lease holder through the engine |
| `Transform`, `Motion`, ground facts | snapshot | yes | commit after `Step` |
| `CharacterState` (name, previous, elapsed, revision) | snapshot | yes | `States` via `ctx:SetState` |
| State requests, disabled set | snapshot | yes (the predicting policy reads them) | authority scripts |
| `PlayerCharacters` roster and possession | runtime snapshot | yes | `Players` transactions |
| `CharacterOutfit`, outfit presets | yes | yes | spawn policy, scripts |
| `CharacterFidelity` | no | no | `character.tier` |
| Prediction buffer | no | no | local client |

Character replication carries no player owner. `Players` replicates rosters
separately, so AI-only worlds omit `Players` and keep the full stack.

## Migration

Each step leaves one active path. Readers may accept old data; writers emit only
the new form.

1. Add `CharacterIntent` and leases; route existing local and remote movement
   through them before changing movement.
2. Move `Character::Owner`, `PlayerCharacter`, player spawn and respawn, camera
   follow, input permission and network ownership into `Players` and client
   bindings. Add the roster. Delete `Owner`.
3. Split `MakeCharacter` into the player-free factory plus `LoadCharacter`;
   add `CharacterService` and outfit presets. Route bots and tests through it.
4. Make the R6 root a capsule. Done with step 5.
5. Add `MoveCharacter`, `CharacterState`, the `Step`/`Animate` binding and the
   default `PlayerModule` in one change; delete `StepCharacters`,
   `GroundCharacters`, `ClipCharacterVelocity` and the C++ camera policy in the
   same change once parity passes. Done: `DriveHumanoid`, `StepCharacterAlone`
   and `WakeMovingCharacters` went with them.
6. Switch client prediction to replay the bound `Step`. Done.
7. Add `CharacterFidelity` and tiered scheduling. Done.
8. Animation steps in [animation.md](animation.md#migration).

## Phases and gates

| Phase | Work | Gate |
|---|---|---|
| 0 Isolation | Intent, leases, roster, possession, player-free factory | Characters run with no `Players`; one player swaps between several characters atomically; a bot takes the released one; stale intent for the old revision is refused |
| 1 Capsule | R6 constants, capsule root, matching bounds | Character, physics, replication, replay and determinism suites pass with a capsule; spawn height, slopes, walls, portals, Studio collider checked headlessly |
| 2 Sweep and states | `MoveCharacter`, `CharacterState`, Luau `Step` binding, default modules | Idle, run, brake, jump, fall, land, death, disabled states, forced physics, wall slide, corners, stairs at and above `StepHeight`, slopes either side of `MaxSlopeAngle`, ceilings, moving platforms, vanishing supports, knockback, two characters, portals |
| 3 Prediction | Client replay of `Step` | Two clients under loss and variable latency on stairs and a moving platform; correction size and replay cost reported; an edited `Motor` changes both sides |
| 4 Spawning | `CharacterService`, outfits, presets, `StarterCharacterScripts` | Presets save, replicate and apply transactionally; a bad asset keeps the previous outfit |
| 5 LOD | Tiers, scheduling, promotion | A populated town with a few combatants: tier reasons inspectable, combat promotes without spikes over budget, no stale decision beyond declared staleness |
| 6 Stress | Crowd and joint-chain demos | See below |

## Stress demos

- **Crowd.** `CrowdStress.luau` (`just crowd-stress`): a 200 m plaza with
  `CrowdCount` characters (default 300) from `CharacterService:CreateCharacter`
  across every outfit preset, each under a `Bot` lease walking between
  waypoints with simple separation, animated by the default `Animate`,
  colliding as capsules. Every second character wears a skinned body: one
  `EditableMesh` built by the script, skinned to the seven R6 bones (shoulders
  and hips blend half and half with the torso), on a `SkinnedMeshPart` worn as
  an accessory on the root. The script moves the R6 bone tree under that part
  and names it the `Animator`'s rig, so the one skeleton the tracks pose is the
  one the GPU palette reads, and hides the rigid limbs. Tiers are measured from
  the camera (or a player who joins at the south edge spawn); the scene shows
  and prints the character count, each tier's count, characters stepped and
  the last `character.step` time. `just crowd-tick-cost` runs the authority
  tick with 300 walkers, tiers off then on (`just preset=release-tests
  crowd-tick-cost` for optimised numbers). Measured on `release-tests`,
  headless, 240 ticks after 10 to settle, one possessed viewer at the south
  edge, tier distances 40, 70 and 120 m (63 Full, 83 Reduced, 94 Coarse, 60
  Dormant with tiers on):

  | Tiers | Whole tick | `character.step` |
  |---|---|---|
  | off | 16.1 to 16.7 ms | 5.8 to 5.9 ms (19.4 us per character) |
  | on | 7.5 to 7.6 ms | 2.7 ms |

  The whole tick includes physics, `Animate` and the track clock; it does not
  include presentation sampling or skinning, which only a drawing host runs.
- **Joint chains.** Long joint and weld chains against the 4,096 joint cap
  (`JointChainStress.luau`, `just joint-chain-stress`). The cap degrades, not
  faults: each scheduled tick physics counts `JointInstance`, `WeldConstraint`
  and `Constraint` rows, solves the 4,096 lowest entity ids and leaves the rest
  out as if disabled (`scene::JointAdmission`). Older joints keep solving,
  removing joints admits the next ones on the next tick, a warning names the
  inactive count each time it changes, the `physics.joints.inactive` gauge
  holds it, and the read-only `Active` property on every joint class reports
  it to Luau and JavaScript. Creation is not refused, so a saved place past
  the cap still loads. Studio does not yet show the count against the cap.

Both run headless as release-preset profiles and as visible demos.

## Tests and profiling

Suites: `engine.scene.characters` (factory, tree, outfits, state row, save),
the `Players` suites (roster, swaps, respawn, `Player.Character`),
`engine.physics.characters` (`MoveCharacter`), `server.replication` (intent,
revision, authority, state, outfit), `client.scene.tick` (prediction replay,
camera follow on swap), and both script runtimes for the same surface.

One focused case per error branch: missing root, unbound controller module,
`Step` error (character holds position, error reported once per revision),
disabled or unknown custom state, stale possession revision, duplicate
possession, bot handoff, stale action acknowledgement after a lease change,
invalid capsule dimensions, a same-tick landing state with exactly one movement
integration, a replica write.

Release profile with idle, moving and outfit-heavy crowds: `Step` time per
character and tier, `ctx:Move` calls and slide iterations, state transitions,
replay inputs per correction, possession swaps and refused intents, promotions
per tick, allocations per tick. A steady idle character does no allocation, no
track creation and no outfit scan.

## Later

Kept as seams; none ships with the first stack.

### Accessories

`Accessory` owns a non-simulated, non-colliding `Handle`. Attachment resolves by
stable name: find the `Attachment` under the handle, find the same name under
the rig, give the handle one derived `CharacterLimb` on that limb's bone,
composing handle-attachment inverse with the rig attachment frame. No unique match leaves it unattached with a
diagnostic. Rebuild on accessory, handle, name, rig or ancestry revision, never
by per-frame scan. Deleting the target attachment leaves the accessory in place.
Skinned accessories share the character's bone palette.

### Layered clothing

Inner cage, outer cage, stable layer order, puffiness, and a reference to the
character's bone palette. A cage mapping compiles when body mesh, clothing mesh,
rig, scale or layer order changes; presentation applies the cached mapping and
the current palette. Invalid cages keep the last valid result. First slice is
deterministic cage deformation; cloth simulation, wind and tearing come later
behind the same data and never add bodies to the default character.

### Ragdoll handoff

A `RagdollController` owns generated joint bodies, activation, entry velocity
and recovery policy. Entering ragdoll stops `Step` from moving the root,
hands root and limbs to authority joint bodies, and sets a `Ragdoll` state.
Animation continues only on bones outside the ragdoll mask. Exit finds a safe
capsule pose (overlap and support check), copies root velocity, disables the
bodies and resumes `Step`; with no safe pose the character stays ragdolled.
Place files save configuration, not a collapsed pose.

### Climb, swim and seat

Each is a motor path in `CharacterController.Motor` plus a state, and an engine
query primitive where needed (`QueryClimbSurface`, water volume lookup,
seat attachment). The primitives return facts into `ctx`; policy stays in Luau.

### Authored state graphs

A `CharacterStateBlueprint` saved asset (stable state names, exclusive and
parallel regions, ordered transitions with priority, residence, cooldown and
guards over committed facts) edited in Studio through `ang` and compiled to a
bounded table that the `States` module interprets. The engine does not link
`angview` or ImGui; Studio adapts its graph to a device-free document at save.
Same-tick dataflow cycles fail compilation; cross-tick state cycles are legal.
Unknown node types stay in the document and fail compilation with a named
diagnostic. Editor layout never affects the compiled hash.
