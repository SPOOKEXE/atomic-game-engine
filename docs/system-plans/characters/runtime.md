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
   fallback controller. A character with no bound controller module stands
   under gravity.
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
| `scene::StepCharacters` | Writes horizontal velocity and jump speed in C++ | Deleted; `CharacterController.Motor` decides velocity |
| `physics::GroundCharacters` | Ground ray | Deleted; ground facts come from `MoveCharacter` |
| `physics::ClipCharacterVelocity` | Stops commanded velocity at walls | Deleted; replaced by the capsule sweep and slide |
| `scene::CameraController`, `CameraMode` | C++ camera policy resource | Deleted; `CameraController` is a Luau module |
| `game::MoveInput`, client prediction | Direction, jump edge, replay of unacknowledged moves | Gains facing, sequence and possession revision; replay calls Luau `Step` |
| `Animator`, `AnimationTrack`, `AnimationBuffer` | Playback, rig binding, procedural clips | Kept; extended in [animation.md](animation.md) |

The default root is described as a capsule but uses a box. That is the first
mismatch to remove; `ShapeKind::Capsule` already exists in scene, queries,
narrow phase, solver and Studio collider drawing.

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

The capsule stays upright. `Collider::Extent` is the single source of radius and
half segment; feet, head and `Humanoid.Height` derive from it. The root part is
invisible and its `Part` size is the capsule's full bounds for selection and
Studio handles. The six visible parts are non-simulated and non-colliding.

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

`Humanoid` keeps Roblox names and holds tuning plus committed facts. The Luau
motor reads tuning through `ctx.Humanoid`; nothing in C++ interprets it except
`MoveCharacter`'s geometric limits.

| Property | Default | Read by |
|---|---|---|
| `WalkSpeed` | 16 | Motor |
| `JumpPower` | 50 (`UseJumpPower`) or `JumpHeight` 7.2 | Motor |
| `AutoRotate` | true | Motor |
| `StepHeight` | 2.0 | `MoveCharacter` |
| `MaxSlopeAngle` | 89 degrees | `MoveCharacter` walkable test |
| `GroundSnapDistance` | 0.5 | `MoveCharacter` |
| `HipHeight` | root-to-ground offset | Factory and `MoveCharacter` |
| `Health`, `MaxHealth` | 100 | State policy, `Players` |
| `MoveDirection` | read-only | committed horizontal direction |
| `FloorMaterial` | read-only | resolved from the ground entity |

Committed output on the authority, read-only to scripts: `Grounded`,
`GroundNormal`, `GroundEntity`, `Velocity` (on `Motion`), `ExternalVelocity`.
`HipHeight` means Roblox's root-to-ground offset; legacy full-height values are
converted on load.

Every Roblox `Humanoid` member is classified in a checked-in compatibility
manifest as implemented, forwarded to another instance, deprecated alias or
unsupported with a reason. `bindings-check` fails when an entry lacks its Luau
and JavaScript surface. Tools stay on `Tool`, `Backpack` and the grip path;
`Humanoid:LoadAnimation` forwards to `Animator`.

`Humanoid:ChangeState(name)` and `SetStateEnabled` write requests and flags that
the `States` module reads; they do not commit state themselves.

## `MoveCharacter`

`physics::MoveCharacter` is the one movement primitive. It is called by
`ctx:Move(velocity)` from Luau and never decides how fast to go.

Input: the character's capsule, current root, the requested velocity, `dt`,
`StepHeight`, `MaxSlopeAngle`, `GroundSnapDistance`, skin width, a snap flag
(off on the tick a jump starts). Output: new root position, resolved velocity,
`Grounded`, `GroundNormal`, `GroundEntity`, hit list.

1. Add support displacement: `v_support = v_linear + w x r_contact` of the
   current ground entity. Standing on a platform rides it.
2. Sweep the capsule along the displacement and stop at skin width before the
   first solid hit.
