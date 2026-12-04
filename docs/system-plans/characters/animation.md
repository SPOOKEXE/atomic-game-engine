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
| `Skeleton`, `Bone` | Inspectable rig and pose | R6 default bone tree on every `MakeCharacter` root (done) |
| `render::EvaluateAnimations` | Samples and blends visible poses | Consumes masks, additive and sync; sampling extracted to a shared module before root motion |
| `CharacterLimb` | Rigid limbs off the root | Gains `Bone`: limbs, tool handles and accessories follow a bone (done) |

`Skeleton`, `Bone`, `AnimationClip`, `Animator` and `AnimationTrack` register
before `ecs::Components::Seal()`. Deferred registration works in an isolated
test and rejects a saved character once a host has sealed its registry.
`Animator` and `AnimationTrack` stay general: a door can animate without being a
character.

## Bones and pose binding

`MakeCharacter` gives the invisible root part a `Skeleton` (`Rig = "R6"`,
`JointCount = 7`) and the bone tree `Root > Torso > Head, LeftShoulder,
RightShoulder, LeftHip, RightHip`, in that palette order
(`scene::R6_BONE_NAMES`). Pivots, in the root's frame: torso centre (0, 0.5),
neck (0, 1.5), shoulders (+-1, 1), hips (+-0.5, -0.5). An `Animator` under the
`Humanoid` names the root as its `Rig`. Clips key joints by these palette
slots.

`CharacterLimb` carries an optional `Bone`. `scene::CharacterLimbFrame` is the
one reading of the row: `Rest * Transform` up the bone chain, times `Offset`;
without a bone it is `Offset` in the root's frame. `PoseCharacters`, the
portal snap in interpolation and the client's drawn and predicted frames all
call it, so the six limbs, held tool handles and accessories follow their bone.
Each arm carries a grip attachment at the hand (`RightGripAttachment`,
`LeftGripAttachment`); `ToolGrip` is the right arm's row times its grip, so a
held handle follows the arm bone. The root stays the only simulated body.

Bones are read as their rows hold them. A client samples tracks into
`Bone::Transform` (`evaluate-animations`, then `scene.ik`) and poses limbs
after both; a server never samples, so it poses the rest pose and never needs
a sampled frame. A separate `PoseBinding` row was not needed: the limb row
already names its root, and one optional bone made it the binding.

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
local track = animator:LoadAnimation(animation)    -- a new track on every call; callers keep and reuse it
track:Play(fadeTime, weight, speed)
track:Stop(fadeTime)
track:AdjustWeight(weight, fadeTime)
track:AdjustSpeed(speed)
track:SetMask({ "Torso", "Head" }, includeDescendants)   -- bone names under the rig; nil for the whole body
track:GetMask()
track.BlendMode = Enum.AnimationBlendMode.Additive  -- change from the clip's first keyframe
track.SyncGroup = "Locomotion"
track:GetMarkerReachedSignal("Footstep"):Connect(function(name) end)
track.DidLoop, track.Stopped
track.TimePosition, track.Looped, track.Priority, track.Speed, track.Length
```

Priority order is `Core < Idle < Movement < Action < Override`. Within a priority, weights normalise; a higher priority overrides a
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

A mask is a list of bone names set on a track with `SetMask`, optionally
including each bone's descendants. Masks validate when assigned: an unknown
bone name is refused with a named error rather than silently covering the
whole rig. Compiled masks are cached by rig revision. The default `Animate`
uses `{ "Torso", "Head", "LeftShoulder", "RightShoulder" }` for its upper-body
layer (`Animate.UpperBody`) and no mask for its full-body layer; named rig
masks are not built.

### Additive layers

An additive track samples `pose(t) - pose(AdditiveReference)` per bone and adds
it after override layers of equal or lower priority, scaled by weight and mask.
Aim offsets and recoil are additive tracks. The reference is a clip time or a
separate clip; reference poses compile once per clip revision.

### Sync groups

Tracks with the same `SyncGroup` on one `Animator` share a normalised phase.
The leader is the playing track with the highest weight (ties by stable track
id); each tick a follower is placed at the leader's phase silently and then
travels the leader's step in its own clip, so it reports only the occurrences
the group's phase crossed, at their matched times. Joining a group, a phase
correction and a change of leader report nothing. Walk and run therefore blend
with feet aligned.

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

A strict Luau module (`PlayerModule.AnimationGraph`) that turns parameters into
track weights, speeds and sync groups. It owns no playback: every clip binding
ends in one `LoadAnimation` and then `Play`, `Stop`, `AdjustWeight` and
`AdjustSpeed` on that persistent track. The module's header is its reference.

```lua
local G = require(PlayerModule.AnimationGraph)
local plan = G.Compile(G.Output({
    G.StateMachine({
        Initial = "Idle",
        States = {
            Idle = G.Clip("Idle", { Looped = true }),
            Move = G.BlendSpace2D("MoveX", "MoveZ", {
                { X = 0, Y = 6,  Node = G.Clip("Walk", { Looped = true, SpeedParameter = "Speed", ReferenceSpeed = 8 }) },
                { X = 0, Y = 14, Node = G.Clip("Run",  { Looped = true, SpeedParameter = "Speed", ReferenceSpeed = 16 }) },
                { X = 6, Y = 0,  Node = G.Clip("StrafeRight", { Looped = true, SpeedParameter = "Speed", ReferenceSpeed = 8 }) },
            }, { SyncGroup = "Locomotion" }),
            Fall = G.Clip("Fall", { Looped = true }),
        },
        Transitions = {
            { From = "*", To = "Fall", When = { Parameter = "State", Equals = "Freefall" }, Duration = 0.2 },
            { From = "*", To = "Move", When = { Parameter = "Speed", Above = 0.5 }, Duration = 0.2 },
        },
    }),
    G.Layer({ Child = G.Slot("Action"), Mask = { "Torso", "Head", "LeftShoulder", "RightShoulder" }, Priority = "Action" }),
}), clips)                                   -- once; clips: { [name]: Animation }

