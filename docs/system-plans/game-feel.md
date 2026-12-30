# Game feel plan

**Status: proposed.** Branch: new, and it hardens the jump and the camera. Checked against `3894cd540` on 2026-12-31.

Tags: `[C]` read in our code, `[M]` measured, `[U]` asked for, `[W]` from the web, `[G]` a guess with a probe. Rules V1 to V10 are in [video-features.md](video-features.md).

## Goal

Blows stop for a moment, landings squash, late jumps count, the camera floats and hats follow the head, for one hero or
10,000 fighters, from one table that an author fills in `[U]`.

Every limit is a **target**, not a measurement, on the machine and build of V2.

| budget | limit | scene | today |
|---|---|---|---|
| nothing happens | under 0.02 ms, 0 bytes uploaded | 100,000 springs asleep, 10,000 fighters | no such system |
| 1,000 springs awake | 0.05 ms, under 1 MB | one hero and an interface | a tween each |
| 100,000 awake | 1 ms on the workers, 4 MB, and 8 MB a frame to the card if all are drawn | a crowd hit at once | not possible by batch |
| 1,000,000 awake | 6 ms on the workers for values only; 1 ms on the card when drawn, 32 MB on each side | a field of parts | not possible |
| the fight | 1.5 ms a frame added, 1 MB a frame uploaded | 10,000 fighters, 2,000 hits a second | not possible |
| jump forgiveness | under 0.05 us a character step | 300 characters | none |

Past 1,000,000 springs a new batch is refused, and past 4,096 answers a tick the far ones are dropped first; both are
counted and said once in the log. The fight's budget holds only what this plan adds: 300 full `Humanoid`s already cost 1.7
to 1.8 ms a step ([runtime](characters/runtime.md)), so its 10,000 are batch characters.

Real uses: four demos wrote their own shake or springs (K14). Reference: "25 words to
make your AI game look better", from 13:20: camera damping, squash, coyote time, hit stop, painted secondary motion.
Grading, rim light and lenses belong to `docs/system-plans/look-and-light.md` (new).

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | does a hit stop hold only the picture, or the game too? | the picture. A game asks for the deciding kind by name | every hit changes where people stand, and costs a correction on slow lines |
| D2 | late and early jump on for every game, also existing ones? | yes, 0.1 s each. Short jump and corner help stay off | only new places get them, and old games feel stiffer |
| D3 | camera follow with a delay on by default? | no: the default camera stays rigid. One number turns it on | every existing game's camera changes |
| D4 | may a game turn off the limit of three large flashes a second? | no, a player can only make it stricter | games can harm people with photosensitive epilepsy |

