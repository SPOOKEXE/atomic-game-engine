# Camera and feel plan

**Status: proposed, nothing here is built.** Part 1, game feel, is for v0.29. Part 2, cameras and films, has no version:
the roadmap has "cinematography tooling" under v0.31 `[U]`. Checked against `5c03d76bb` on 2027-01-02.

What the engine has is in [view modes](../engine/VIEW_MODES.md), [render cameras](../engine/RENDER_CAMERAS.md), the
[cameras page of the rendering skill](../../skills/atomic-rendering/references/cameras.md) and the head of
`mono.engine/script/defaults/StarterPlayerScripts/PlayerModule/CameraController.luau`, which is the default camera.

**Ids.** F1 to F8, D1 to D4, K, U and P are those of game feel. Slices of part 2 are C1 to C8, with the numbers of the
phases of the older camera plan: where another plan says "phase 1 of the camera plan", it means C1. Findings there are
B, decisions E.

## Damping, shake and comfort, once

| what | owner |
|---|---|
| the mathematics of springs, follow and shake, the numbers of a `CameraShake` (new), the limit on flashes | part 1, F1, F3 and F5 |
| who may ask for a shake, how several add up, and the rig a follow belongs to | part 2, C1 and C2. Until they stand, F5 draws both itself. C1 then takes follow over and deletes the attribute `FollowTime` (new) |
| what the player chose: shake, motion, flashes | [escape menu](escape-menu.md). The engine applies it last, and no game script reads it |
| a headset | [VR](vr-and-devices.md). Shake, forced turns and changes of the lens never reach the eyes of a headset by these rules; it has its own |

Both parts must keep this: shake and follow change only the camera that is drawn, never `Camera.CFrame`. Shake is a pure
function of seed and time, so a seek and a picture test give the same picture, and two frame rates the same path.

## Part 1: game feel

It hardens the jump and the camera. Checked against `3894cd540` on 2026-12-31, and its places in the code again on
2027-01-02.

Tags: `[C]` read in our code, `[M]` measured, `[U]` asked for, `[W]` from the web. Rules V1 to V10 are in [video-features.md](video-features.md).

### Goal

Blows stop for a moment, landings squash, late jumps count, the camera floats and hats follow the head, for one hero or
10,000 fighters, from one table that an author fills in `[U]`.

Every limit is a **target**, not a measurement, on the machine and build of V2.

| budget | limit | scene | today |
|---|---|---|---|
| nothing happens | under 0.02 ms, 0 bytes uploaded | 100,000 springs asleep, the fight at rest | no such system |
| 1,000 springs awake | 0.05 ms, under 1 MB | one hero and an interface | a tween each |
| 100,000 awake | 1 ms on the workers, 4 MB, and 8 MB a frame to the card if all are drawn | a crowd hit at once | no batch |
| 1,000,000 awake | 6 ms on the workers for values only; 1 ms on the card when drawn, 32 MB on each side | a field of parts | not possible |
| the fight | 1.5 ms and 1 MB of upload a frame added | 10,000 fighters, 2,000 hits a second | not possible |
| jump forgiveness | under 0.05 us a character step | 300 characters | none |

Past 1,000,000 springs a new batch is refused; past 4,096 answers a tick the far ones are dropped. Both are counted and
logged once.

**The fight** is 300 `Humanoid`s near the viewer and 9,700 single-part skinned bodies without one, which the demo moves by
`BulkMoveTo`. F7 makes them: no such crowd exists today. The budget holds only what this plan adds: the 300 already cost
1.7 to 1.8 ms a step ([runtime](../engine/CHARACTERS.md)).

Real uses: four demos wrote their own shake or springs (K14). Reference: "25 words to make your AI game look better", from
13:20. Grading, rim light and lenses belong to [look and light](look-and-light.md).

### Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | does a hit stop hold only the picture, or the game too? | the picture. A game asks for the deciding kind by name | every hit changes where people stand, and costs a correction on slow lines |
| D2 | late and early jump on for every game, also existing ones? | yes, 0.1 s each. Short jump and corner help stay off | only new places get them |
| D3 | camera follow with a delay on by default? | no: the default camera stays rigid. One number turns it on | every existing game's camera changes |
| D4 | may a game turn off the limit of three large flashes a second? | no, a player can only make it stricter | games can harm people with photosensitive epilepsy |

Assumed, say if wrong: a stop leaves sound and music as they are. A shown stop never slows a rigid body; a scale and a
deciding stop do, since 2026-12-31, by the rule of [local time](card-simulation.md).

### Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | clocks | `docs/engine/SCRIPT_TIME.md` | three clocks of the world | no thing has its own time `[C]` |
| K2 | animation | `mono.engine/scene/src/characters/Animation.cpp:534` | one delta for all tracks, which are store rows and drive markers and root motion (`mono.engine/game/src/RootMotion.cpp:366`) | delta by thing, for what decides only |
| K3 | character step | `mono.engine/script/src/CharacterController.cpp:610`, `:857` | the two places that set `DeltaTime`: authority and prediction | both read local time, and so do the animation step (`:709`, `:913`) and swimming, which came later |
| K4 | jump rule | `Motor.luau:93` in `mono.engine/script/defaults/StarterPlayerScripts/PlayerModule/CharacterController/` | jumps only while `Grounded` | late jump |
| K5 | jump wish | `mono.engine/script/src/CharacterController.cpp:658` | consumed every step, also in the air, so an early tap is lost | early jump |
| K6 | jump on the wire | `mono.engine/game/include/engine/game/Play.hpp:237` | says "an edge and not a hold", but `mono.engine/scene/src/characters/LocalIntent.cpp:105` sends true while held | a held bit of its own, and the comment |
| K7 | state row | `mono.engine/scene/include/engine/scene/characters/CharacterState.hpp:45` | `Previous`, `Elapsed`, and 2 spare bytes that are **not** written or read (`mono.engine/scene/src/Registration.cpp:1385`), nor compared by `Confirms` (`mono.client/src/Replicated.cpp:581`) | carry them, in F4 |
| K8 | prediction | `mono.client/src/Replicated.cpp:451` | replays up to 32 inputs; sums corrections in `PredictionTotals`; blends up to 0.25 s, so only over 2 m snaps | nothing |
| K9 | effects | `mono.engine/effects/include/engine/effects/VisualEffects.hpp:88`, `:179` | timed parts, `TimeScale` for each effect, 2,048 placed at once, 32 flashes | played by the answer |
| K10 | particles | `mono.engine/resources/shaders/particle-step.comp:409` and its CPU twin | one delta for all blocks; an emitter's `TimeScale` changes only its rate | delta by block |
| K12 | drawn-only state | `LocalTransparency` in `mono.engine/scene/include/engine/scene/Components.hpp:750` | a local row, never saved or sent | the pattern to copy |
| K13 | bone springs | `StepSpringBones` in `mono.engine/scene/src/deform/BoneControllers.cpp:566` | chains with colliders; serial, a `std::map` of state, vectors made each frame | columns |
| K14 | home-made feel | `builtin_demos/Orrery/libraries/OrreryShow/Stage.luau:52`, the same in Concert, IceThrone, Rally | shake and springs in scripts | use the engine's |
| K15 | default camera | `mono.engine/script/defaults/StarterPlayerScripts/PlayerModule/CameraController.luau:569` | a game script. Rigid follow, no shake; writes `CFrame`, which the client copies to draw (`mono.client/src/Client.cpp:4513`) | only sets `FollowTime` |
| K16 | tiers | `mono.engine/scene/include/engine/scene/characters/Fidelity.hpp:98` | 25, 50, 100 m with 3 m of slack; damage holds Full for 2 s; authority only. `CharacterPoseCadence` answers on a client | read, not changed |
| K18 | player's comfort | `Accessibility` in `mono.engine/inputactions/include/engine/inputactions/Profile.hpp:52` | toggles, sticks, sensitivity, hold scale, touch controls, `RumbleStrength`. No shake, camera motion or flashes | nothing: the three live in the escape menu |
| K19 | paint to weights | `MaskService:SamplePoints` ([masks](../engine/SURFACE_MASKS.md)), `EditableMesh:SetVertexSkin` | a mask read at a list of points; 4 influences a vertex | weights in a batch |
| K20 | what a client decides | `mono.engine/game/src/Play.cpp:288` | `PlatformStand` of its own hero, on and off at will, in the air too | nothing: the jump rule must allow for it |
| K21 | states on a replica | `TakeCharacterStateEvents` in `mono.engine/scene/src/characters/CharacterState.cpp` | compares adopted rows only, and `Landed` lasts one step | `Land` is worked out |

### Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | do culling and shadow boxes grow with a drawn scale? | a stretched body could vanish at the edge | one part drawn at 3 times its length, half outside the view, in F3 | if not, the box takes the largest scale of the kind | open |
| U2 | what does one exact spring step cost in columns? | the size table | `just bench suite.engine.feel.springs` (new) at the three sizes | over 6 ms for 1,000,000: values are worked out only when read | rough: 3.6 ms on one thread for 1,000,000, numpy, busy machine `[M]` |
| U3 | how far does a deciding stop throw the hero back? | every tick apart is 0.27 m at a run | F2 at 0, 100 and 250 ms with 2 % loss | over the limits of P4: the deciding kind stays marked experimental | open |
| U4 | do ray traced pictures use the drawn row? | reflections must squash too | one squashed part beside a mirror, F3 | if not, the pass reads the same row | open |

### Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| map | `LocalTime` (new) | effects, particles, springs; animation only for what decides | seconds since last step, by thing | `scene` | start of the pose stage | world time |
| join | deciding stop | character step, tracks, prediction | one replicated row with the seconds left | the server | tick | the client keeps walking, and is corrected |
| map | state rows, falls of `Health` | `Jump`, `Land`, `Hurt` | worked out by each side from its own rows, not sent | `scene` | after the step or the adoption | no answer |
| join | server script | clients that hold the target | answers of 40 bytes, 128 a packet, name in its head | [replication](../engine/REPLICATION.md) | tick, bounded | dropped past 0.25 s: an old hit is not shown |
| map | answer | [VFX](vfx.md) | which `VisualEffect`, point, direction, strength | `effects` | frame | the rest still plays |
| map | answer | `PlayRumble`, later `PlayHaptic` of [body haptics](vr-and-devices.md#body-haptics) | strength, seconds | `inputactions` | frame | nil, quiet |
| map | answer | `CameraShake` of part 2 | the request below | here until C2 has the request; this part keeps the maths | frame | no shake |
| map | Comfort rows of the [escape menu](escape-menu.md) | drawn camera, flashes | 3 values | `PlayerSettings` | on change | full shake and motion, flashes on, limit on |

Not touched: the [rigid solver](../engine/PHYSICS.md), [rollback](archive/network-sim-and-multiplayer.md), sound, IK and
[pose blending](../engine/CHARACTERS.md). Only profiles are saved.

### Model

**Rule:** an event writes one record, and the picture is worked out from that record and the time since. Only a stop or scale marked
as deciding and the jump numbers enter the tick.

**Local time.** A row on a character, projectile, effect or group; a thing uses the nearest row above it. It holds a scale of
0 to 4 and at most one stop: hold, ease and scale. Local time is a closed form S(t), and a step's delta is S(t1) - S(t0),
so a tier that steps every 8 ticks loses nothing. A stronger stop replaces a weaker one; they never add up, and last at most
0.25 s. On effects and springs a scale is shown; on a character it decides, so only the authority sets it.

**Two kinds of stop.**

- *Shown* (default) holds the **drawn** pose, effects and springs, and changes nothing that a game reads. The pose stage keeps the last drawn joints and limb frames, and blends them into the live ones during the ease. Tracks, markers, root motion and the step run on beneath, also where one process is both sides. The body is drawn at most 0.3 m behind.
- *Deciding* is a server row. The character step is skipped and tracks hold. **The server ends it by its own ticks**, whatever inputs come. The row says how many seconds are left after the last input applied, which only places the stop in a client's replay. A client may predict a stop that it caused in the same input. The server never takes one from a client.

A shown stop on a rigid body stays shown only. A deciding one, or a scale, slows the body itself: at rate r it steps by r times the
step and weighs 1/r to what it touches ([local time](card-simulation.md), slice S3). Before S3 lands it is shown only, and says so once.

**Land on a replica.** `Landed` may never be seen. So: the last row seen was `Freefall` or `Jumping`, and the new one is
`Landed`, `Running` or `Idle`, or is in the air again with a `Revision` at least 2 higher. The strength is the fall speed of the
row before. The player's own hero uses the predicted row, once for each `Revision`, so a replay does not land twice.

**Answers.** `FeelProfile` (new) holds one `FeelResponse` (new) for each name: stop, squash (axis, strength), flash colour,
trauma, rumble, and an `Effect` that names a `VisualEffect` for particles, light and sound. Squash scales by s along the axis
and by 1/sqrt(s) across it, so volume is kept. It turns about the feet, and is not
exact for a bent limb. The shipped `Default` profile is an ordinary document (V7).

**Springs.** A row is value, speed, goal and a kind (frequency, damping). A step multiplies by the kind's exact 2 by 2 matrix
for that delta, so 30 and 144 frames a second give one curve: 7 or 120 steps to the same moment agree to 1e-17 `[M]`.
The closed form scrubs in Studio and runs on the card. A row sleeps when what is left is under 0.2 % of its kick: 0.47 s at 6 Hz
and damping 0.35 `[M]`. Results go to `ShownPose` (new), a local row like K12: offset, scale, tint. `Transform` is never written.

**Jump.** Each side works it out from its own rows, and a client still sends only a direction and a jump. The late jump names
the states it allows, not those it refuses: else a client that switches `PlatformStand` in the air (K20) enters `Freefall`
from `PlatformStanding` with `Elapsed` 0 and jumps for ever.

| `Humanoid` number | default | rule |
|---|---|---|
| `JumpGrace` (new) | 0.1 s, 0 to 0.5 | jump allowed in `Freefall` only when `Previous` was `Running`, `Idle` or `Landed`, and `Elapsed` is less. No new state |
| `JumpMemory` (new) | 0.1 s, 0 to 0.5 | an early press waits in the 2 bytes of K7, cleared by the jump. The top bit of the count of disabled states marks a row that carries them, so older saves still read |
| `JumpReleaseGravity` (new) | 1, 1 to 5 | gravity times this while rising with the key up; needs the held bit of K6 |
| `CornerHelp` (new) | 0 m, up to 0.3 | a head that clips a corner is moved aside by at most this |

**Camera.** Follow is the exact answer to a goal that moves evenly within the frame: at 16 m/s and rate 8 it trails 2.0 m at any
frame rate; the common lerp gives 1.75 m at 30 and 1.95 m at 144 `[M]`. A dead zone and look ahead (seconds of the
hero's speed) move the goal, not the camera. Teleports and wormholes reset it.

The **engine** adds follow and shake, after all scripts, to the copy of the camera that it draws (K15), times the player's two
factors. The controller sets a rigid `CFrame` and a `FollowTime` (new), and cannot read the factors. One ball cast
keeps the shift out of walls. C1 moves follow into its rig, and the attribute is deleted there.

Shake is trauma T, 0 to 1. A new one starts at the sum of what is left and what is added, and replaces the last. As a
`CameraShake` it is: amplitude T squared `[W]` times 0.1 m and 3 degrees, duration T / 1.5 s, envelope (1 - t / duration)
squared, 8 to 15 Hz, seed from the target and the answer's name.

**Secondary motion by paint.** A painted region is a *follower bone* and its mask is the skin weight, so any mesh gets it with
no new shader, in every pass. Up to 4 regions a mesh; the weakest of a vertex's influences gives way. `SpringBoneController` stays for chains that must touch colliders.

**Near and far (V9).** The tier is read when an answer starts, and kept to its end. Strength fades over the last 5 m before a border.
Reduced halves the particles and steps followers at the pose cadence, Coarse plays flash and stop only, Dormant nothing.

**Comfort.** Shake and motion (follow, look ahead) at 0 % give the rigid camera of the script. Flashes off draws none. The
limiter counts flashes that cover over 2.8 % of the picture (a quarter of a 341 by 256 block at 1024 by 768 `[W]`) and lets
three begin in any second. The fourth is drawn as a steady tint.

#### What a script writes

```lua
local Feel = game:GetService("FeelService")
Feel:Play(enemy, "Hit", { Point = p, Direction = d, Strength = 0.8, Except = attacker })
Feel:PlayBatch("Hit", targets, records)        -- 28 bytes each: point, direction, strength
Feel:Stop(hero, { Hold = 0.08, Ease = 0.05, Decides = true })
Feel:SetTimeScale(projectiles, 0.25)           -- a group

local springs = Feel:CreateSprings({ Targets = parts, Channel = "Scale", Frequency = 6, Damping = 0.35 })
springs:Kick(speeds, 0, #parts)                -- a buffer in
springs:SetGoals(goals)
springs:Read(values)                           -- a buffer out

Feel:SetStep("Hit", function(records, count) end) -- once a batch, 0.5 ms, shown answers only

humanoid.JumpGrace = 0.12
workspace.CurrentCamera:SetAttribute("FollowTime", 0.12) -- until C1
```

`FeelService` (new) is the one door. A step over its time is skipped for that frame, counted and named in the log; a deciding
stop never passes through one.

#### In Studio

A Feel panel like `mono.studio/src/EffectTimeline.cpp`: a row for each name, a slider for each value, and the curves above one
time line. Dragging it shows the model at that moment, both ways, without running the world. A region is painted with the
brush of `mono.studio/src/SurfaceMaskPanel.cpp`, and Bake writes the weights as one undo step.

### Placement

New module `mono.engine/feel/` (new), above `scene` and `effects`: answers and springs. `LocalTime` and `ShownPose` live in `scene`.

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| shown stop, scale | CPU row, and the held joints | `Play`, `Stop` | none | shown |
| deciding stop | replicated row | the server | about 16 B a stop, on the network | decides |
| springs, 32 B | CPU columns; a copy on the card from F7 | kick, goal, wake | 2,000 hits x 0.47 s = 940 awake: 28 of 6 limbs and 912 of one part, 1,080 rows of 80 B, 86 KB | shown |
| followers | palette joints, 28 B | the pose stage | 4 for each of 10,000 is 1.1 MB; tiers halve it to 560 KB | shown |
| answers, 40 B: target 8, tick 4, point 12, direction 12, strength 4 | bounded list of a tick | the caller | 2,000 a second: 80 KB/s to a client that holds them all | shown |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| deciding stops, jump | character step, authority and prediction | nothing | a character |
| springs, local time | workers, own rows only, frame | pose stage | 4,096 rows |
| camera follow, shake | frame, before the view is built | drawn root | one |
| 1,000,000 drawn springs (F7; 80 MB a frame if uploaded) | one dispatch | kicks uploaded | 64 rows |

The fight uploads about 650 KB a frame. With 6 limbs for each body it would be 451 plus 560 KB, over the limit.

### Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `feel.answers`, `feel.dropped` (new) | after the batch | rows a tick | bounds |
| `feel.springs.awake`, `feel.springs.step` (new) | spring stage | rows, ms | sleep, cost |
| `feel.upload` (new) | instance upload | bytes a frame | V3 |
| `feel.stops.corrected` (new) | position correction, K8 | metres a stop | U3 |
| `feel.flashes.held` (new) | flash limiter | count | D4 |

Off: one branch on an empty list. Records (target, name, tier, time) are a `feel` family of
[engine hooks](../engine/ENGINE_HOOKS.md), off by default, under the mask rule of [video-features.md](video-features.md). Print with `just bench demo.feelfight` (new).

### Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| K13 step and its maps | modernise to columns | the same pose within 1 mm on the deform suite | F6 |
| shake and springs of the four demos (K14) | replace | films before and after, judged side by side | F8 |

### Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| F1 | springs on parts and values, `ShownPose`, sleep | P1: values at 0.5 s are equal within 1e-5 at 30, 60, 144 steps a second. P2: 0 rows and 0 bytes 1 s after a kick at 6 Hz | `just bench suite.engine.feel.springs` | 1 ms at 100,000 | over 3 ms after two tries |
| F2 | local time, both stops | P3: the store hash is equal at 1, 3 and all workers, and with shown stops on or off, also with root motion and one process for both sides. P4: at 100 ms and 2 % loss the corrections of one stop add up to at most 0.27 m if the client predicted it, else to stop x speed: 1.6 m for 0.1 s, 4.0 m for 0.25 s. P5: a client that goes silent, and one that skips 100 input numbers, both stop for the same server ticks as an honest one | `just test-pr`: `mono.engine/game/tests/Feel.cpp` (new), `mono.client/tests/Replicated.cpp` | 0.02 ms with no stop | U3 fails: ship the shown kind |
| F3 | profiles, `FeelService`, replication, comfort rows, flash limit | P6: one `Hit` starts all 6 parts in the same frame. P7: 100 landings at 2 % loss give 100 `Land` on a replica, none twice. P8: of 10 large flashes in a second 3 are drawn. | `just test-pr`, `just client-smoke` | 0.2 ms for 100 answers | a second kind of timeline appears |
| F4 | jump numbers; the 2 bytes of K7 in writing, reading, `CommitPredicted` and `Confirms` | P10: a jump 5 ticks after an edge works and 7 ticks after fails, the same on server and client. P11: a client that sends jump each tick, and one that also switches `PlatformStand` each tick, is never higher than one honest jump. P12: an early press gives 0 corrections, and an old save reads | `just test-pr`: `mono.engine/game/tests/CharacterController.cpp`, `mono.engine/game/tests/Hostile.cpp`; `just sims-test physics` for corner help | 0.05 us a step | corrections rise by over 1 % |
| F5 | camera follow, dead zone, look ahead, shake; Studio panel | P9: shake and motion at 0 % draw the script's `CFrame` itself. P13: the trail at 16 m/s is 2.0 m within 1 cm at 30, 60 and 144. P14: scrubbing to a time twice gives equal pictures | `just ui-check`, `just test-pr` | 0.05 ms | C1 lands first: build in its rig |
| F6 | painted followers, K13 in columns | P15: weights of each vertex sum to 1. P16: 10,000 hats under 1 ms, 0 when still | `just sims-test deform`, `just bench demo.feelfight` | 1.1 MB a frame | another influence is needed |
| F7 | the fight and its crowd, tiers, springs on the card | P17: the 10,000 fighters exist, and 2,000 hits a second add under 1.5 ms. P18: 1,000,000 kicked springs under 1 ms on the card | `just bench demo.feelfight` | 1 MB a frame | F1 already meets the fight: drop the card part |
| F8 | three rounds of optimisation, demos moved over | P19: each round has a number before and after | `just bench @big` | no world slower by over 1 % | a round gains under 3 % |

F1, F2, F3 follow each other; F4 stands alone; F5 needs F3 for the player's factors; F6 needs F1; F7 needs F3.

The visible scene is a new demo, FeelFight. Actors: a hero with a hat and ears, a dummy, a ledge, a low corner, a crowd
of 10 to 10,000. Settings: stop 0 to 0.25 s, squash 0.5 to 1.5, spring 1 to 12 Hz, follow 0 to 0.5 s.
Walk: run off the ledge and jump late; land; strike the dummy at three strengths; set shake to 0 and strike
again; raise the crowd to 10,000 and walk from 5 m to 120 m away.

### Not doing

- Rollback of a whole match, time that runs backwards. A deciding stop for rigid bodies, water or cloth is slices S3 to S6 of [local time](card-simulation.md).
- A node graph for answers: it is a table.

### Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| spring step by speed then place | peak 0.016 at 30 frames a second, 0.044 at 60, 0.057 at 144, exact 0.067 `[M]` | four times weaker on a slow machine | never |

### Sources

- Exact springs, and the lerp that depends on the frame rate: https://theorangeduck.com/page/spring-roll-call
- Shake by noise: https://gamedeveloper.com/programming/video-sprucing-up-cameras-with-math. Trauma squared, only second hand: https://community.gamedev.tv/t/enhanced-camera-shake-with-perlin-noise/204230
- Flashes: https://www.w3.org/WAI/WCAG22/Understanding/three-flashes-or-below-threshold.html
- Shake sliders: https://learn.microsoft.com/en-us/gaming/accessibility/xbox-accessibility-guidelines/117
- No source was found on hit stop under server authority: D1 is our own reasoning, which U3 tests.

## Part 2: cameras and films

Tags as in part 1. What is not marked comes from the older plan and was looked for in the code: no match.

### What is there, and what is in the way

| # | part | where | what follows |
|---|---|---|---|
| B1 | one live camera a world | `ActiveCamera`, `mono.engine/scene/include/engine/scene/cameras/ActiveCamera.hpp`; 73 source files name it | two players on one screen cannot be drawn. Studio hands one world to two panels in turn, and the last writer wins (`ActiveCamera.hpp:26`, `:313`). C3 |
| B2 | the default camera | the Luau module above: orbit, first person, shift lock, touch, walls, portals, planets | the older plan wanted its modes as rigs in C++. Since then it became a game script that an author may replace. E1 |
| B3 | who owns the picture | `Camera.CameraType` is `Scriptable` or not, and any script writes it | two scripts fight, and one that dies leaves the camera where it was. C2 |
| B4 | pixels | `scene::WorldToViewportPoint` has no door for scripts, `Camera:ViewportPointToRay` has | a script cannot put a mark over a thing in the world. C1 |
| B5 | films | five demos wrote their own: `DerelictShow/CameraPath.luau` in Space Demo, `ConcertShow/Shots.luau`, `ReefShow/Shots.luau`, `OrreryShow`, `TuftShow` | each has own keys, curves, cues and hand sway. They are the proof scenes of C4 |
| B6 | a timeline for effects | `VisualEffect` and `EffectEvent` with a Studio panel ([effects](../engine/EFFECTS.md)) | parts that events start together. A film plays a whole effect at a time and adds no second kind of event for its parts |
| B7 | clips | `AnimationTrack` with markers, weights and speed; `SoundPlayback` with seek and late join | a film writes their place. It samples no bones and mixes no sound |
| B8 | recordings | `world::Recorder` and `Replayer`, used by the server only; same program, same machine | the source for a replay. Nothing draws one yet. C7 |
| B9 | depth of field | `DepthOfFieldEffect`: focus, range, radius, strength, for the world and not for a camera | C8 gives it lens numbers, R9 of [render additions](render-additions.md) a better blur |

`RenderCamera`, `ViewportFrame.CurrentCamera`, tags that a camera shows or hides, budgets, and views that rest when
nothing they show changes are built: what the older plan asked of them is not repeated here.

### Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| E1 | where do rigs run? | follow, blends and shake in the engine, on the camera that is drawn. Which rig and how it turns stays in the default Luau module | all in C++: authors lose a module they can copy and change |
| E2 | does a film write gameplay? | only through events that the server commits once on its tick. Everything else is picture | drawing a mirror twice could open a door twice |
| E3 | can a film be run backwards? | picture yes. Past an event that changed the game: no | each event needs an undo |

### Rules the work must keep

1. Asking a film for a moment changes nothing. A mirror, a portal, a thumbnail and a panel may ask for one moment many
   times.
2. A game event is committed once, by the server, on its tick, with player, loop, event and tick as its name, so a
   resend is known.
3. What a rig or film gives out is a copy: place, angle, planes, focus, aperture. No matrix, no size of a target, no
   pointer. Each view makes its own matrices by `ResolveCamera`.
4. Every view names its camera. `workspace.CurrentCamera` stays, and means the main view.
5. Equal times and ranks go by the author's order, then by name. Never by which worker was first.
6. The camera decides nothing in the game: not where it stands, what it sees or which shot runs. Aim is the player's
   intent. A spectator's camera does not widen what the server sends.
7. A headless server runs a film's clock without pictures, sounds or a renderer.
8. Every list has a limit that is counted when it is passed: claims, shakes, tracks, keys, events, films inside films.
9. A film names properties from a list of allowed ones, and holds no scripts, paths or shader code.
10. Two writers never share one camera. What replaces an old path deletes it.

### Rigs (C1)

`CameraRig` (new) says how a frame comes from a subject: kind, subject, look target, offsets, follow times, least and
most distance, walls, place on the screen. Kinds: fixed, follow, orbit, first person, shoulder, look at, rail, free.
They cover what the default module does today, so its looks are the test.

The order is fixed: subject and offset, base frame, rail, look target and up, limits, walls, place on the screen, shake,
lens. What cannot be solved keeps the last good frame once, then falls back, and never gives a number that is not
finite. Place on the screen is one closed step, not a search. The distance that the player chose is never overwritten by
a wall. Limits are ranges, a volume to stay in and a level horizon. Beside pulling in and fading, as now, a rig may
slide along a wall. A cut, a seek, another subject or another world start follow anew.

### Claims and blends (C2)

A view has a stack of claims: who, rank, blend, lifetime. The highest wins. A claim is held by an owner, and goes when
the owner does: a film that ends, a script that dies or a world that is left can leave nothing behind.

A blend has a time and a curve for place, turn and lens. Turns go the short way. Angles of view blend as focal lengths,
for an even look. What interrupts a blend starts from a copy of the picture's present camera, so the old one may be
gone. Policies: cut, blend from here, wait, or give way. Curves are named, not functions of a script.

A `CameraShake` has a name, seed, start, time, amplitudes, band, envelope, maybe a place and a reach. Requests are
sorted by rank and name and bounded for each view. Recoil, steps, engines and wind are shakes with other envelopes.

### Views (C3)

`CameraView` (new): a source, a rectangle, a scale and whether the ear may sit there. Two players share one screen with
one each. Exactly one view has the ear. Mirrors and portals take the camera of the view they are seen in, not a global
one. Views of the same world at the same moment share what was gathered.

### Films (C4, C5)

A `CinematicSequence` (new) is a compiled file. A `SequencePlayer` (new) plays it in a world.

- **Time** is whole ticks of a stated fineness, and a picture rate as a fraction (30000/1001), so nothing drifts.
- **Slots** (`Hero`, `Vehicle`) are filled when it is played, so one film fits other heroes. One that is optional and
  missing turns off its track. One that is needed blocks the start before the camera is taken, with a reason.
- **Tracks**: cuts, rig and lens, transform, animation, sound, effect, visible, property, picture event, game event,
  film in a film. Typed: no track for any path and any value.
- **Keys**: step, line, cubic; turns have their own. Found by a cursor, by halves after a seek. Curves share the code of
  animation clips.
- **Which events fire**: forward `(before, now]`, backward `[now, before)`. A range is `[start, end)`, and a loop is
  scanned in two pieces. A seek fires none unless asked. Same moment: by rank of the track, its name, then order.
- **Skip** is its own act and not a fast run: the file says what may be skipped, where it lands, which game events must
  still happen, how the last state looks and whether all players must agree. The server commits, and clients build the
  state of the landing.
- **Sound** is posted with its sample, and a seek cancels what was posted. The game's clock is never bent to suit the
  sound.
- **Effects** have a seed and an age. One that cannot be scrubbed says so.
- **Network**: name and hash of the file, start tick, range, speed, slots, revision. Never a camera each frame. Another
  file under the same name is refused, and the game's camera stays.
- **Files** are checked whole before use: sizes, order, finite numbers, circles, depth. One that fails leaves the last
  good one in place.

```lua
-- all new
local player = Instance.new("SequencePlayer")
player.Sequence = "demoassets/Boss/intro.film"
player:SetBinding("Hero", character)
player.Parent = workspace
player:Play()
player:Seek(3.5)
player:Skip("Fight")

local claim = CameraService:PushCamera(rig, { Priority = 10, Blend = 0.4 })
CameraService:ReleaseCamera(claim)
```

The state has names a script and a test can read: playing, paused, stopped, blocked, missing file, other file, missing
slot, denied. A `SequenceBuffer` (new) lets a script build a film, as `AnimationBuffer` does a clip.

### Studio (C6)

A Sequencer panel: slots and tracks, a strip of shots, keys, curves, events, and faults that lead to the key at fault.
It asks the runtime for every moment and has no second sampler. Undo is by edit of the document. Recording samples the
rig before the picture, drops keys that say nothing within a tolerance and is one undo. Automatic keys write only to
tracks that are armed.

Preview changes no world: a cloned one for what has to run, and the real server only when asked for by name. Scrubbing
never fires a game event. A hidden panel does nothing. A compile that fails keeps the last good picture. It is a
timeline and not a node graph.

### Replay and watching (C7)

A replay restores a snapshot and runs forward from it. Going back is a restore, never a game run in reverse. The camera
of a replay is chosen later and is no part of the recording. Modes: follow, orbit, first person where allowed, fixed,
free inside bounds. The server says whom and what one may watch. A director that picks shots by itself comes after the
modes work by hand: bounded candidates, slack, least time of a shot.

### Lens (C8)

`FocusDistance` (new on `Camera`), `Aperture` (new) and a focus target or ray with follow, which feed the blur. Mirrors,
portals and small views have none unless they ask. Millimetres, sensor size, shift and exposure are L10 and L4 of [look
and light](look-and-light.md). Motion blur, stills and film to files, also in higher quality, are R5 and R6 of [path
light](path-light.md), which read aperture, focus and the place in the film from here.

### Slices

| id | what | done when | command |
|---|---|---|---|
| C1 | rigs, follow moved in from F5, `WorldToViewportPoint` for scripts | the default module's pictures are as before in walking, walls, portals, planets and wormholes. Same path at 30, 60 and 144 frames a second | `just test-pr` |
| C2 | claims, blends, requests for shake, `CameraService` (new) | interrupt, destroy, change world, nest: no claim is left. F5's shake looks as before | `just test-pr` |
| C3 | views, two players on one screen, one ear | two halves with two cameras. Two Studio panels on one world no longer take turns with one camera. A hidden view does no work | `just test-pr` |
| C4 | file, player, slots, cuts, rig and lens tracks, films inside films, events, network, saves | drawing a moment 0, 1 or 100 times leaves the store hash equal. Two clients and a replay commit the same events. Any hostile file is refused. The film of Space Demo runs from a file | `just test-pr` |
| C5 | animation, sound, effect and property tracks; skip, backward | play, loop, seek and skip leave no sound or effect behind. A boss scene: blend to a rail, play, skip with a late joiner, give control back | `just test-pr` |
| C6 | Sequencer | the film of C5 is made, undone, reopened and published without code | `just ui-check`, `just test-pr` |
| C7 | replay and watching, then the director | bookmarks. A seek lands on the same state twice. A watcher gets nothing the server did not grant | `just test-pr` |
| C8 | aperture, focus, focus that follows | near and far focus within a pixel of the lens formula. Off costs nothing | `just test-pr` |

Each needs the one before, but C3 and C8 need only C1, and C7 only C3. One camera that stands still costs no allocation
a frame. A change of window size rebuilds no film and no rig. Work is split over workers only after a measurement shows
where it pays.

### Not doing

- A video editor, grading, playing video files, notation of music.
- Cameras over the network each frame, and going back in time by undoing events.
- Scripts called for each key. A universal track. A node graph in place of the timeline.
- More than one ear.