local runtime = G.New(plan, animator)        -- once per character: loads every track
G.Update(runtime, { Speed = 12, MoveX = 0, MoveZ = 12, State = "Running" }, dt)   -- per tick; returns the number of track calls
G.PlayAction(runtime, "Action", reload, { FadeTime = 0.1 })   -- also Looped, Speed, Weight, Cancel
G.StopAction(runtime, "Action", 0.1)
local connection = G.ConnectMarker(runtime, "Footstep", function(clip) end)   -- connection:Disconnect()
G.Describe(runtime)                          -- { States, Weights, Actions, Tracks }
```

| Node | Output |
|---|---|
| `Clip(name, options)` | One track: `Looped`, `Speed`, `SpeedParameter` with `ReferenceSpeed` (rate = parameter / reference, clamped), `SyncGroup`, `Priority` |
| `BlendSpace1D(param, points, options)` | Linear weights between the two points around the parameter, clamped at the ends, summing to 1; `SyncGroup` applies to every clip under it; optional `Fallback` |
| `BlendSpace2D(px, py, points, options)` | Points at `(X, Y)`; polar gradient-band weights (each point's influence falls off toward every other point by relative radius and by angle, one radian weighing as a doubling of speed), normalised to 1; outside the points the nearest directions hold. Distinct points only. `SyncGroup`, optional `Fallback` |
| `Select(param, cases, options)` | The case whose `Value` equals the parameter, else `options.Fallback` (required); `options.Duration` fades every weight change under it |
| `StateMachine{ Initial, States, Transitions }` | One active state; transitions are ordered, first match wins, `"*"` matches any source, at most one per machine per tick; `Duration` is the crossfade; `Interruptible = false` blocks other transitions until its duration passes |
| `Layer{ Child, Mask, MaskDescendants, Additive, Priority, Weight, WeightParameter }` | Child output on a bone mask at a priority, override or additive |
| `Slot(name)` | Where game code plays actions with `PlayAction`, on the enclosing layer's mask and priority; one action per slot, `Cancel` stops every other slot's action |
| `Empty()` | Nothing; every track under a state that becomes empty fades out |
| `Output(layers)` | The root: the first layer is the base; a `Tier` parameter of `"Coarse"` evaluates the base only |

Zero weight: a blend space whose parameter is missing or not finite, or whose
weights sum to zero, plays its `Fallback` when given and its first point
otherwise; a `Select` without `Fallback` does not compile. `Empty()` as a
fallback silences a blend on purpose.

Conditions are tables whose present fields must all hold: `Parameter` with
`Equals`, `NotEquals`, `Above` or `Below`; `AfterTime` (seconds in the source
state); `And` (more conditions); `Test` (a function of parameters and time in
state).

Behaviour:

- `Compile` validates clip names, states and point order, numbers every clip
  binding and freezes the plan. The plan is shared by every character.
- The per-character `Runtime` is a handful of arrays: tracks, last applied
  weight and speed, and each machine's current state, time in state and lock.
- Fades are the engine's: a transition sends `AdjustWeight(target, Duration)`
  (or `Play`/`Stop`) once, and the track clock interpolates from the current
  composite weight, so an interrupted crossfade starts where it is.
- Weight and speed changes below a small threshold are not sent; a steady
  character makes no calls.
- Marker-driven gameplay connects through `ConnectMarker`, which covers graph
  tracks and every action track, including ones loaded later. Markers fire from
  the authoritative clock regardless of graph tier. One occurrence is forwarded
  per sync group, from its heaviest playing track (ties to the lower binding);
  none from graph tracks while a playing full-body action sits in a slot above
  their priority; none from an action after it was stopped, replaced or
  cancelled, even while it fades out.

`graph:Describe()` in Studio's character inspector is not built.

Games build their own graphs with the same library, for NPCs with no
`Humanoid` or for doors and props.

## Default controllers

`CharacterController.Animate` (see [player-scripts.md](player-scripts.md#animate))
compiles one plan per world and keeps one runtime per character, in `ctx.Graph`
when the engine provides it and otherwise in a weak table keyed by animator.
Parameters: `State` (`ctx.State`), `Speed` (horizontal speed of
`ctx.Velocity`), `MoveX` and `MoveZ` (that velocity in the character's frame,
right and forward), `ClimbSpeed`, `VerticalSpeed`, `Grounded`, `Tier`. Facing
is `ctx.CFrame`, else `ctx.Intent.FacingDirection`, else the `Humanoid`'s
`RootPart`; a character facing away from its movement (shift lock, first
person) strafes or backpedals.

| `CharacterState` | Graph state | Clip |
|---|---|---|
| `Idle`, or `Running` below 0.5 studs/s | `Idle` | `Idle` (looped) |
| `Running` | `Move` | `BlendSpace2D` over `MoveX`, `MoveZ`: `Walk` (0, 6), `Run` (0, 14), `WalkBackward` (0, -6), `StrafeLeft` (-6, 0), `StrafeRight` (6, 0); speed-matched, sync group `Locomotion` |
| `Jumping` | `Jump` | `Jump` |
| `Freefall` | `Fall` | `Fall` (looped) |
| `Landed` | `Land` | `Land`, then `Move` or `Idle` |
| `Climbing` | `Climb` | `Climb`, rate from vertical speed |
| `Dead` | `Dead` | none; every track fades out |

Plus an `UpperBody` layer at `Action` priority holding the `Action` slot
(masked to `Animate.UpperBody`) and a `FullBody` layer at `Override` priority
holding the `FullBody` slot (no mask).

```lua
Animate.PlayAction(character, "Reload")                        -- upper body over locomotion
Animate.PlayAction(character, "Stun", { Slot = "FullBody" })   -- whole body; cancels other slots
Animate.StopAction(character, "Action", 0.1)
```

`PlayAction(character, clip, options)` takes a clip name (default clips and
`SetClip` overrides) or an `Animation`, and `Slot`, `FadeTime`, `Looped`,
`Speed`, `Weight`, `Cancel` (default true for `FullBody` only); it returns the
track, or nil before the character's first step. A stun-like override is a
`FullBody` action: it hides locomotion and its markers until it ends, and the
cancelled upper-body action never resumes or fires a later marker.
`Animate.SetGraph(node)` replaces the graph and `Animate.SetClip(name,
animation)` one clip for every character; either rebuilds each runtime once,
dropping its marker connections and actions. `Animate.GetRuntime(character)`
hands game code the runtime for `ConnectMarker` and `Describe`.

`PlayerModule.Animations` builds the clips procedurally in Luau on first use
(`Idle`, `Walk`, `Run`, `WalkBackward`, `StrafeLeft`, `StrafeRight`, `Jump`,
`Fall`, `Land`, `Climb`, and the action examples `Reload` (upper body, `Grab`
and `Release` markers) and `Stun` (full body); `Footstep` markers at a quarter
and three quarters of every locomotion and climb cycle and at the start of
`Land`) and keeps them in
`ReplicatedStorage.DefaultAnimations`, one `AnimationBuffer` per clip shared by
every character; a world that already holds that folder uses what is there.
`Animations.Set(name, animation)` swaps one. An `Idle2` variant, `Sit`, the
tool-holding pose and the `Emote` slot are not built.

Because `Animate` runs on the authority, tracks replicate and clients only
sample. A predicting client does not run `Animate`; its local character shows
the replicated tracks over the predicted root.

## Animation LOD

Tier comes from `CharacterFidelity` ([runtime.md](runtime.md#simulation-lod)).

| Tier | `Animate` (authority) | Clock and markers (authority) | Pose sampling (presentation) |
|---|---|---|---|
| `Full` | every tick | every tick | every frame |
| `Reduced` | on its step ticks (every 2nd), `DeltaTime` covering them | every tick | every 2nd tick |
| `Coarse` | every 4th tick; the graph evaluates its base layer only | every tick | every 4th tick |
| `Dormant` | never; the graph keeps its last weights | every tick | every 8th tick |

`Animate` reads `ctx.Tier`; the `AnimationGraph` `Output` node evaluates only
its first child when the tier is `Coarse`. The track clock
(`animation.clock`) is not tiered at all: track time, fades, sync groups and
markers advance every tick for every character, so footsteps and hit windows
fire at the same ticks whatever the tier.

**Pose sampling goes through the one `UpdateCadence` admission.** An animator
with an authored `UpdateCadence` (on itself or an ancestor of its rig) keeps
it. An animator under a character's `Humanoid` with none gets one from
`scene::CharacterPoseCadence`: the `VisualPose` interval of its tier, phased by
the model's name. The tier is the `CharacterFidelity` row where this world
decides tiers (an authority that draws); on a replica, which has no rows, it
is the tier of the distance from the active camera under the replicated
`CharacterFidelitySettings` (no hysteresis). A player's own character is
critical and samples every frame, and so is an animator with
`EvaluationThrottled` off or root motion on. When sampling resumes it samples
the current time once; it never replays skipped frames, and a tier change
counts as a policy change, so the first sample after it is immediate.

Not built: screen-size throttling, skipping additive layers under a weight
threshold, frustum culling of palette uploads, and pausing the clock for
`Dormant` characters (it keeps running, which costs a little and keeps markers
exact).

## Migration

1. Register rig and animation rows before seal; build the R6 bone tree.
2. Give `CharacterLimb` a bone; limbs, tool grips and accessories follow it
   (done).
3. Add markers, curves and the AAN version; marker traversal and the queue.
4. Add masks, additive blending and sync groups to tracks and the sampler.
5. Ship `AnimationGraph` and the default `Animate` with built-in R6 clips
   (done).
6. Add animation tiers. Done.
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
authoring), `engine.render.animation` (sampling, additive, palettes),
`engine.scripthost.animationgraph` (Luau: blend weights in 1D and 2D, select,
fallback, transitions, slot actions, facing, track reuse) and
`engine.game.animate` (the run, strafe, reload and stun slice through
`RefreshClipTimelines`, `AdvanceAnimationTracks` and the signal barrier:
footsteps never closer than a stride or further than one apart, none under the
stun, a cancelled reload's later marker never fires). Error cases: invalid mask, empty mask, unknown marker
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
  the limb rows and skinning. Competing sources use an explicit selection policy,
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