Assumed, say if wrong: a stop leaves sound at its pitch, and music never stops. A rigid body is never slowed.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | clocks | `docs/engine/SCRIPT_TIME.md` | three clocks of the world | no thing has its own time `[C]` |
| K2 | animation | `mono.engine/scene/src/characters/Animation.cpp:534` | one delta for all tracks; `AnimationTrack.Speed` | delta by thing |
| K3 | character step | `mono.engine/script/src/CharacterController.cpp:545`, `:787` | the two places that set `DeltaTime`: authority and prediction | both read local time |
| K4 | jump rule | `Motor.luau:62` in `mono.engine/script/defaults/StarterPlayerScripts/PlayerModule/CharacterController/` | jumps only while `Grounded` | late jump |
| K5 | jump wish | `mono.engine/script/src/CharacterController.cpp:590` | consumed every step, also in the air, so an early tap is lost | early jump |
| K6 | jump on the wire | `mono.engine/game/include/engine/game/Play.hpp:237` | says "an edge and not a hold", but `mono.engine/scene/src/characters/LocalIntent.cpp:103` sends true while held | a held bit of its own, and the comment |
| K7 | state row | `mono.engine/scene/include/engine/scene/characters/CharacterState.hpp:45` | `Previous`, `Elapsed`, 2 spare bytes; replicated | the spare bytes hold the early jump |
| K8 | prediction | `mono.client/src/Replicated.cpp:419` | replays up to 32 inputs, numbered by `InputTick`; a correction blends at most 0.25 s, then snaps | nothing |
| K9 | effects | `mono.engine/effects/include/engine/effects/VisualEffects.hpp:88`, `:179` | timed parts, `TimeScale` for each effect, 2,048 placed at once, 32 flashes | played by the answer |
| K10 | particles | `mono.engine/resources/shaders/particle-step.comp:409` and its CPU twin | one delta for all blocks; an emitter's `TimeScale` changes only its rate | delta by block |
| K11 | tweens | `mono.engine/script/src/Tweens.cpp:410` | one record each, by property name | nothing |
| K12 | drawn-only state | `LocalTransparency` in `mono.engine/scene/include/engine/scene/Components.hpp:750`, read by `mono.engine/scene/include/engine/scene/MakeDrawInstance.hpp:65` | a local row, never saved or sent | the pattern to copy |
| K13 | bone springs | `StepSpringBones` in `mono.engine/scene/src/deform/BoneControllers.cpp:565` | chains with colliders; serial, a `std::map` of state, vectors made each frame | columns |
| K14 | home-made feel | `builtin_demos/Orrery/libraries/OrreryShow/Stage.luau:52`, the same in Concert, IceThrone, Rally | shake and springs in scripts | use the engine's |
| K15 | default camera | `mono.engine/script/defaults/StarterPlayerScripts/PlayerModule/CameraController.luau:516` | rigid follow; only the wall arm is smoothed; no shake | follow, dead zone, look ahead, shake |
| K16 | tiers | `mono.engine/scene/include/engine/scene/characters/Fidelity.hpp:98` | 25, 50, 100 m with 3 m of slack; damage holds Full for 2 s; authority only. `CharacterPoseCadence` answers on a client | read, not changed |
| K17 | instance | `mono.engine/resources/shaders/instance.glsl:153` | 80 bytes; its scale is applied after the skin, and may be uneven | nothing |
| K18 | player's comfort | `Accessibility` in `mono.engine/inputactions/include/engine/inputactions/Profile.hpp:52` | `RumbleStrength` only | shake, flashes, camera motion |
| K19 | paint to weights | `MaskService:SamplePoints` ([masks](../engine/SURFACE_MASKS.md)), `EditableMesh:SetVertexSkin` | a mask read at a list of points; 4 influences a vertex | weights in a batch |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | do culling and shadow boxes grow with a drawn scale? | a stretched body could vanish at the edge | one part drawn at 3 times its length, half outside the view, in F3 | if not, the box takes the largest scale of the kind | open |
| U2 | what does one exact spring step cost in columns? | the size table | `just bench suite.engine.feel.springs` (new) at the three sizes | over 6 ms for 1,000,000: values are worked out only when read | rough: 3.6 ms on one thread for 1,000,000 of 3 axes in numpy, on a busy machine `[M]` |
| U3 | how often do server and client disagree on a deciding stop? | each tick apart moves a runner 0.27 m | F2 at 0, 100 and 250 ms with 2 % loss | over 1 snap in 100 stops: the deciding kind stays marked experimental | open |
| U4 | do ray traced pictures use the drawn row? | reflections must squash too | one squashed part beside a mirror, F3 | if not, the pass reads the same row | open |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| map | `LocalTime` (new) | animation, effects, particles, springs | seconds since last step, by thing | `scene` | start of the pose stage | world time |
| join | deciding stop | character step, prediction | one replicated row | the server | tick | the client keeps walking, and is corrected |
| map | state changes, falls of `Health` | `Jump`, `Land`, `Hurt` | the same events on every machine | `scene` | after the character step | no answer |
| join | server script | clients that hold the target | answers of 28 bytes, 256 a packet | [replication](replication.md) | tick, bounded | dropped past 0.25 s: an old hit is not shown |
| map | answer | [VFX](vfx-system.md) | which `VisualEffect`, point, direction, strength | `effects` | frame | the rest still plays |
| map | answer | `PlayRumble`, later `PlayHaptic` of [body haptics](body-haptics.md) | strength, seconds | `inputactions` | frame | nil, quiet |
| map | answer | `CameraShake` of [cameras](camera-and-cinematics.md) | trauma to add, direction, seed | that plan owns rigs and the request; this plan gives the maths | frame | K15 holds it until that plan's phase 2 |
| map | player's rows | shake, flash, camera motion | 3 numbers, applied last | `PlayerSettings` of the [escape menu](escape-menu.md), drawn beside K18 | on change | full shake, flash limit on |