3. Project the remainder onto the hit plane and repeat, at most three slides.
4. Grounded and blocked by a low obstacle: try up by `StepHeight`, forward,
   down, with headroom checks. Accept if the landing is walkable.
5. Grounded, not jumping: snap down within `GroundSnapDistance` onto a
   walkable surface.
6. Classify ground: walkable when the normal is within `MaxSlopeAngle` of up.
   A steep surface is a wall for ascent and a slide surface downward.
7. Return results; nothing is written until the commit.

Several `ctx:Move` calls in one `Step` chain from the previous result (a motor
may move horizontally, then vertically). The commit after `Step` writes
`Transform`, `Motion`, ground facts and `CharacterState` together.

Tuning validation at the property boundary: no negative values, `StepHeight`
not above total capsule height, nothing non-finite. Defaults are named
constants tuned against the R6 physics cases.

Dynamic bodies: a character hit applies a bounded push impulse to a dynamic
body; an impulse on the character adds to `ExternalVelocity`, which decays
under a named policy and is passed to the motor as `ctx.ExternalVelocity`.
Both are authority-only and deterministic; conflicting character moves break
ties by entity id. The collider stays in the broad phase for queries, triggers
and other bodies; the sweep owns its displacement.

The old `GroundCharacters`, `StepCharacters` and `ClipCharacterVelocity` path
is deleted in the same change that lands the sweep. Two live paths would let
registration order decide movement.

## Prediction and reconciliation

The predicting client runs the same bound module that the authority runs.

- Each input the client sends is kept with its sequence.
- On a new input the client builds `ctx` from its predicted copy of the local
  character (root, velocity, ground facts, state, elapsed) and calls `Step`,
  with `ctx.Predicting = true`. `ctx:Move` sweeps against replica colliders.
- On an authoritative update it resets the copy to the acknowledged rows and
  replays `Step` for every unacknowledged input.
- The visible root is the predicted root plus a decaying visual correction.
- Reconciliation compares root, velocity, ground facts and state name. It never
  compares bone poses or track times.

