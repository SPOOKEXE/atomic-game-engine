# Character animation

Rig and bones, track playback, markers, masks, additive layers, sync groups,
the Luau `AnimationGraph` library, the default `Animate` controller, and
animation LOD. The engine plays tracks; Luau decides which tracks play and how
strongly. Character rows and movement are in [runtime.md](runtime.md); the
module tree is in [player-scripts.md](player-scripts.md).

## Rules

1. One playback path: `Animator` plus persistent `AnimationTrack` rows. No
   second clip player, no graph-owned tracks.
2. Track time, fades, markers and sync advance on the authority's fixed tick
   (`animation.clock`). Pose sampling, blending, masks, bones and skinning are
   presentation and may be throttled; they never change gameplay.
3. Gameplay state and animation state stay separate. Animation reads committed
   `CharacterState`; it may only enqueue a state request for the next tick.
4. Tracks are created once and reused. Steady characters create no tracks and
   allocate nothing.
5. Every saved fact is a row: tracks, clips, markers, masks. Compiled masks,
   sampled poses and resolved bone frames are local caches.

## Existing foundation

| Piece | Today | Change |
|---|---|---|
| `Animator` | `Rig`, `RootMotion`, `RootMotionWeight`, `EvaluationThrottled` | Gains sync group table and marker queue |
| `AnimationTrack` | `Clip`, `TimePosition`, `Speed`, `Weight`, `WeightTarget`, `FadeTime`, `Priority`, `Looped`, `Playing` | Gains `Mask`, `Blend` (override or additive), `AdditiveReference`, `SyncGroup`, `Generation`, `LoopIndex` |
| `Animation`, `AnimationClip`, `AnimationBuffer` | Clip references, published clips, procedural clips | `AnimationBuffer` gains markers, curves, source rig, additive reference |
| `Skeleton`, `Bone` | Inspectable rig and pose | R6 default bone tree; rest pose saved |
| `render::EvaluateAnimations` | Samples and blends visible poses | Consumes masks, additive and sync; sampling extracted to a shared module before root motion |
| `CharacterLimb` | Rigid limbs off the root | Replaced by `PoseBinding` |

`Skeleton`, `Bone`, `AnimationClip`, `Animator` and `AnimationTrack` register
before `ecs::Components::Seal()`. Deferred registration works in an isolated
test and rejects a saved character once a host has sealed its registry.
`Animator` and `AnimationTrack` stay general: a door can animate without being a
character.

## Bones and pose binding