Not touched: the [rigid solver](physics-expansion.md), [rollback](network-sim-and-multiplayer.md), the sound graph, IK and
[pose blending](characters/animation.md). Only profiles are saved.

## Model

**Rule:** an event writes one record, and the picture is worked out from that record and the time since. Only a stop marked
as deciding and the jump numbers enter the tick.

```text
event (land, hit, fire)          FeelProfile: a table of answers
        \________________________________/
                        |  one batch for each name
   stop    squash, flash, kick    effect, rumble    shake
     |            |                    |              |
 LocalTime    springs (columns)   VisualEffect     camera
     \____________|____________________/              |
              drawn pose                 player's limits, last
```

**Local time.** A row on a character, projectile, effect or group; a thing uses the nearest row above it. It holds a scale of
0 to 4 and at most one stop: start tick, hold, ease and scale. Local time is a closed form S(t), and a step's delta is
S(t1) - S(t0), so a tier that steps every 8 ticks loses nothing. A stronger stop replaces a weaker one; they never add up,
and last at most 0.25 s.

**Two kinds of stop.**

- *Shown* (default): pose, effects and springs hold, and the root walks on. The drawn body stays where it was hit, at most 0.3 m behind (0.08 s at full walk speed would be 1.3 m), and catches up during the ease. No state changes.
- *Deciding*: a server row. At scale 0 the character step is skipped and a jump is remembered. For a player's hero it counts `InputTick` (K8), so replay gives the same path. A client may predict a stop that it caused in the same input. The server never takes a stop from a client, so nobody can hang in the air.

A rigid body keeps the world's time: touching bodies with two clocks have no common step. A stop on one is shown only, and
says so once.

**Answers.** `FeelProfile` (new) holds one `FeelResponse` (new) for each name: stop, squash (axis, strength), flash colour,
trauma, rumble, and an `Effect` that names a `VisualEffect` for particles, light and sound. Squash scales by s along the axis
and by 1/sqrt(s) across it, so volume is kept. It turns about the feet; each limb scales along its
own axes, which is not exact for a bent limb. The shipped `Default` profile is an ordinary document (V7).

**Springs.** A row is value, speed, goal and a kind (frequency, damping). A step multiplies by the kind's exact 2 by 2 matrix
for that delta, so 30 and 144 frames a second give one curve: 7 or 120 steps to the same moment agree to 1e-17 `[M]`. The
closed form scrubs in Studio and runs on the card. A row sleeps when what is left is under 0.2 % of its kick: 0.47 s at 6 Hz
and damping 0.35 `[M]`. Results go to `ShownPose` (new), a local row like K12: offset, scale, tint. `Transform` is never written.

**Jump.** Each side works it out from its own rows; a client still sends only a direction and a jump, so a cheat gains no more than
the numbers give everybody.

| `Humanoid` number | default | rule |
|---|---|---|
| `JumpGrace` (new) | 0.1 s, 0 to 0.5 | jump allowed in `Freefall` when `Previous` was neither a jump nor a climb and `Elapsed` is less. No new state |
| `JumpMemory` (new) | 0.1 s, 0 to 0.5 | an early press waits in the 2 spare bytes of K7, cleared by the jump |
| `JumpReleaseGravity` (new) | 1, 1 to 5 | gravity times this while rising with the key up; needs the held bit of K6 |
| `CornerHelp` (new) | 0 m, up to 0.3 | a head that clips a corner is moved aside by at most this |

