# Character runtime

The engine half of characters: what a character is, who may drive it, how it is
spawned and dressed, the capsule movement primitive, the state row, and
simulation LOD. Movement, state and animation *policy* are Luau modules
described in [player-scripts.md](player-scripts.md); animation playback is in
[animation.md](animation.md); how the pieces connect and tick is in
[overview.md](overview.md).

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
   fallback controller. A character with no bound controller module only
   falls (see [player-scripts.md](player-scripts.md#binding)).
5. The authority commits movement and state on the fixed tick. Presentation may
   interpolate or throttle poses but never changes gameplay.
6. A state is a semantic fact (`Running`, `Freefall`). How a body moves in that
   state is motor code; several states may share one motor path.
7. The character subsystem has no `Player` reference, `Players` include, input
   rule, camera rule or respawn policy. `Players` is a consumer and adapter;
   the dependency never points back up.
8. References cross files and the wire as stable names or entity references.
   Declaration-order numbers stay process-local.

## Engine pieces

| Piece | What it is |
|---|---|
| `scene::Character` | On the model: links `Root` and `Humanoid`; names no player |
| `scene::PlayerCharacters` | On the `Player`: roster, active possession, revision |
| `scene::Humanoid` | Movement tuning, health, committed ground facts (`Controls.hpp`) |
| `scene::MakeCharacter` | Player-free R6 factory with an outfit preset and a capsule root |
| `scene::CharacterLimb` | Limb carried by the root through an optional `Bone` ([animation.md](animation.md#bones-and-pose-binding)) |
| `physics::MoveCharacter` | The capsule sweep; ground facts come from it |
| `game::MoveInput` | Direction, jump, facing, possession revision, sent once per input tick; prediction replays the bound Luau `Step` |
| `Animator`, `AnimationTrack`, `AnimationBuffer` | Playback, rig binding, procedural clips ([animation.md](animation.md)) |

Camera policy is the Luau `CameraController`; no C++ camera controller or
`CameraMode` resource exists.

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

`CharacterIntent` (`scene/characters/Intent.hpp`) is the only gameplay input a
character consumes. It is a row on the `Humanoid`, kept by a snapshot and never
replicated (clients send `game::MoveInput`).

| Field | Meaning |
|---|---|
| `MoveDirection` | Desired world-space direction, length at most 1 |
| `FacingDirection` | Desired facing, zero for "motor decides" (`AutoRotate`) |
| `Jump` | Latched until the step consumes it; writing `false` does not clear a pending jump |
| `Kind` | Current driver: `None`, `Player`, `Script`, `Bot` or `Replay` |
| `Holder` | The `Player` for a player lease, null otherwise |
| `Generation` | Moves on every acquire and release; the token is this number |
| `Sequence` | Writes under the current lease; a player write carries its input tick |
| `WrittenTick` | Tick of the last write, for player expiry |

The row holds no player id beyond the lease holder. A player's intent lapses
to neutral `PLAYER_INTENT_EXPIRY_SECONDS` (0.25 s) after its last input, never
repeating the last movement forever; script, bot and replay intent stands until
rewritten or released. The tick reads one committed snapshot, so intent cannot
change halfway through `Step`. A move longer than one is normalised; NaN and
infinity are refused.

### Driver leases

Exactly one driver holds a character's lease. Writes carrying an old
generation are refused.

| Operation | Effect |
|---|---|
| `CharacterService:AcquireDriver(character, kind)` | `kind` is `"Script"`, `"Bot"` or `"Replay"`. Grants a token when nobody holds the lease or the same kind and holder do (the old token goes stale); returns nil when another driver holds it. Writes neutral intent |
| `CharacterService:SetIntent(character, token, move, jump, facing?)` | Writes intent while the token is current; returns false otherwise |
| `CharacterService:ReleaseDriver(character, token)` | Writes neutral intent and clears the lease in one mutation |
| `CharacterService:GetDriver(character)` | The current kind as text |
| `Humanoid:Move(dir)`, `Humanoid.Jump` (authority) | Take a `Script` lease implicitly when no other driver holds one |
| Possession | `SetActiveCharacter` revokes the old character's `Player` lease and grants one on the new character in one transaction; only possession grants a `Player` lease |

Two writers never race on the row: a second driver is refused until the first
releases. Bots run on the server and write intent through a `Bot` lease;
replays write through a `Replay` lease. Neither needs a fake `Player` or a
different movement path.

### The AI seam

The [navigation and AI plan](../navigation-ai-system.md) owns behaviour,
navigation and the `BotController`, which holds a `Bot` lease and writes intent.
AI reads committed position, velocity, ground facts and `CharacterState`; it
never writes transform, state, tracks or bones. A lease change routes future
intent only: it does not reset state or restart animation.

| Case | Roster | Driver |
|---|---|---|
| NPC in an AI-only world | none; no `Players` service needed | `Bot` |
| Player's active character | in roster, active | `Player` |
| Player's idle roster character driven by a bot | in roster, not active | `Bot` |
| Cutscene or test | any | `Script` or `Replay` |

Named action requests on the intent row, their acknowledgements (`Accepted`,
`Refused`, `Running`, `Completed`, `Cancelled`, `Failed`) and a shared-control
mixer are [later](#later).

## Roster and possession

`Players` owns one relation, the `PlayerCharacters` row on each `Player`
(`scene/characters/Characters.hpp`):

- an ordered roster of up to `MAXIMUM_ROSTER_CHARACTERS` (8) live models
- the active possessed character, or none
- the possession revision, moved on every change of the active character

Script surface (Luau and JavaScript): `Player:GetCharacters()`,
`AddCharacter(character)`, `RemoveCharacter(character)`,
`SetActiveCharacter(character)`, the `CharacterRosterChanged` signal (roster),
and `CharacterAdded` and `CharacterRemoving` (the active character arriving and
going). `Player.Character` reads the active entry; assigning it adds the model
to the roster when needed and possesses it in one transaction.

`SetActiveCharacter` commits in order:

1. Validate: authority world, live `Player`, target null or a live roster
   entry.
2. Revoke the old character's `Player` lease (neutral intent) and record its
   `CharacterRemoving`.
3. Set the active entry and move the revision.
4. Grant the `Player` lease on the new character, hand its root to the player
   and record `CharacterAdded`. The camera follows on the client because
   `CameraController` reads the active character.

The old character stays alive: it may idle, take a bot lease or be possessed
again. A character belongs to at most one roster. Removing the active
character deactivates first and selects no replacement.

Client move messages carry the possession revision. The host resolves the
sender through `Players` and refuses a move whose revision is not the sender's
current possession. A client-supplied entity is never authority.

Health and death are character facts. `scene::UpdateRespawns` watches each
player's active character: when it is dead or gone and
`Players.CharacterAutoLoads` is set, the player gets a new character through
`LoadCharacter` after `Player.RespawnTime`. Anything else respawns only when
its own spawner or script asks.

## Spawning, outfits and `CharacterService`

The factory (`scene::MakeCharacter`) takes a description and a transform. It
never takes a player, names a model after one, or applies respawn policy.
`Players`, bot spawners, scripts, tests and authored worlds all call it.

```lua
local CharacterService = game:GetService("CharacterService")

local npc = CharacterService:CreateCharacter({
    Outfit = "Medic",              -- a name from GetOutfits(); default "Default"
    CFrame = CFrame.new(0, 0, 0),  -- the feet
    Name = "Guard",
    Parent = workspace,            -- default workspace
})
local token = CharacterService:AcquireDriver(npc, "Script")
CharacterService:SetIntent(npc, token, Vector3.new(1, 0, 0), false)
```

| Call | Purpose |
|---|---|
| `CreateCharacter(options)` | Build an R6 character from a preset (authority); unknown options or presets raise |
| `GetOutfits()` | Names of the built-in presets |
| `AcquireDriver`, `SetIntent`, `ReleaseDriver`, `GetDriver` | Lease API above |
| `SetImportant`, `Promote`, `GetFidelity`, `SetFidelitySettings`, `GetFidelitySettings`, `GetStatistics` | [Simulation LOD](#simulation-lod) |
| `Player:LoadCharacter()` | Player spawn policy: destroy the possessed body, build from `StarterPlayer.CharacterOutfit`, add to the roster and possess, clone `StarterCharacterScripts`, refill `Backpack` from `StarterGear` |

A preset (`scene/characters/CharacterOutfits.hpp`) is four body colours (head,
torso, arms, legs) and at most one single-part accessory (`Cap`, `Helmet`,
`Backpack`, `Visor`, `Scarf`) attached through `EquipAccessory`. The table is
compiled in: `Default`, `Explorer`, `Engineer`, `Medic`, `Ranger`, `Courier`,
`Pilot`, `Gardener`. `CharacterOutfit` on the model holds the preset name,
saved and replicated as text. `StarterPlayer.CharacterOutfit` names the preset
`LoadCharacter` uses.

On spawn `LoadCharacter` copies each child of
`StarterPlayer.StarterCharacterScripts` into the new model (see
[player-scripts.md](player-scripts.md#startercharacterscripts)).

### Accessories

`Accessory` is a `Model` with a `Handle` part. `Humanoid:AddAccessory` and
`scene::EquipAccessory` match one uniquely named `Attachment` under the handle
to the same name on the character's root or a direct limb, and carry the
handle by a `CharacterLimb` that follows that limb's bone. An ambiguous match
is refused, as is a replica write. `UpdateAccessoryAttachments` rebuilds the
carried offsets before `PoseCharacters`, script reparents included; a dead
reference releases the handle at its last pose.

## Humanoid tuning and output

`Humanoid` keeps Roblox names and holds tuning plus committed facts. Units are
this engine's metres and `workspace.Gravity` of 9.81, not studs. The Luau motor
reads tuning through `ctx.Humanoid`; nothing in C++ interprets it except
`MoveCharacter`'s geometric limits.

| Property | Default | Read by |
|---|---|---|
| `WalkSpeed` | 16 m/s | Motor |
| `SwimSpeed` | 0: half of `WalkSpeed` | Motor |
| `CanSwim` | true | `StepCharacters`: off, no water is told of |
| `JumpPower` | 7 m/s (the `JumpSpeed` field; a 2.5 m apex) | Motor; `ctx.Humanoid.JumpHeight` is derived from it |
| `AutoRotate` | true | Motor |
| `StepHeight` | 1.0 m | `MoveCharacter` |
| `MaxSlopeAngle` | 53.13 degrees (a normal with 0.6 up) | `MoveCharacter` walkable test |
| `GroundSnapDistance` | 0.5 m | `MoveCharacter` |
| `HipHeight` | 0 m (Roblox R6: the legs reach the ground), at most 100 | `MoveCharacter` hover |
| `PlatformStand` | false | `physics::StepPlatformStands` |
| `Health`, `MaxHealth` | 100 | State policy, `Players` |
| `MoveDirection` | read-only | committed intent direction |
| `Grounded`, `GroundNormal`, `ExternalVelocity` | read-only | committed by the step |
| `SimulationTier` | read-only | `"Full"`, `"Reduced"`, `"Coarse"` or `"Dormant"` |

`HipHeight` is how far above the ground the body stands. The built-in capsule
reaches from head to feet, so at 0 it stands on its feet and at 2 it hovers 2 m
up: grounded, walking, climbing the same steps and jumping as high. A rig with
motor joints (R15 and the like) has its authored `HipHeight`, the ground to the
bottom of the root, built into the capsule when it is bound
(`CapsuleHipHeight`); what is set after that raises or lowers it from there.
`MoveCharacter` sweeps the capsule and the gap under it as one longer capsule, so
a low wall the feet would meet still stops a hovering body, and a ceiling limits
the hover.

`PlatformStand` lets go of the body. The root becomes an ordinary dynamic body
under a `CharacterHold` of kind `Platform`: it falls, tumbles and takes
velocities, forces, joints and a script's `CFrame`, and no `Step` runs. The state
is `PlatformStanding`. Set false, the character gets up upright where it lies,
through the same search a ragdoll uses, and stays loose while there is no room.
Disabling the `PlatformStanding` state keeps the property from acting.

A client's script may set both on its own active character. The edit is kept in
`LocalMoveIntent`, read back at once, sent in every `MoveInput` until the server
has answered one that carried it, and applied to the predicted copy; the
replicated row is never written. On another character, or a replica's row, the
write is refused.

`GroundEntity` (the support the next step rides) is a committed field with no
script property. `BasePart:ApplyImpulse` on a character's root adds
`impulse / mass` to `ExternalVelocity` while it stands; each step decays it to a
tenth per second (`script::EXTERNAL_VELOCITY_DECAY`) and the motor adds what is
left. In the air the impulse goes to the root's velocity and `ExternalVelocity`
is zero. `SetLinearVelocity` on a standing root puts what the walk does not
supply there too.

Tools stay on `Tool`, `Backpack` and the grip path. Animations load through
`Animator:LoadAnimation`.

`Humanoid:ChangeState(name)` and `SetStateEnabled(name, enabled)` write
requests and flags that the `States` module reads; they do not commit state
themselves. States are names (`"Running"`).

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
   of the first solid hit, measured along the motion, and at least 5 mm off its
   face. Normals are measured
   again from the capsule's core segment, which stays a radius inside.
4. A steep face met while grounded and not rising, or any contact that stops
   the capsule dead (a rounded base on a ledge's edge): try up by
   `StepHeight` (headroom), forward, then drop the base sphere. Accept when
   the landing is walkable, higher than the start, and its contact no higher
   than `StepHeight` above the old feet; a probe dropped just inside a
   ledge's edge reads the face the rounded base rests on. Otherwise slide
   along a steep face level.
5. Slide: take the part out of the remainder that drives into any steep face
   met so far and repeat, at most five slides. In the air the level push into
   a steep face goes first, so a face too steep to climb never lifts the body.
   Walking up a walkable slope keeps its pace; walkable ground only removes a
   fall from the velocity.
6. Not rising: sweep the base sphere down a skin plus `GroundSnapDistance`
   (a skin when the move started airborne) and settle 5 mm above walkable
   ground, measuring the last gap exactly so a resting capsule does not move.
   Rising never snaps, so a jump leaves the ground.
7. No walkable ground: drop the capsule three skins along the steep faces under
   it. `GroundNormal` is the face it slides down. When the way down that is left
   is no steeper than `MaxSlopeAngle`, or there is none, as in a ditch, the
   faces hold the body and it is `Grounded`, so it can walk along and jump.

In the air `Motor` lets the body speed up down that face, steers it across, and
drops the part of the walk that goes up it.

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
  unacknowledged inputs snap to the authority instead. Nothing is replayed when
  the acknowledged rows are, to within the wire's rounding, what the copy was
  before those inputs, and no collider near it changed since
  (`LocalPlayerPrediction::Trail`, `Confirmed`).
- After the newest predicted `Step` (never per replayed input) the client
  runs `Animate` on the predicted state (`script::AnimatePredictedCharacter`),
  which drives tracks the client loaded itself; see
  [animation.md](animation.md#prediction).
- The visible root is the predicted root plus a decaying visual correction.
- A portal or wormhole crossing keeps its replay clock: inputs replayed in
  this world use `Step` through the adopted world's own binding; replays in
  another world's coordinates carry the pose on at its velocity. With no
  controller bound, a replayed input falls as the authority does.

A platform standing character is predicted too: `script::PredictCharacter` moves
the copy with `physics::StepPlatformBody`, the solver's step of that one body in
the replica's world. A seated or limp character, and a platform standing one that
is joined to another moving part, goes where the server says. A platform standing
body is never claimed for client simulation, so a server script's push counts.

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
`CharacterStateEvents` resource (the last two steps); after the barrier each
script runtime reads it with a cursor and fires `Humanoid.StateChanged(old,
new)`, then `Jumping(false)`, `FreeFalling(false)` or `PlatformStanding(false)`
when leaving those states, `Died()` entering `Dead`, the same three with `true`
entering them, and `Running(speed)` entering `Running` (or `Running(0)` entering `Idle`
from it), in Luau and JavaScript alike. `Humanoid:GetState()` returns the
name as a string. `ChangeState`, `SetStateEnabled` and `GetStateEnabled` take an
`Enum.HumanoidStateType` or a name. `ChangeState` to `PlatformStanding` sets
`PlatformStand`, and to any other enabled state clears it; those two are what a
client may ask for on its own character.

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
`character.step`), `character.animate.microseconds` (the same for
`character.animate`) and `character.step.staleness_ticks` (the most ticks any step
that tick covered), and the counter `character.tier.promotions`.
`CharacterService:GetStatistics()` returns the gauges to a script, for display
only.

Studio shows tiers in three places (`mono.studio/src/SimulationInspection.hpp`):
View > Character Tiers labels each character's root part with its tier,
reason and interval in the tier's colour; the Properties panel's Simulation
section on a selected `Humanoid`, character model or part inside one lists
tier, reason, interval, last step, importance, promotion and the
`character.step` gauges; and the Statistics panel counts characters per tier.
A Play replica has no rows, so Studio reads them from its authority world by
the same entity id.

A per-world tier budget, a promotion budget per tick and waking on contact
are [later](#later).

## Save, replication and authority

| Data | Save | Replicate | Writer |
|---|---|---|---|
| `Humanoid` tuning, health | yes | yes | authority scripts |
| `CharacterIntent` | snapshot | no (input message) | lease holder through the engine |
| `Transform`, `Motion`, ground facts | snapshot | yes | commit after `Step` |
| `CharacterState` (name, previous, elapsed, revision) | snapshot | yes | `States` via `ctx:SetState` |
| State requests, disabled set | snapshot | yes (the predicting policy reads them) | authority scripts |
| `PlayerCharacters` roster and possession | runtime snapshot | yes | `Players` transactions |
| `CharacterOutfit` preset name | yes | yes | `MakeCharacter` |
| `CharacterFidelity` | snapshot | no | `character.tier` |
| `CharacterFidelitySettings` | snapshot | yes | `CharacterService:SetFidelitySettings` |
| Prediction buffer | no | no | local client |

Character replication carries no player owner. `Players` replicates rosters
separately, so AI-only worlds omit `Players` and keep the full stack.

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

  Remeasured 2026-12-18 on `release-tests` with the machine shared (paired
  `just bench --a` runs for each change), the same bench before and after
  four changes:

  | Tiers | Whole tick | `character.step` | `character.animate` |
  |---|---|---|---|
  | off, before | 14.0 ms | 7.3 ms | not measured |
  | off, after | 4.9 to 5.3 ms | 1.7 to 1.8 ms | 1.8 to 2.0 ms |
  | on, before | 6.9 to 7.1 ms | 3.2 ms | not measured |
  | on, after | 2.7 to 3.0 ms | 0.8 ms | 0.7 to 0.9 ms |

  Kept:
  - `MoveCharacter` skips the ledge-edge probe when the contact normal is
    within 1e-6 of upright: every ground contact of a crowd on flat ground.
    Step 32 % lower.
  - A base-sphere sweep straight down onto a box whose face looks exactly up,
    with the base over the face's inside, is answered in closed form, and so
    is its normal. Through GJK it was three distance searches against a
    200 m floor box per move. Step another 50 % lower. A floor tilted by a
    hair still goes through GJK, and a test checks the two agree.
  - `AnimationGraph`: each runtime keeps its last 2D blend sample and the
    weights it gave, a point's band weight stops at zero, and each state's
    leaving transitions are listed at compile time. `character.animate` 22 %
    lower here, where every walker turns every tick; more in the demo, where
    steering changes a sixth of the crowd per tick.
  - `render::EvaluateAnimations` asks player ownership in one ancestor walk:
    `evaluate-animations` 56 to 59 down to 48 to 51 ms a second in
    `CrowdStress`, three interleaved runs of each binary.

  Refused: a separating-plane test before the level travel sweep and the
  depenetration search, which measured 0.5 % fewer instructions, because the
  move's envelope already skips those shapes.

  In `CrowdStress` (release, headless, 1280x720, 120 fps cap) the demo went
  from 71 to the 120 fps cap with other agents' work in the same run; per
  second of wall time, `input` (the phase holding `character.step` and
  `character.animate`) went from 269 to about 110 ms, `character.step` from
  154 to about 47 ms, and `ctx:Move` from 101 to about 17 ms. Left:
  `character.pose` (about 60 ms a second, every rendered frame: each limb
  multiplies its whole bone chain, which the other limbs of its character
  share), `evaluate-animations` (about 50 ms, every rendered frame: two
  descendant walks per animator) and the `Animate` Luau itself (about 45 ms),
  which compiles at level 1.

  Second pass, 2026-12-18, timed in process: a `test_client` session loads
  `CrowdStress.luau` (300 characters) on `release-tests`, ticks 120 times, then
  calls each pass repeatedly; best of seven rounds, three interleaved runs of
  each binary, machine shared.

  | Pass | Before | After |
  |---|---|---|
  | `render::EvaluateAnimations` | 214 to 229 us | 172 to 182 us |
  | `scene::PoseCharacters` | 399 to 406 us | 330 to 354 us |

  Kept:
  - Evaluation keeps each animator's tracks and its rig's bones in
    `AnimationCatalogue::Members` while the store's identity, layout revision
    and parent column version repeat, instead of two descendant walks per
    animator per frame. Values are still read every frame. With the parent
    column escaped it walks as before.
  - The player-owned check walks up from the animator once and walks the rig
    or the cadence owner again only when that walk did not pass it; the
    character's own cadence names the model as owner, so it was three walks of
    one chain.
  - Each worker posing limbs keeps the bones of the character it is on, each
    with its `Rest * Transform` and parent, so a character's limbs share the
    products. The multiplication order is unchanged and a test checks every
    limb against `CharacterLimbFrame` to the bit.

  Refused: composing each bone's world frame once from the root down, which
  would cut the limb pass further but associates the products differently,
  so limbs would move by float rounding against `CharacterLimbFrame`.

  Found in `StreamedTown.luau`: its `input` phase was 0.73 ms a frame because
  the client's placeholder camera wrote fixed local coordinates 3,700 m out,
  past the 2,048 m rebase distance, so `scene.world-origin` shifted the whole
  world every tick and the origin ran away. The camera now orbits the world's
  zero: `input` 84 down to 18 ms a second, `scene.world-origin` 67 down to
  0.2 ms a second (release, headless, 8 s, one run each).

  Left in `CrowdStress`: `CFrame` products in the limb pass (its largest
  share), component lookups across both passes, and
  `UpdateAccessoryAttachments`, which rebinds every accessory every frame.
- **Joint chains.** Long joint and weld chains against the 4,096 joint cap
  (`JointChainStress.luau`, `just joint-chain-stress`). The cap degrades, not
  faults: each scheduled tick physics counts `JointInstance`, `WeldConstraint`
  and `Constraint` rows, solves the 4,096 lowest entity ids and leaves the rest
  out as if disabled (`scene::JointAdmission`). Older joints keep solving,
  removing joints admits the next ones on the next tick, a warning names the
  inactive count each time it changes, the `physics.joints` hook record
  holds it, and the read-only `Active` property on every joint class reports
  it to Luau and JavaScript. Creation is not refused, so a saved place past
  the cap still loads. Studio's Statistics panel shows the joint count
  against the cap and the inactive count (warning coloured over the cap), the
  Explorer marks each joint left out as `inactive`, and the Properties
  panel's Simulation section on such a joint says why.

Both run headless and as visible demos; the examples suite loads a 64
character crowd and checks it walks, wears the skinned body and fills every
tier, and loads the joint-chain scene under physics.

## Tests

Suites: `engine.scene.characters` (factory, tree, outfits, intent, leases,
roster, state row, save), `engine.physics.movecharacter` (`MoveCharacter`),
`engine.scripthost.characterservice` (`CharacterService` and the roster in
Luau and JavaScript), `engine.game.charactercontroller` (the binding),
`server.replication` (intent, revision, authority, state, outfit) and
`client.scene.tick` (prediction replay, camera follow on swap).

## Later

- **Intent actions.** Bounded named action requests on `CharacterIntent` (id,
  name, source tick, driver token, lease generation), answered with
  `Accepted`, `Refused`, `Running`, `Completed`, `Cancelled` or `Failed`;
  acknowledgements for unknown ids or old lease generations discarded. An
  optional `Look` aim direction.
- **Shared control.** An explicit mixer that resolves several drivers into one
  intent before the tick.
- **Outfit editing.** `CharacterService:ApplyOutfit` as an authority
  transaction (validate every reference, then change parts at one barrier),
  `RegisterOutfitPreset`, classic shirt, pants, t-shirt and face textures, body
  scale, an accessory list on the outfit, and a `StarterCharacter` model under
  `StarterPlayer` overriding the preset.
- **Humanoid compatibility.** A checked-in manifest classifying every Roblox
  `Humanoid` member, `Humanoid:LoadAnimation` and `FloorMaterial`.
- **Tier budgets.** A per-world tier budget, a promotion budget per tick and
  waking on contact.
- **Profiling.** A release profile reporting `Step` time per tier, `ctx:Move`
  calls and slides, replay inputs per correction, refused intents and
  allocations per tick.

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

Built in v0.27.0, as "Character ragdolls" in the
[physics plan](../physics-expansion.md#character-ragdolls) says. The whole rig
goes limp rather than a masked part of it: a bone with no limb keeps what the
animator last gave it. The character is held through `CharacterHold`, the same
hold a seat uses, and the limbs are written back to the bones by
`scene::PoseRagdolls` on each viewer. A player's character starts its fall from
the pose its own client last reported.

### Swim and seat

Climbing is built: a `Climbable` hit from `MoveCharacter` lets the motor rise
and the `Climbing` state follow. Swim and seat each become a motor path in
`CharacterController.Motor` plus a state, with an engine query where needed
(water volume lookup, seat attachment) returning facts into `ctx`; policy
stays in Luau.

Seat is built in v0.27.0, not as a motor path: a `Seat` holds its occupant
through `CharacterHold`, the capsule rides where the seat is, and the occupant's
walking intent becomes the vehicle's (`scene::DriveTowards`). Jump leaves, beside
the vehicle where there is room. `Animate.luau` plays the sit pose for the
`Seated` state.

Swim is built in v0.28.0: `ctx.Water` tells of the water of the tick, `Motor.swim`
moves the body and `States` enters `Swimming`. See [WATER.md](../../../engine/WATER.md#swimming).

### Authored state graphs

A `CharacterStateBlueprint` saved asset (stable state names, exclusive and
parallel regions, ordered transitions with priority, residence, cooldown and
guards over committed facts) edited in Studio through `ang` and compiled to a
bounded table that the `States` module interprets. The engine does not link
`angview` or ImGui; Studio adapts its graph to a device-free document at save.
Same-tick dataflow cycles fail compilation; cross-tick state cycles are legal.
Unknown node types stay in the document and fail compilation with a named
diagnostic. Editor layout never affects the compiled hash.