The default R6 rig (tree in [runtime.md](runtime.md#default-r6-tree)) has
`Root`, `Torso`, `Head`, `LeftShoulder`, `RightShoulder`, `LeftHip`,
`RightHip` under the root part's `Skeleton`. Clips name these joints.

`PoseBinding` replaces `CharacterLimb`: a target entity (root `Transform`,
`Bone` or `Attachment`) and a local offset. One pre-render pass resolves the
target frame and places the bound part. It serves rigid R6 limbs, tool handles
on the hand attachment, and (later) accessory handles. The old root-offset path
stays only as a load migration and is deleted once content is converted.

`PoseBuffer` is transient per-sample scratch: skeleton-local transforms plus
validity bits in skeleton order. Sampling, blending, procedural controls, IK
and skinning share it. It is never an instance, never saved, never replicated,
and no track points at one.

`BoneController` (on the `Skeleton` root) applies child `BoneControl` rows after
blending and before bone resolution: target `Bone`, mode (additive or
override), local frame, weight, priority, enabled. Look, aim, recoil and
scripted offsets use these rows. The default R6 character has none active.

## Tracks

Luau and JavaScript expose the same surface.

```lua
local track = animator:LoadAnimation(animation)   -- reuses an existing track for the same Animation
track:Play(fadeTime, weight, speed)
track:Stop(fadeTime)
track:AdjustWeight(weight, fadeTime)
track:AdjustSpeed(speed)
track.TimePosition, track.Looped, track.Priority
track.Mask = "UpperBody"                           -- mask name on the rig, or nil for whole body
track.Blend = Enum.AnimationBlend.Additive
track.AdditiveReference = 0                        -- time in the clip used as the reference pose
track.SyncGroup = "Locomotion"
track:GetMarkerReachedSignal("Footstep"):Connect(function(param) end)
track.KeyframeReached, track.DidLoop, track.Stopped, track.Ended
animator:GetPlayingAnimationTracks()
```

Priority order is `Core < Idle < Movement < Action < Action2 < Action3 <
Action4`. Within a priority, weights normalise; a higher priority overrides a
lower one per bone in proportion to its weight. Interrupting a fade starts the
new fade from the current composite weight, not the previous endpoint.

### Markers

Markers and typed curves live in `AnimationBuffer`. `animation.clock`
traverses each playing track over the tick:

- forward, reverse, looping and multi-loop steps each define exactly which
  occurrences were crossed
- each crossed occurrence fires once, tagged with track generation and loop
  index; a marker at the loop boundary fires once per loop
- seeking (`TimePosition =`) is silent unless the seek opts into emission
- markers on tracks with weight zero still fire unless the track sets
  `MarkersRequireWeight`

Occurrences go to a bounded queue on the `Animator`. After the mutation barrier
the script layer drains it into `GetMarkerReachedSignal` and `KeyframeReached`.
Gameplay never receives a callback from inside the sampler. Because the clock
is authoritative, hit windows and footsteps are available headlessly and agree
with replay.

### Masks

A mask is a named bone set declared on the rig (`Skeleton` child `BoneMask`
rows: name, bones, optional per-bone weights). R6 ships `UpperBody` (Torso and
above, both shoulders), `LowerBody` (both hips) and `Head`. Masks validate when
assigned: an unknown name or an empty set is refused with a named error rather
than silently covering the whole rig. Compiled masks are cached by rig revision.

### Additive layers

An additive track samples `pose(t) - pose(AdditiveReference)` per bone and adds
it after override layers of equal or lower priority, scaled by weight and mask.
Aim offsets and recoil are additive tracks. The reference is a clip time or a
separate clip; reference poses compile once per clip revision.

### Sync groups

Tracks with the same `SyncGroup` on one `Animator` share a normalised phase.
The leader is the playing track with the highest weight (ties by stable track
id); followers set their phase from the leader's each tick without rewriting
their clips. Changing leader keeps phase continuous. Walk and run therefore
blend with feet aligned, and markers on followers fire at their phase-matched
times.

### Root motion

`Animator.RootMotion` exists. Before it moves an authoritative character, the
sampler moves out of render into a shared engine animation module (linking
`assets` and `scene`), the authority samples root displacement at the fixed
tick, and the displacement reaches `ctx` as `ctx.RootMotion` so the motor can
pass it through `ctx:Move`. A render-only pose never moves the root. Root
motion is off on the default R6 character.

## `AnimationBuffer` authoring

Scriptable in Luau and JavaScript: clear a draft, declare duration and source
rig, set or remove a joint channel, append or replace keys, set curves and
markers, validate, bake. Bulk channel input uses the engine buffer type. Edits
build a private draft and atomically replace the component with a new revision
after validation; a playing track sees either the old or new complete clip.
Limits cover duration, joints, channels, keys, markers, curve samples and bytes.
Times and transforms must be finite; keys sort with a stable same-time rule;
bad joint names return a named error without touching the active revision.

Markers, curves, source rig and additive reference need a versioned extension
of the AAN format. The reader accepts the current version with empty defaults,
the writer emits only the new version, and unknown sections follow an explicit
section policy. Save, CDN, procedural and imported clips pass one validator.

## `AnimationGraph` library

A Luau module (`PlayerModule.AnimationGraph`) that turns parameters into track
weights, speeds and sync groups. It owns no playback: every node ends in
`LoadAnimation`, `AdjustWeight` and `AdjustSpeed` on persistent tracks.

```lua
local AnimationGraph = require(PlayerModule.AnimationGraph)
local Anims = PlayerModule.Animations

local graph = AnimationGraph.new(animator, {
    Locomotion = AnimationGraph.StateMachine {
        Idle  = AnimationGraph.Clip(Anims.Idle, { Looped = true }),
        Move  = AnimationGraph.BlendSpace1D("Speed", {
            { 0,  Anims.Idle },
            { 8,  Anims.Walk, { Speed = "Speed", Reference = 8 } },
            { 16, Anims.Run,  { Speed = "Speed", Reference = 16 } },
        }, { SyncGroup = "Locomotion" }),
        Jump  = AnimationGraph.Clip(Anims.Jump),
        Fall  = AnimationGraph.Clip(Anims.Fall, { Looped = true }),
        Land  = AnimationGraph.Clip(Anims.Land),
        transitions = {
            { from = "*",    to = "Fall", when = function(p) return p.State == "Freefall" end, fade = 0.2 },
            { from = "Fall", to = "Land", when = function(p) return p.State == "Landed" end,   fade = 0.1 },
            -- ...
        },
    },
    UpperBody = AnimationGraph.Layer {
        Mask = "UpperBody", Priority = Enum.AnimationPriority.Action,
        Node = AnimationGraph.Slot("Action"),   -- game scripts play actions here
    },
    Aim = AnimationGraph.Additive(Anims.AimOffset, { Weight = "AimWeight" }),
})

graph:Set("Speed", 12)
graph:Set("State", "Running")
graph:Update(dt)      -- applies weights, speeds and sync to tracks
```

| Node | Output |
|---|---|
| `Clip(animation, opts)` | One track: loop, rate, speed parameter with reference speed |
| `BlendSpace1D(param, points, opts)` | Weights between neighbouring clips by a scalar |
| `BlendSpace2D(paramX, paramY, points, opts)` | Barycentric weights over a triangulated point set (strafe sets) |
| `StateMachine(states)` | One active child with timed crossfades; transitions are ordered, first match wins, `"*"` matches any source |
| `Layer{ Mask, Priority, Node }` | Child output restricted to a mask at a priority |
| `Additive(animation, opts)` | Additive track with weight parameter |
| `Slot(name)` | A named place game scripts play one-shot actions into via `graph:PlayAction(name, animation, fade)` |
| `Select(param, children)` | Pick a child by a stable-name parameter (weapon type, mood) |

Behaviour:

- Parameters are a plain table owned by the graph; `Animate` sets them from
  `ctx` each call. There is no second engine parameter table.
- A blend with total weight zero uses its declared fallback child; construction
  errors without one.
- Interrupted transitions start from the current composite weights.
- Tracks are keyed by node identity and loaded once; `Update` only adjusts
  weights and speeds, so steady state does nothing.
- `graph:Describe()` returns active states, weights and parameters for
  inspection; Studio shows it in the character inspector.
- Graph state (active state, transition progress) is per character and lives in
  the per-character table the engine hands `Animate`. The graph definition is
  shared.
- Marker-driven gameplay (footsteps, hit windows) connects to track signals,
  which fire from the authoritative clock regardless of graph tier.

Games build their own graphs with the same library, for NPCs with
`AnimationController` and no `Humanoid`, or for doors and props.

## Default controllers

`CharacterController.Animate` (see [player-scripts.md](player-scripts.md#animate))
uses one graph per character:

| `CharacterState` | Graph state | Clip |
|---|---|---|
| `Idle` | `Idle` | `Animations.Idle` (looped, with a rare `Idle2` variant on a seeded timer) |
| `Running` | `Move` | blend of `Walk` and `Run` by horizontal speed, speed-matched, sync group `Locomotion` |
| `Jumping` | `Jump` | `Jump` |
| `Freefall` | `Fall` | `Fall` (looped) |
| `Landed` | `Land` | `Land`, then back to `Idle` or `Move` |
| `Climbing` | `Climb` | `Climb`, speed from vertical velocity (when climbing exists) |
| `Seated` | `Sit` | `Sit` |
| `Dead` | none | stop locomotion tracks; a death clip if present |

Plus an `UpperBody` layer with a `Tool` slot (holding pose when a tool is
equipped) and an `Action` slot, and an `Emote` slot that `Humanoid:PlayEmote`
uses. `PlayerModule.Animations` holds R6 `Animation` instances pointing at
built-in clips embedded in the engine; games swap the `AnimationId`s or the
instances. A world with no `Animations` folder plays nothing and reports it.

Because `Animate` runs on the authority, tracks replicate and clients only
sample. A predicting client does not run `Animate`; its local character shows
the replicated tracks over the predicted root.

## Animation LOD

Tier comes from `CharacterFidelity` ([runtime.md](runtime.md#simulation-lod)).

| Tier | `Animate` | Clock and markers | Presentation |
|---|---|---|---|
| `Full` | every tick | every tick | sample every frame, all layers, procedural controls |
| `Reduced` | every 2nd tick | every tick | sample at half rate, skip additive layers under a weight threshold |
| `Coarse` | every 4th tick, base locomotion only | every tick | sample at 10 Hz or when visible, no procedural controls |
| `Dormant` | no | paused, no markers | culled |

Independently of tier, presentation throttles by screen size and visibility
(`Animator.EvaluationThrottled`). When sampling resumes it samples the current
time once; it never replays skipped frames. Throttling never delays track time,
markers, sync or root motion. Bones outside the view frustum skip skinning
palette upload.

## Migration

1. Register rig and animation rows before seal; build the R6 bone tree.
2. Add `PoseBinding`; migrate limbs and tool grips; delete live `CharacterLimb`
   use.
3. Add markers, curves and the AAN version; marker traversal and the queue.
4. Add masks, additive blending and sync groups to tracks and the sampler.
5. Ship `AnimationGraph` and the default `Animate` with built-in R6 clips.
6. Add animation tiers.
7. Extract shared sampling before enabling authoritative root motion.

## Phases and gates

| Phase | Gate |
|---|---|
| Bones and binding | Tool grips follow animated attachments; invalid targets fail safely; the root stays the only simulated body |
| Track features | A headless state sequence produces expected track reuse, weights, fades, speeds, marker occurrences (loop boundary, reverse, seek), masked blends and bone transforms, identical in Luau and JavaScript |
| Graphs and defaults | Run and strafe while reloading (upper-body action over locomotion), interrupted by a stun; footsteps and reload markers stay correct across blends and reconciliation; zero-weight fallback and interrupted crossfade tested |
| LOD | Throttled characters fire markers at the same ticks as full ones; promotion does not replay frames |
| Root motion | Server, client and replay produce the same root displacement for one clip, including collision and portals |

## Tests and profiling

Suites: `engine.scene.animation` (tracks, markers, masks, sync, buffer
authoring), `engine.render.animation` (sampling, additive, palettes), Luau
suites for `AnimationGraph` (blend weights, transitions, fallback, slot
actions, track reuse). Error cases: invalid mask, empty mask, unknown marker
name, clip with bad joint names, sync group with mismatched loop flags.

Profile: tracks sampled per frame and per tier, `Animate` time per character,
graph updates that changed no weight (should be all of them in steady state),
marker events, throttled samples, palette uploads, allocations per tick.

## Later

### Procedural animation and baking

Procedural nodes read parameters and write a `PoseBuffer`; randomised nodes need
an explicit saved seed; every node is bounded and evaluation does not allocate.
`AnimationRecorder` bakes: evaluate at a declared rate, capture local transforms
and curves, keep markers and root-motion policy, simplify keys against declared
tolerances, write a validated `AnimationBuffer`. Baking is an authoring job and
may parallelise over bones or ranges with fixed merge order. Playback never
bakes implicitly.

### Retargeting

`RigRetargetProfile` maps stable semantic joint names to `Bone`s with
reference-pose corrections and optional rotation limits. R6 ships a six-joint
profile; R15 and imported rigs bring their own. Clips name their source rig;
the profile adapts to a different target. Compiled per clip, source profile
revision and target profile revision. Proof: one locomotion set on two
differently proportioned rigs, a hand on a weapon grip, feet on stairs (two-bone
IK as `BoneControl`s).

### Tracked character poses

Characters consume copied semantic pose targets; the
[input plan](../input-system.md#xr-and-tracked-source-seam) owns device samples
and the [VR plan](../vr-system.md) owns providers and calibration. Characters
never hold a hardware handle or need a `Player`.

- `TrackingRigProfile` (versioned asset) references a `RigRetargetProfile` and
  declares per-slot channels, target chain, limits, priority and loss and
  recovery times. Missing optional bones disable an entry; missing required
  bones reject the profile and keep the last valid revision.
- `TrackingBinding` (character-owned) holds profile, target stream, enabled,
  weight and read-only per-slot availability.
- Targets carry slot name, tick, sequence, origin generation and profile
  revision; position and orientation validity are independent; nothing invents
  missing confidence or orientation.
- Solving starts from the blended `PoseBuffer`: direct orientation controls,
  bounded two-bone IK with pole, limits and singularity fallback, then
  `PoseBinding` and skinning. Competing sources use an explicit selection policy,
  never averaging.
- Loss fades only affected constraints after a grace period. Recenter, source
  change and rig replacement invalidate targets.
- Tracking never moves the capsule. Gameplay use of tracked hands needs a
  fixed-tick authority solve validated through the driver lease.
- Networking sends bounded semantic targets only, never hardware identity or
  calibration.

A Luau-defined virtual hand from the
[script input surface](../input-system.md#luau-defined-virtual-controllers)
drives the same path, so tests need no headset.

### Node-graph authoring

Studio edits `AnimationGraph` definitions and state lists as `ang` node graphs,
saved as a device-free document under `mono.engine` and compiled to the same
Luau tables the library takes. Node type ids are stable strings, ports are
typed, counts are bounded, compile happens on edit, never in the tick, and
results cache by content and clip, rig and mask revisions. Unknown nodes stay in
the document and fail compilation by name; editor layout never affects the
hash. Same-sample dataflow cycles fail; state cycles across ticks are legal.
Motion matching, facial rigs and full cloth may later add nodes; none replaces
the track path.
