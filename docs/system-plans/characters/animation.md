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
   (`advance-animation-tracks`); a replica advances only its own local tracks
   ([prediction](#prediction)). Pose sampling, blending, masks, bones and
   skinning are presentation and may be throttled; they never change gameplay.
3. Gameplay state and animation state stay separate. Animation reads committed
   `CharacterState`; it may only enqueue a state request for the next tick.
4. Tracks are created once and reused. Steady characters create no tracks and
   allocate nothing.
5. Every saved fact is a row: tracks, clips, markers, masks. Compiled masks,
   sampled poses and resolved bone frames are local caches.

## Rows

| Row | Fields |
|---|---|
| `Animator` | `Rig`, `RootMotion`, `RootMotionWeight`, `EvaluationThrottled` |
| `AnimationTrack` | `Clip`, `TimePosition`, `Speed`, `Weight`, `WeightTarget`, `FadeTime`, `LoopCount`, `Priority`, `Looped`, `Playing`, `BlendMode` (override or additive), `Stopping` |
| `AnimationTrackLayer` | `SyncGroup`, `Mask` (bone names), `MaskDescendants`, `MaskRevision`; only on tracks that use a mask or group |
| `Animation`, `AnimationClip`, `AnimationBuffer` | Clip reference, rig name, world-owned clip bytes (AAN version 2: channels, markers, curves) |
| `Skeleton`, `Bone` | Inspectable rig and pose; the R6 bone tree on every `MakeCharacter` root |
| `CharacterLimb` | Optional `Bone`: limbs, tool handles and accessories follow it |

Clock reports (marker crossings, loops, stops) go to the `AnimationEvents`
world resource, at most 4,096 per tick with the rest counted in `Dropped`.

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
a sampled frame. The limb row names its root and optional bone, so it is the
pose binding.

IK bone controllers (`scene/deform/BoneControllers.hpp`) run on top of the
sampled pose: `IKHierarchyBoneController` (a chain from `RootBone` down first
children) and `IKCustomBoneController` (a chain built with `SetChain` or
`AddBone`) reach for a target with `TwoBone`, `Fabrik` or `Ccd` and blend each
bone's `Transform` toward the result by weight. `AutoTick` controllers solve
every presented frame between `evaluate-animations` and `resolve-bones`;
others solve when a script calls `Solve`. The default R6 character has none.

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
track.TimePosition, track.Looped, track.Priority, track.Speed, track.Length,
track.IsPlaying, track.WeightCurrent, track.WeightTarget, track.FadeTime
```

Priority order is `Core < Idle < Movement < Action < Override`. Within a priority, weights normalise; a higher priority overrides a
lower one per bone in proportion to its weight. A fade takes its `FadeTime`
whatever weight it starts from (`AnimationTrack::FadeRemaining` counts it
down), so interrupting a fade starts the new one from the current composite
weight and a crossfade that is cut short keeps its weights summing to one.
Asking for the weight a fade is already heading to keeps its progress, so a
blend that sends the same target every tick still arrives on time. A track
played again after it stopped or finished fades in from zero.

### Markers

Markers and scalar curves live in the clip's AAN data; `AnimationBuffer`
`SetMarkers` and `GetMarkers` author markers from a script.
`advance-animation-tracks` traverses each playing track over the tick:

- forward, reverse, looping and multi-loop steps each define exactly which
  occurrences were crossed: `(from, to]` going forward, `[to, from)` going back;
  the step that first leaves the clip's start also reports a marker at time
  zero (`Land`'s footstep)
- each crossed occurrence is reported once with its loop index; a marker at the
  loop boundary fires once per loop
- a seek (`TimePosition =`) is silent
- markers on tracks with weight zero still fire

Reports go to the `AnimationEvents` world resource. After the mutation barrier
each script runtime reads it with a cursor and fires `GetMarkerReachedSignal`,
`DidLoop` and `Stopped`, once per runtime, in Luau and JavaScript alike.
Gameplay never receives a callback from inside the sampler. Because the clock
is authoritative, hit windows and footsteps are available headlessly and agree
with replay.

### Masks

A mask is a list of bone names set on a track with `SetMask`, optionally
including each bone's descendants. Masks validate when assigned: an unknown
bone name is refused with a named error rather than silently covering the
whole rig. Compiled masks are cached by rig revision. The default `Animate`
uses `{ "Torso", "Head", "LeftShoulder", "RightShoulder" }` for its upper-body
layer (`Animate.UpperBody`) and no mask for its full-body layer. Named rig
masks are later.

### Additive layers

An additive track samples the clip's change from its first keyframe per bone
and adds it after the blended override result, scaled by weight and mask. Aim
offsets and recoil are additive tracks. A separate additive reference (another
clip time or clip) is later.

### Sync groups

Tracks with the same `SyncGroup` on one `Animator` share a normalised phase.
The leader is the playing track with the highest weight (ties by stable track
id); each tick a follower is placed at the leader's phase silently and then
travels the leader's step in its own clip, so it reports only the occurrences
the group's phase crossed, at their matched times. Joining a group, a phase
correction and a change of leader report nothing. Walk and run therefore blend
with feet aligned.

### Root motion

An `Animator` with `RootMotion` on hands the planar part of joint 0's channel
(X/Z translation and yaw) to the body, scaled by `RootMotionWeight`
(`scene/characters/RootMotion.hpp`). `animation.clip-timelines` decodes each
world-owned clip once per buffer revision; `animation.root-motion`
(`game::ApplyRootMotion`, PreSimulation, before `character.step`) blends the
per-tick motion of the animator's playing tracks as the pose blends joint 0:
normalised within a priority, a higher priority over lower ones by its weight,
and nothing from a track whose mask leaves the root out. Each track's step is
the one the clock will take (`scene::PlannedAnimationTrackStep`), so a sync
group follower moves the body at its leader's phase. For a character it
becomes `ctx.RootMotion` and `ctx.RootMotionYaw` (a velocity and a turn rate)
that the motor passes through `ctx:Move`; any other rig is moved directly. The
pose evaluator removes the same fraction from the root joint, so nothing is
counted twice. It moves exactly the rigs the pose samples, in Workspace or a
ViewportFrame, and never one kept in storage. Root motion is off on the
default R6 character.

## `AnimationBuffer` authoring

Scriptable in Luau and JavaScript: `BakeAnimation(duration, keyframes)` from a
packed keyframe buffer, `SetAnimationData` and `GetAnimationData` for whole AAN
payloads, `ClearAnimationData`, and `SetMarkers` and `GetMarkers`. A write
replaces the buffer's bytes and advances its revision, so a playing track sees
either the old or the new complete clip. AAN version 2 appends markers and
curves after the channels; version 1 still reads with none, and a refused
payload names why. Script authoring of curves, per-channel edits and a source
rig inside the clip are later.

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

Studio's Properties panel lists a selected character's `Animator` tracks
(clip, priority, weight, speed; stopped tracks muted), which is the engine
half of `Describe`: weights, playing clips and the track count. Machine state
names live in the Luau runtime, so showing them in Studio is later.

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
| `Idle`, or `Running` below 0.5 m/s | `Idle` | `Idle` (looped) |
| `Running` | `Move` | `BlendSpace2D` over `MoveX`, `MoveZ` on two rings: `Walk` (0, 6) and `Run` (0, 14) forward, `WalkBackward` at (0, -6) and (0, -14), `StrafeLeft` at (-6, 0) and (-14, 0), `StrafeRight` at (6, 0) and (14, 0); speed-matched, sync group `Locomotion`. Every direction has a point on the outer ring, so a full-speed strafe or backpedal plays its clip alone |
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
`Animate.SetGraph(graph)` replaces the graph (a `ModuleScript` returning the
node, a node table, or nil for the default) and `Animate.SetClip(name,
animation)` one clip (nil restores it) for every character; either rebuilds
each runtime once, dropping its marker connections and actions. Called on the
server, both reach predicting clients (see [Prediction](#prediction)).
`Animate.GetRuntime(character)` hands game code the runtime for
`ConnectMarker` and `Describe`.

`PlayerModule.Animations` builds the clips procedurally in Luau on first use
(`Idle`, `Walk`, `Run`, `WalkBackward`, `StrafeLeft`, `StrafeRight`, `Jump`,
`Fall`, `Land`, `Climb`, and the action examples `Reload` (upper body, `Grab`
and `Release` markers) and `Stun` (full body); `Footstep` markers at a quarter
and three quarters of every locomotion and climb cycle and at the start of
`Land`) and keeps them in
`ReplicatedStorage.DefaultAnimations`, one `AnimationBuffer` per clip shared by
every character; a world that already holds that folder uses what is there.
`Animations.Set(name, animation)` swaps one in the calling runtime only; a
change predicting clients must see goes through `Animate.SetClip`. An `Idle2`
variant, `Sit`, the tool-holding pose and the `Emote` slot are later.

`Animate` runs on the authority, its tracks replicate, and clients sample
them. The predicting client also runs it for its own character; see
[Prediction](#prediction).

## Prediction

The predicting client runs `CharacterController.Animate` once after each new
predicted `Step` (`client::PredictLocalPlayerMove` calls
`script::AnimatePredictedCharacter`), on the newest predicted state, with
`ctx.Predicting` true and `ctx.CFrame` the predicted root. Replayed inputs never
animate. So the local walk, jump pose and footsteps start on the input's tick,
not a round trip later.

**Predicted tracks are rows, not an overlay.** On a replica,
`animator:LoadAnimation` makes a client-local `AnimationTrack`
(`ecs::ClientLocal`, predicted entity range) under any animator, so the
client's `Animate` graph loads its own tracks under its character's replicated
`Animator`, as the authority's graph does. Then:

- The clock: in an adopt-only store `advance-animation-tracks` advances only
  local tracks (`scene::LocalAnimationTrack`) and reports only their markers.
  The authority's rows keep the received values and fire nothing on the client.
  The replica registers `animation.clip-timelines` and the clock for this.
- Presentation: `render::EvaluateAnimations` hides each authority track whose
  clip a local track under the same animator holds, playing or not. The owned
  character draws its predicted tracks; an authority track whose clip the
  client graph does not hold (a server `PlayAction`) still draws over them.
  Other characters have no local tracks and draw their replicated rows.
- Markers: `GetMarkerReachedSignal` and `AnimationGraph.ConnectMarker` on the
  client's runtime (`Animate.GetRuntime(character)`) fire from the local
  clock.

An overlay keyed by the authority's tracks was rejected. It would need a second
writer for every track method and property the graph uses, a second clock path,
and a separate marker source. It would also break when the authority's tracks
have not arrived yet. With local rows, the graph, the clock, the marker pump and
the sampler stay one path (rule 1). The cost is a second set of tracks under the
local character's animator, visible to the client's scripts and dropped with
the animator (`client::ForgetReplicatedRows` destroys local children).

Reconciliation:

- A correction never writes a local track. The replay changes the newest
  predicted state; the next `Animate` turns it into the graph's ordinary calls.
- Same clip: the track keeps its time, and its weight only moves when the
  target changes.
- Different clip: the state machine's transition crossfades it.
- Markers fire once per occurrence. The local clock never rewinds on a
  correction, and the authority's crossings do not report on the client.
- A misprediction that stops a looped clip and plays it again restarts that
  clip, as the same state sequence does on the authority.

The predicting client's `Animate` waits for `ReplicatedStorage.DefaultAnimations`
(`Animations.Ready`) so its tracks name the authority's clips.

**The graph and clip choices replicate as data.** On the server, `SetGraph`
and `SetClip` write `ReplicatedStorage.AnimateGraph` in one call, so it
crosses in one snapshot:

| Row | Holds |
|---|---|
| `AnimateGraph` (`Folder`) | attribute `Revision`, bumped on each write |
| `AnimateGraph.Graph` (`ObjectValue`) | the graph `ModuleScript`, or nil |
| `AnimateGraph.Clips.<name>` (`ObjectValue`) | the `Animation` that replaces clip `<name>` |

Before each predicted `Animate`, the client reads `Revision`. When it
changed, the client requires the module, takes the clips, and rebuilds its
runtime once on the next plan. Its local tracks then name the same
`Animation` rows as the authority's tracks, so presentation hides the
authority's copies as before. An `Animation` with no parent is parented under
its `ObjectValue` so it replicates. An `Animation` in a place that does not
replicate (`ServerStorage`) arrives as nil, and the client keeps its default
for that clip. A graph module that fails to require leaves the revision
unread, and the next step tries again.

A graph given as a node table (built by a function) cannot cross as data.
`Graph` stays nil and the client predicts its own graph. A game that builds
its graph in code returns the node from a `ModuleScript` in
`ReplicatedStorage` and passes that module to `SetGraph`.

`SetGraph` and `SetClip` called on the client change only that client's
graph, for cosmetic graphs. Field by field, the client's call wins: a local
graph over the replicated graph, a local clip over the replicated clip of the
same name. A local clip that the authority does not play leaves the
authority's track of that name drawn beside the local one.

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
(`advance-animation-tracks`) is not tiered at all: track time, fades, sync groups and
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

Screen-size throttling, skipping additive layers under a weight threshold,
frustum culling of palette uploads, and pausing the clock for `Dormant`
characters are later (the clock keeps running, which costs a little and keeps
markers exact).

## Tests

Suites: `engine.scene.animation` (tracks, markers, masks, sync, buffer
authoring), `engine.render.animation` (sampling, additive, palettes),
`engine.scripthost.animationgraph` (Luau: blend weights in 1D and 2D, select,
fallback, transitions, slot actions, facing, track reuse) and
`engine.game.animate` (the run, strafe, reload and stun slice through
`RefreshClipTimelines`, `AdvanceAnimationTracks` and the signal barrier:
footsteps never closer than a stride or further than one apart, none under the
stun, a cancelled reload's later marker never fires). `client.replicated`
covers prediction: with acknowledgements twelve ticks late and every one a
correction, the local walk track fades in before the first acknowledgement
while the authority's row still says idle, each footstep the local head crosses
fires once, the authority's crossings fire nothing, and another player's
replicated track is unchanged; a graph module and a `Walk` clip that only the
authority sets reach the client's local tracks on the next predicted step,
the old walk is destroyed, the module's graph sets the new track's rate, and
each footstep of the new clip fires once. `client.replica.arrival` carries the
same `SetGraph` and `SetClip` writes over a loopback connection and checks
that the client can require the module and resolve the clip.

A release profile of tracks sampled per frame and per tier, `Animate` time per
character, graph updates that changed no weight, marker events, throttled
samples, palette uploads and allocations per tick is later.

## Beside the tracks

Motion matching, retargeting, inertial transitions, compressed clips, held feet,
morph targets and faces are planned in [new-addons.md](../archive/new-addons.md) and
described for users in [MOTION.md](../../engine/MOTION.md). Each reads or writes
the rows above and adds no second player:

- A `MotionMatcher` is an `AnimationTrack` whose clip and time the authority
  chooses.
- An inertial transition is a property of a track. It replaces the crossfade,
  carries bones and curves, and is worked out by whoever draws.
- A `RetargetProfile` makes a new clip for the second rig.
- `FootLockController` and `FaceController` read the curves of the clips that are
  playing.

Suites: `engine.assets.pose-database`, `engine.assets.compressed-animation`,
`engine.assets.animation-retarget`, `engine.scene.footlock`,
`engine.scene.faces`, `engine.game.motion-matching`, `engine.scripthost.motion`
and `client.motion-demo`.

## Later

### Procedural animation and baking

Procedural nodes read parameters and write a transient pose buffer; randomised nodes need
an explicit saved seed; every node is bounded and evaluation does not allocate.
`AnimationRecorder` bakes: evaluate at a declared rate, capture local transforms
and curves, keep markers and root-motion policy, simplify keys against declared
tolerances, write a validated `AnimationBuffer`. Baking is an authoring job and
may parallelise over bones or ranges with fixed merge order. Playback never
bakes implicitly.

### Tracked character poses

Characters consume copied semantic pose targets; the
[input plan](../input-system.md#xr-and-tracked-source-seam) owns device samples
and the [VR plan](../vr-system.md) owns providers and calibration. Characters
never hold a hardware handle or need a `Player`.

- `TrackingRigProfile` (versioned asset) references a `RetargetProfile` and
  declares per-slot channels, target chain, limits, priority and loss and
  recovery times. Missing optional bones disable an entry; missing required
  bones reject the profile and keep the last valid revision.
- `TrackingBinding` (character-owned) holds profile, target stream, enabled,
  weight and read-only per-slot availability.
- Targets carry slot name, tick, sequence, origin generation and profile
  revision; position and orientation validity are independent; nothing invents
  missing confidence or orientation.
- Solving starts from the blended pose: direct orientation controls,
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
Motion matchers, faces and full cloth may later add nodes; none replaces the
track path.