`Step` must therefore be a pure function of `ctx` ([player-scripts.md](player-scripts.md#the-step-contract)).
Reproducible fixed ticks do not prove bitwise determinism across machines;
correction size and replay cost are measured, not assumed zero. Replays are
bounded by the input window (default 32 inputs); beyond it the client snaps.

Only the local active character is predicted. Other characters interpolate
replicated rows.

## Character state

`CharacterState` on the `Humanoid`:

| Field | Meaning |
|---|---|
| `Name` | Stable `core::Name`; built-ins map to `HumanoidStateType` at the compatibility boundary |
| `Previous` | Previous name |
| `Elapsed` | Seconds in the current state (fixed-tick accumulated) |
| `Revision` | Increments on every change |
| `Requests` | Bounded queue of `ChangeState` requests (name, source, sequence, expiry) |
| `Disabled` | Bounded set of names disabled by `SetStateEnabled(name, false)` |

Unknown custom names round-trip through save, replication and import intact. The
engine stores and replicates the row; `ctx:SetState(name)` from the `States`
module is the only writer. At most one state change commits per character per
tick. Each change appends to the bounded `CharacterStateChanges` resource; after
the mutation barrier the script layer drains it and fires
`Humanoid.StateChanged(old, new)` and the specific Roblox events (`Jumping`,
`FreeFalling`, `Died`, `Running`).

### Default state policy

The default `CharacterController.States` module evaluates an ordered list and
commits the first match:

1. `Dead` when `Health <= 0` (safety, not interruptible, ignores requests).
2. `Physics` while requested; disables automatic locomotion until another
   request.
3. An accepted request from `ChangeState` for an enabled state.
4. `Jumping` on the tick a grounded jump is accepted.
5. `Freefall` with no walkable support.
6. `Landed` for one tick after airborne to grounded.
7. `Running` when grounded horizontal speed is above 0.1.
8. `Idle` otherwise.

Each entry may declare minimum residence, cooldown and re-entry; ties are
resolved by list order, never by iteration order. Requests that lose are
consumed or retained by their declared policy. `Seated`, `Climbing` and
`Swimming` slot in above `Jumping` when their motors exist. A game edits the
list, adds states, or replaces the module; parallel regions (locomotion plus
upper body) are a Luau composition in the same module, with the row holding the
locomotion region and extra regions in module-declared attributes.

Gameplay state and animation state stay separate: `Animate` may crossfade
freely without changing `CharacterState`, and animation completion can only
enqueue a request for the next tick.

## Simulation LOD

Each character carries `CharacterFidelity` on the `Humanoid` (not saved, not
replicated):

| Field | Meaning |
|---|---|
| `Tier` | `Full`, `Reduced`, `Coarse` or `Dormant` |
| `Reason` | Why: `Possessed`, `Combat`, `Near`, `Visible`, `Distance`, `Forced` |
| `Interval` | Tick multiple between `Step` calls (1, 2, 4, none) |
| `Phase` | Stable offset so due characters spread evenly across ticks |
| `PromotedAt` | Tick of the last promotion |

`character.tier` runs first in the fixed tick. Inputs are distance to the
nearest interested viewer (player cameras and replication interest), possession,
recent damage or attack, an explicit `CharacterService:SetFidelityFloor(character,
tier)` and a per-world budget. Distance alone never demotes a possessed
character, a combatant inside its combat window, or anything a script has
floored.

| Tier | `Step` | `MoveCharacter` | `Animate` | Track clock | Presentation |
|---|---|---|---|---|---|
| `Full` | every tick | full sweep and step | every tick | every tick | every frame |
| `Reduced` | every 2nd tick | full sweep | every 2nd tick, motor skips optional work | every tick | throttled by distance |
| `Coarse` | every 4th tick | single sweep, no step-up | every 4th tick, base locomotion only | every tick | low rate or culled |
| `Dormant` | no | no; held unless pushed | no | paused, markers suppressed | culled |

`ctx.DeltaTime` is the interval times the fixed step, so a tiered character
covers the same distance. `ctx.Tier` lets the motor and graph skip optional
work. Scheduling is by tick multiple and stable phase, never wall clock.
Promotion happens at the start of a tick and runs one catch-up `Step` with the
accumulated `DeltaTime`, capped at 4 fixed steps; a promotion budget per tick
spreads bursts. A `Dormant` character wakes on intent, damage or contact.

Track time and gameplay markers advance every tick for every non-dormant
character, so hit windows and footsteps stay correct while pose sampling is
throttled; animation LOD is in [animation.md](animation.md#animation-lod).

Maximum staleness per subsystem is declared and checked: movement 4 ticks,
animation graph 4 ticks, presentation pose 250 ms. Studio shows each
character's tier and reason.

## Save, replication and authority

| Data | Save | Replicate | Writer |
|---|---|---|---|
| `Humanoid` tuning, health | yes | yes | authority scripts |
| `CharacterIntent` | no | input message | lease holder through the engine |
| `Transform`, `Motion`, ground facts | snapshot | yes | commit after `Step` |
| `CharacterState` (name, previous, elapsed, revision) | snapshot | yes | `States` via `ctx:SetState` |
| State requests, disabled set | snapshot | no | authority scripts |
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
4. Make the R6 root a capsule while keeping current movement.
5. Add `MoveCharacter`, `CharacterState`, the `Step`/`Animate` binding and the
   default `PlayerModule` in one change; delete `StepCharacters`,
   `GroundCharacters`, `ClipCharacterVelocity` and the C++ camera policy in the
   same change once parity passes.
6. Switch client prediction to replay the bound `Step`.
7. Add `CharacterFidelity` and tiered scheduling.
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

- **Crowd.** A few hundred animated, skinned R6 characters under bot leases:
  skin palettes, tracks, capsule movement and tiers together. Record `Step`
  time per tier, sweeps and slides, tracks sampled, palettes uploaded,
  allocations per tick.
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
