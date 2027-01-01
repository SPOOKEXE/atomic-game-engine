# Character addons plan

Goal: a character picks its own motion from a library, blends into it without a pop, keeps its feet where they land,
talks, and has cloth and hair that swing, all beside the tracks, masks, sync groups and IK that
[animation.md](../characters/animation.md) already describes.

**The rule that settles new cases:** what is playing is decided once, on the authority's fixed tick, and is an ordinary
row. What it looks like is worked out by whoever draws it, and never read back by the simulation.

So a motion matcher chooses a clip and a time and writes them to an `AnimationTrack`. The pose, the inertial blend, the
locked foot and the morphed face are presentation.

## What exists

| id | part | where | what changes |
|---|---|---|---|
| K1 | tracks, fades, markers, masks, sync groups | `scene/characters/Animation.hpp` | four spare bytes of `AnimationTrack` say how it starts and whether its root travel is taken out |
| K2 | pose sampling | `render/src/presentation/Animation.cpp` | reads compressed clips, retargets, blends curves, applies the inertial offset |
| K3 | clip format with named curves | `assets/Animation.hpp` | a compressed form that `Animation::Read` also accepts; nothing else about it moves |
| K4 | IK bone controllers, spring bones with limits, colliders and a 60 Hz substep | `scene/src/deform/BoneControllers.cpp` | one more controller, and a rig a character wears is placed before it is solved. A spring link keeps its length as drawn |
| K5 | compute deform stage with a processor twin | `render/src/compute/MeshDeformStage.cpp`, `scene/deform` | morph deltas are added before skinning |
| K6 | intent and movement | `scene/characters/Intent.hpp` | read only |
| K7 | mesh asset | `assets/Mesh.hpp` | version 4 carries sparse morph targets |
| K8 | clips in the repository | `PlayerModule/Animations.luau` | R6 only: one-bone legs, no turns, starts or stops. Not enough for a useful search, and there is no captured motion to import |

## Decisions

- **Clips are authored in code.** `assets::LocomotionSet` builds an 18-joint humanoid and its walk, run, strafe, turn,
  start, stop and idle clips from foot paths and analytic IK. A planted foot is planted by construction. It looks like a
  mannequin, not like captured motion, and the guide says so.
- **Pose database** (`assets/PoseDatabase.hpp`): every clip sampled at a fixed rate. A row is trajectory position and
  facing at three future times, foot positions and velocities, hip velocity and foot contacts. Each group is divided by
  its spread and multiplied by its weight when baked, so a search is one squared distance.
- **Search** keeps a box round every 16 and every 64 frames. The box bound is summed in the same order as the distance,
  and rounding never turns a smaller sum into a larger one, so it returns the same frame as reading every row.
  Equal costs go to the lower frame.
- **A clip that ends costs more than a loop.** Without `EndingWeight` a matcher hopped from the tail of one start clip to
  the next and never settled into a walk.
- **The body follows the matcher.** A humanoid is at full speed in one tick and no clip is, so its feet must slip. The
  demo steers the matcher and gives the character the matcher's planned velocity.
- **Contact is a fact and a face is a shape.** An inertial transition carries every curve, and `AnimatorCurve::Now` keeps
  what the clips say, which is what the feet read. A foot is held only once it is down to its rest pose height.
- **Query pose comes from the database's own current frame**, not from sampled bones, so a server with no renderer gets
  the same answer. Trajectory comes from intent through a critically damped spring.
- **Inertialisation** keeps the last two drawn poses, records the offset and its speed when a transition starts, and
  decays it with a quintic. One serial number on the track starts it. A matcher bumps it on a jump and a track can
  ask for it in place of a crossfade.
- **Retargeting** makes a clip for the new rig: rotation changes are carried in model space through a named bone map with
  a rest correction, and translation is scaled by leg length. World clips can be baked ahead, delivered clips convert the
  first time they are drawn.
- **Compression** samples uniformly, reduces the range of each track, and gives each track the fewest bits that keep
  every joint inside an object-space error bound. Any time is read from two frames without touching the rest.