**Camera.** Follow is the exact answer to a goal that moves evenly within the frame: at 16 m/s and rate 8 it trails 2.0 m at any
frame rate, where the common lerp trails 1.75 m at 30 and 1.95 m at 144 `[M]`. A dead zone and look ahead (seconds of the
hero's speed) move the goal, not the camera. Shake is trauma squared `[W]` times smooth noise from a seed and the time,
turning more than moving, with trauma falling evenly. Teleports and wormholes reset it.

**Secondary motion by paint.** A painted region is a *follower bone*, its mask is the skin weight: blending by a mask is what skinning
does. So any mesh gets it with no new shader, in every pass. Up to 4 regions a mesh; the
weakest of a vertex's influences gives way. `SpringBoneController` stays for chains that must touch colliders.

**Near and far (V9).** The tier is read when an answer starts, and kept to its end. Strength fades over the last 5 m before a border.

| tier | plays |
|---|---|
| Full | all |
| Reduced | all, effect at half the particles, followers at the pose cadence |
| Coarse | flash and stop; followers rest |
| Dormant | nothing |

**Comfort.** The player's row is the last factor: camera shake 0 to 100 %, camera motion (follow, look ahead) 0 to 100 %, flashes on or
off. The limiter counts flashes that cover over 2.8 % of the
picture (a quarter of a 341 by 256 block at 1024 by 768 `[W]`) and lets three begin in any second. The fourth is drawn
as a steady tint.

### What a script writes

```lua
local Feel = game:GetService("FeelService")
Feel:Play(enemy, "Hit", { Point = p, Direction = d, Strength = 0.8, Except = attacker })
Feel:PlayBatch("Hit", targets, records)        -- 28 bytes each
Feel:Stop(hero, { Hold = 0.08, Ease = 0.05, Decides = true })
Feel:SetTimeScale(projectiles, 0.25)           -- a group

local springs = Feel:CreateSprings({ Targets = parts, Channel = "Scale", Frequency = 6, Damping = 0.35 })
springs:Kick(speeds, 0, #parts)                -- a buffer in
springs:SetGoals(goals)
springs:Read(values)                           -- a buffer out

Feel:SetStep("Hit", function(records, count) end) -- once a batch, 0.5 ms, may change strength

humanoid.JumpGrace = 0.12
workspace.CurrentCamera:SetAttribute("FollowTime", 0.12) -- until the camera plan's rigs exist
```

`FeelService` (new) is the one door. A step that runs over its time is skipped for that frame, counted and named in the log.

### In Studio

A Feel panel in the manner of `mono.studio/src/EffectTimeline.cpp`: a row for each name, each value with its slider, and the
curves of stop, squash and shake above one time line. Dragging the line shows the model at that moment, forwards and
backwards, without running the world. Painting a region
uses the brush of `mono.studio/src/SurfaceMaskPanel.cpp`, and Bake writes the weights as one undo step.

## Placement

New module `mono.engine/feel/` (new), above `scene` and `effects`: answers and springs. `LocalTime` and `ShownPose` live in `scene`.

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| shown stop, scale | CPU row | `Play`, `Stop` | none | shown |
| deciding stop | replicated row | the server | about 16 B a stop, on the network | decides |
| springs, 32 B | CPU columns; a copy on the card from F7 | kick, goal, wake | 600 fighters awake, 6 limbs, 80 B: 288 KB | shown |
| followers | palette joints, 28 B | the pose stage | 4 for each of 10,000: 1.1 MB if all are awake, so tiers halve it | shown |
| answers | bounded list of a tick | the caller | 2,000 a second at 28 B: 56 KB/s to a client | shown |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| deciding stops, jump | character step, authority and prediction | nothing | a character |
| springs, local time | workers, frame | pose stage | 4,096 rows |
| camera follow, shake | frame, before the view is built | drawn root | one |
| 1,000,000 drawn springs (F7; 80 MB a frame if uploaded) | one dispatch | kicks uploaded | 64 rows |

Workers write only their own rows.

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `feel.answers`, `feel.dropped` (new) | after the batch | rows a tick | bounds |
| `feel.springs.awake`, `feel.springs.step` (new) | spring stage | rows, ms | sleep, cost |
| `feel.upload` (new) | instance upload | bytes a frame | V3 |
| `feel.stops.corrected` (new) | position correction, K8 | count | U3 |
| `feel.flashes.held` (new) | flash limiter | count | D4 |

Off: one branch on an empty list. Records (target, name, tier, time) are a `feel` family of [engine hooks](engine-hooks.md) in `docs/hooks.toml`, off by default. Print with `just bench demo.feelfight` (new).

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| K13 step and its maps | modernise to columns | the same pose within 1 mm on the deform suite | F6 |
| shake and springs of the four demos (K14) | replace | films before and after, judged side by side | F8 |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| F1 | springs on parts and values, `ShownPose`, sleep | P1: values at 0.5 s are equal within 1e-5 at 30, 60, 144 steps a second. P2: 0 rows and 0 bytes 1 s after a kick at 6 Hz | `just bench suite.engine.feel.springs` | 1 ms at 100,000 | over 3 ms after two tries |
| F2 | local time, both stops | P3: the state hash is equal at 1, 3 and all workers, and with shown stops on or off. P4: a stop of 0.1 s at 100 ms delay gives at most 1 snap in 100 stops | `just determinism`, `just test-pr` | 0.02 ms with no stop | U3 fails: ship the shown kind |
| F3 | profiles, `FeelService`, replication, comfort rows, flash limit | P5: one `Hit` starts all 6 parts in the same frame. P6: of 10 large flashes in a second 3 are drawn. P7: shake at 0 % moves the camera 0 mm | `just test-pr`, `just client-smoke` | 0.2 ms for 100 answers | a second kind of timeline appears |
| F4 | jump numbers | P8: a jump 5 ticks after an edge works and 7 ticks after fails, the same on server and client. P9: a client that sends jump each tick is never higher than one honest jump | `just sims-test`, `just test-pr` | 0.05 us a step | corrections rise by over 1 % |
| F5 | camera follow, dead zone, look ahead, shake; Studio panel | P10: the trail at 16 m/s is 2.0 m within 1 cm at 30, 60 and 144. P11: scrubbing to a time twice gives equal pictures | `just ui-check`, `just test-pr` | 0.05 ms | the camera plan's phase 1 lands first: move into it |
| F6 | painted followers, K13 in columns | P12: weights of each vertex sum to 1. P13: 10,000 hats under 1 ms, 0 when still | `just sims-test`, `just bench demo.feelfight` | 1.1 MB a frame | another influence is needed |
| F7 | the fight, tiers, springs on the card | P14: 10,000 fighters and 2,000 hits a second add under 1.5 ms. P15: 1,000,000 kicked springs under 1 ms on the card | `just bench demo.feelfight` | 1 MB a frame | F1 already meets the fight: drop the card part |
| F8 | three rounds of optimisation, demos moved over | P16: each round has a number before and after | `just bench @big` | no world slower by over 1 % | a round gains under 3 % |

F1, F2, F3 follow each other; F4 and F5 stand alone; F6 needs F1; F7 needs F3.

The visible scene is a new demo, FeelFight. Actors: a hero with a hat and ears, a dummy, a ledge, a low corner, a crowd
of 10 to 10,000. Settings: stop 0 to 0.25 s, squash 0.5 to 1.5, spring 1 to 12 Hz, damping 0.1 to 1, follow 0 to 0.5 s,
trauma 0 to 1. Walk: run off the ledge and jump late; land; strike the dummy at three strengths; set shake to 0 and strike
again; raise the crowd to 10,000 and walk from 5 m to 120 m away.

## Not doing

- Rollback of a whole match, time that runs backwards, a deciding stop for rigid bodies, water or cloth.
- A node graph for answers: it is a table. Effects have their graph.
- An unreliable script event. Answers use a bounded list of their own.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| spring step by speed then place | peak 0.016 at 30 frames a second, 0.044 at 60, 0.057 at 144, exact 0.067 `[M]` | a kick would look four times weaker on a slow machine | never |
| a compute stage for each soft mesh | a dispatch a part | cost follows instances, against V1 | one large creature |

## Sources

Ideas only, no code taken.

- Exact springs, and the lerp that depends on the frame rate: https://theorangeduck.com/page/spring-roll-call and https://gamedeveloper.com/programming/improved-lerp-smoothing-
- Shake by noise: https://gamedeveloper.com/programming/video-sprucing-up-cameras-with-math. Trauma squared was read only second hand: https://community.gamedev.tv/t/enhanced-camera-shake-with-perlin-noise/204230
- Both fighters stop, longer for a stronger blow: https://www.ssbwiki.com/Hitlag
- Flashes: https://www.w3.org/WAI/WCAG22/Understanding/three-flashes-or-below-threshold.html
- Consoles ask for a switch or slider for shake: https://learn.microsoft.com/en-us/gaming/accessibility/xbox-accessibility-guidelines/117
- No source was found on hit stop under server authority: D1 is our own reasoning, which U3 tests.