- **Faces.** Weights are named values on the drawn part. Clip curves of the same name drive them, and `FaceController`
  adds named expressions and visemes with timed cues. The cues replicate, the weights do not.

## Slices

| id | what | done when |
|---|---|---|
| P1 | morph targets in the mesh asset, glTF reader and LOD reducer | round trip, refusals and a sparse glTF fixture in `engine.assets.mesh`, `engine.bake.model` |
| P2 | locomotion set, database, search | equal to brute force on 3,000 random queries; two bakes give equal bytes; a planted foot stays within 0.03 metres, all of it from reading between keys; search microseconds printed by `just bench suite.engine.assets.bench.motion suite.engine.render.bench.animators` |
| P3 | compression | worst joint error over every clip, measured at frames and between them, is under the asked bound; random access equals sequential; every truncation refused |
| P4 | retargeting | a clip moved to a renamed, longer, differently rested rig and back returns within a stated error; feet reach scales by leg length |
| P5 | inertialisation | no step in position or speed at a transition larger than the pose's own; the offset is zero at the end time |
| P6 | motion matcher | a headless world walks, turns and stops from intent alone; two runs give the same clips and times |
| P7 | foot lock and stride warp | metres of planted-foot travel over a run with speed changes, before and after |
| P8 | morph drawing and faces | processor twin and `[gpu]` picture agree; a talking face moves its mouth in a capture |
| P9 | secondary motion | existing 30 against 144 frames a second case, plus a chain on a matched character |
| P10 | Luau and TypeScript surface, Studio inspection, guide, demo | the demo test drives all of it headless and saves pictures |

## Joins

| where | owner | rule |
|---|---|---|
| matcher to track | matcher | it owns one track and is the only writer of its clip and time |
| track to body | `CharacterController` | the body follows the controller; the matched clip's root travel is taken out of the pose and used only to choose |
| evaluator to foot lock | evaluator | writes blended curves and root speed for each animator before `scene.ik` reads them |
| mesh version | this work first, then the asset cooker | the cooker's next version carries morphs unchanged |
| script pose over animation | script | a bone a script wrote this tick is left alone, as today |

## Costs to measure

Search time per character for the built-in set and for one with 8 times the frames, decode time per joint, bytes of a
compressed clip against its source, and evaluator time per animator: `just bench suite.engine.assets.bench.motion suite.engine.render.bench.animators`.

## Measured

- Planted feet over the demo's course, 134 metres in 18 seconds of game time (`client.motion-demo`): 13.7 metres slid on
  the floor as posed, 13.4 with the stride fitted, 1.5 held. The gate is a quarter. While a clip has a foot planted the
  ball goes 23.4 metres in all as posed and 13.8 held; the rest of the held way is in the air, stepping or coming down.
- The same with the body at full speed in one tick, before the matcher steered it: 36.1 as posed and 25.0 held.
- The demo's ponytail at 30, 60 and 144 frames a second and at uneven ones: links within 0.003 metres of their length,
  joints outside the back.
- From `just bench suite.engine.assets.bench.motion suite.engine.render.bench.animators` (`bench` preset, load 14 to 24): a search takes 2.3 us over the built-in set's 2,475 frames
  and 4.0 us over 19,756. Reading every row takes 6.4 us for the first. A joint is read in 46 ns from keys and in 61 ns
  from a compressed clip, and 3.00 MB of clips compress to 0.31 MB.
- An animator on that set's rig is posed in 2.6 us with one clip, 2.9 us with a compressed one and 4.2 us with two
  blended, so a hundred take 0.26 to 0.42 ms a frame.

## Limits

A database holds at most 1,048,576 frames, 4,096 clips and 30 values a frame. A mesh has 256 targets and 8,388,608
deltas. A client that predicts its own character moves the body at once and sees the matched clip a round trip late,
because the choice is the authority's. Retargeting maps joint to joint: it does not add twist bones.

## Not here

Imported motion capture, learned matching, a lip-sync analyser for recorded speech, muscle simulation.
