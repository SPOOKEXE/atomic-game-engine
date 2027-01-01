# Wormholes plan

Replace planar portals with spherical wormhole mouths. A planar portal cuts a
body on a zero-thickness plane, so every pass (opaque, shadow, transparent,
particles, physics, camera) must agree on that plane to the pixel. That is the
source of the seam bugs in [`portals.md`](portals.md). A wormhole has no plane:
the transition is a volume (the throat), light bends smoothly through it, and a
body is in one place at a time.

Reference: "What would a wormhole look like in real life" (4D spatial model,
smooth union of two 3D planes and an extruded sphere, rays follow geodesics).

## Model

- A `Wormhole` joins mouth A and mouth B. Each mouth is a sphere with throat
  radius `a` and lens radius `R` (about `3a`). Outside `R` space is flat.
- Space near a mouth is spherically symmetric. Use the Ellis profile
  `r(l) = sqrt(a^2 + l^2)`, `l` in `(-inf, inf)`, `l < 0` is side A, `l > 0` is
  side B. `L` (throat length) is an optional flat stretch at `l = 0`.
- One scalar `l` per point replaces the seam plane. `l = 0` is the throat
  centre and the only authority boundary.
- Orientation: mouth B carries the rotation and uniform scale that mouth A's
  directions map through. Same `destination * source^-1` convention as
  `scene::PortalTransform`, applied to directions and to positions at `|l| = R`.

## Light (the lens table)

By symmetry a ray stays in the plane through the eye, the mouth centre and the
ray direction. So one 2D table covers every ray:

- Input: eye coordinate `l_eye` and the angle `theta` between the ray and the
  direction to the mouth centre.
- Output: exit side, exit angle `phi` in the same plane, and travel distance.
  Rays that orbit the photon sphere at `l = 0` past a turn limit return black,
  which is the dark ring in the video.

Integrate the geodesics once on the CPU per `(a, L)` shape (RK4 on the Ellis
equations, deterministic doubles), store as an RGBA16F texture, about 512 x 512.
Inside and outside the throat use the same table, because `l_eye` is an input.

## Mouth shapes

The mouth is any 3D shape with a signed distance function, same as the video's
torus example. Space is the 4D surface `smooth_union(planeA, planeB,
extrude_w(shape, h))`: world A at `w = -h`, world B at `w = +h`, the extruded
shape is the throat. `l` generalises to `w`, so `w = 0` is still the authority
boundary.

| Shape | SDF | Look |
|---|---|---|
| Sphere | sphere | Classic lens, enter from any side |
| Circle | thin cylinder (disc) | Round doorway with lensed rim |
| Square | thin box | Square doorway with lensed rim |
| Triangle | thin triangular prism | Triangular doorway |
| Ring | torus | Hole in the middle stays flat space |
| Box, cylinder, prism | thick versions | Solid shapes you walk into |

Thin shapes give flat doorways: the face of the opening is nearly flat, and
only the rim bends light. This is what replaces flat planar portals, so "room
bigger on the inside" still works with a square mouth in a wall. The union
radius (`k`) sets how soft the rim is. Shape, size, `h` and `k` are authored on
the `Wormhole` component; the shape is one enum plus a size vector, not
arbitrary meshes.

The sphere keeps the lens table fast path. Every other shape breaks the
symmetry the table needs, so it uses the march below.

## Throat tuning

Three authored numbers set how big the inside is, independent of the mouth
shape and size:

- `Depth` (`h`): half-length of the throat along `w`, read up to 10 studs. Large gives the long tunnel
  with repeating worlds. Tiny gives a gap you only see at grazing angles.
- `Squash`: scale of the throat cross-section against the mouth. Below 1 the
  throat pinches in the middle (hourglass), above 1 it bulges.
- `Softness` (`k`): smooth-union radius at both rims. Near 0 the rim is a hard
  edge, so the lens ring is thin.

`Depth` and `Softness` near 0 with `Squash` 1 looks like a flat portal but is
still a volume: rays and riders still pass through `w = 0`, so there is no
plane to disagree on. Limits that keep it stable:

- March in throat-local units scaled by `h`, so step size and the projection
  tolerance shrink with the throat. Floor `h` at 1 mm.
- Riders cross a tiny throat in one tick. The integrator substeps by `h`, not
  by frame time, and the authority band around `w = 0` scales with `h`.
- All three are animatable at runtime (a mouth that opens, a throat that
  stretches). A change while riders are inside rescales their `w` so they
  keep the same fraction of the way through.

## Light (shape march)

Per pixel inside the mouth's screen bounds, march the ray on the 4D surface the
way the video does: step along the velocity, project back onto the surface with
the SDF gradient, project velocity onto the tangent space and renormalise. Exit
when the ray is back on a flat plane outside the lens bounds; `w` sign picks
cube A or cube B, the 4D velocity maps back to a 3D direction.

- Step size from the SDF distance to the rim, so flat stretches take big steps.
- Step cap per pixel: 96, rising to 512 for a throat long against its mouth. A
  ray that runs out shows the world it was heading into.
- Same integrator in a CPU library (doubles) for tests and for riders.
- Cost scales with mouth screen area. Budget the step cap with the mouth count.
- Rays march at half resolution. A pixel blends its four exits where they
  agree within 0.25 degrees (however many steps they took), blends four
  shaded exits where any is scattered (lost or past a third of the cap), and
  marches its own ray elsewhere: four rays across the pixel with the eye in
  a throat, so the seam between the worlds is not stepped.


1. Capture an environment cube at each mouth centre, per side: cube A sees
   world A from mouth A, cube B sees world B from mouth B. Use the existing
   capture and cross-world image runtime (`render/src/portal/PortalImage*`,
   `SurfaceCapturePlan`) with a cube target instead of a pane target.
   Wormhole interiors are excluded from their own cube.
2. Draw each mouth as a sphere proxy of radius `R`, back faces with depth test
   off when the eye is inside `R`. The fragment shader builds the eye ray,
   reads the lens table, rotates the exit direction back into 3D, and samples
   cube A or cube B. Far field (`theta` small enough to miss the lens) is
   identity, so the proxy edge blends to nothing. An exit whose parallax
   point (step 4) the lit frame shows, on screen at the frame's depth there,
   shows the frame at that point instead of the cube, so the lens bends the
   scene the eye sees and no second image of it, seen from the mouth centre,
   is blended in. A sphere exit on the drawn side fades to the scene under
   the pixel between 4 and 0.5 degrees of bend, eased in from the rider
   release radius to `R`, by reading the frame between that point and the
   pixel, so neither the lens edge nor the eye leaving `R` shows a step.
3. Depth: write the proxy depth only where the ray exits on the far side; the
   near side keeps scene depth so objects in front of the mouth still occlude.
   A pixel keeps the scene when its geometry is nearer than where the ray can
   first bend: the lens sphere for a sphere mouth, and for a marched shape the
   first point within `Softness` plus `Depth` of the shape, found by sphere
   tracing its distance field. A body in front of a doorway sits inside the
   lens sphere but short of the opening, and stays in front of the view.
4. Parallax: a cube is exact only for things far from the mouth. A depth cube
   and a search along each exit line (Illinois regula falsi, up to ten depth
   reads) find what the line meets within 6 `R`, or 48 `R` with the eye
   inside the lens or a throat, where the cube fills the view from up to `R`
   off its centre and a nearer limit misplaces the room's far walls. A wall
   seen edge-on from the mouth centre needs about ten; four left it bent
   into arcs. Where the cube's depth steps around the result (a silhouette,
   behind which the cube saw nothing), the sample moves to the side that saw
   farthest, so the hidden background is not filled with the object's
   smeared edge.
5. Budget: cube face size from the view's angular resolution (a doorway shows
   its cube at one screen pixel per pixel angle), capped at 512 and by the
   mouth's screen extent; update rate by distance; a cap on live mouths. Past
   the texel budget the largest faces halve first, so mouths at one distance
   share it evenly.
6. Flat doorways: a thin mouth whose size, depth and softness along its normal
   are within 5% of the opening's inner radius, at squash 1 and with both
   mouths in one world, bends nothing the eye can see (`IsFlatDoorway`). It is
   drawn as a hole and skips steps 2 and 4: the world past the partner is
   drawn from the eye carried through the doorway, with the near plane on the
   partner's plane (`ViewThroughDoorway`), and shown inside the opening. A cube
   lacks every side the mouth's centre cannot see, which put streaks beside a
   pillar behind a door and moved them with the eye. The cubes of a flat
   doorway stay at the smallest face and only give its ambient light.
7. Particles, beams and trails are drawn into the cubes and into the picture of a flat doorway,
   after what is solid there. So snow or sparks behind a mouth are seen through it.

In raster frames shadows and lights do not cross; [traced frames](light-through-things.md) carry
bounced light through. A mouth can emit an ambient term sampled from
the far cube's low mip, which replaces the seam light and beam shadow work. All
of it is added to the scene before any mouth is drawn, so the light of mouths
side by side on one wall adds up.
Cubes take that term too, so the ground around a mouth seen through another
mouth is lit as the view lights it; a cross-world mouth's cube faces arrive
with their linear depth, so the near world's light lights the far floor
around the far mouth (`WormholeLightWorlds.luau`).

## Bodies and traversal

- A body whose reference point enters the lens bounds becomes a throat rider.
  Its physics body is parked (kinematic, no contacts) and its reference point
  moves on the 4D surface with the same integrator light uses, carrying its
  speed. So a body goes where the image showed it would go. Rider-rider
  contact is not supported.
- Thin-shape mouths: the solid frame around the opening is a normal collider in
  each world. Only the opening makes riders.
- A part halfway through a doorway (thin shapes, both mouths in one world) that
  is no rider, such as an anchored part, is drawn at both mouths: a twin row
  (`AppendDoorwayTwins`) stands at the partner, and the lens takes both from the
  doorway layer. It is drawing only; the twin has no collider.
- Nothing is split. Observers see a rider through the lens: draw it at its
  lens-mapped apparent position with the table's magnification, so it shrinks
  toward the throat like the video's flyby. The rider is drawn once, with one
  pose.
- At `l = 0` authority moves with the existing Offer, Ready, Commit, Done,
  Cancel protocol (`script/src/PortalTransfer.cpp`). Reversal before Commit
  cancels; reversal after Commit is a new crossing back. Hysteresis is a band
  around `l = 0`, not a plane.
- At `|l| = R` on the far side the rider is placed in world B through the mouth
  transform, its physics body unparked with mapped linear and angular velocity.
- Camera: the eye has its own `l_eye`. Inside `R` the whole frame is the lens
  pass, so there is no camera route switch to pop.
- A rider's character is not stepped while parked, and the ticks it rode are
  not owed: its first step out covers one tick.
- A connected client predicts its own character through a throat with the
  same rider rules (`physics::StepPredictedThroat`, `CapturePredictedThroat`),
  seeded from the authority's `WormholeRiding` at each reconcile, held at a
  stand-in's edge until the handoff, and drawn and turned from its prediction
  (`mono.client/AGENTS.md`).

## What is kept

- Transfer protocol, incarnation fencing, `BodyKey`, and the fenced handoff,
  journal recovery, exact-once input and per-client render readiness of
  `portals.md`. Interest uses a sphere around each mouth instead of an
  aperture frustum.
- Cross-world capture transport, image runtime, readiness and prewarm.
- Mirrors. They still use the planar surface path.

## What is deleted

Deleted in phase 6. A saved `Portal` is skipped on load with a logged message.

- `SeamCut`, seam-plane discard in opaque and shadow, oblique near clipping.
- Body draw splitting (`PortalGeometryDraw.cpp` `FarHalfOfRow`).
- Static contact proxies (`physics/src/Portals.cpp`), copied islands
  (`PortalIsland.cpp`, `PortalIslandScene.cpp`, `PortalSeamCoordinator.cpp`
  seam solve parts).
- `PortalEyeHandoff`, camera portal routing, beam shadows, seam light,
  particles and ribbons across a seam.
- The four-condition contract and the sub-pixel seam acceptance in
  `portals.md`, which now covers only the transfer protocol.
- The `Portal` component and class, `GatherPortalSeams`, pane capture
  (`PortalNodes`, `SurfaceCaptureKind::Portal`), the retained-body eye
  composition and the cross-world shadow transport.

## Phases

Each phase ships with the system working.

1. Lens table: integrator, texture bake, tests (far field is identity, A to B
   symmetry, energy along a ray, photon sphere orbit count).
2. Same-world `Wormhole` component and sphere proxy pass with live cubes.
   Planar `Portal` stays untouched. Image checks against a reference ray march.
3. Shape march: 4D SDF library (sphere, disc, box, prism, torus), CPU and
   shader integrators, `Depth`, `Squash` and `Softness`, image checks per
   shape. `WormholeLab.luau` lands here. Square doorway in a wall is the
   gate for deleting planar portals later.
4. Throat riders and traversal for the local player, same world, every shape.
5. Cross-world: cubes over the image runtime, transfer protocol at `l = 0`,
   remote observers.
6. Port demos (`PortalSeam.luau`, `ImmersivePortals.luau`, Tunnels) to
   wormholes, then delete the planar portal path listed above. Done:
   `WormholeDoors.luau` and `WormholeLight.luau` added, Tunnels, Hallway,
   Portals-1-world, NonEuclidean, CrossWorldSeam and ImmersivePortals ported,
   the seam demos dropped.
7. Parallax correction, mouth ambient light, moving mouths.

## Tests

One CPU geodesic library is the reference. Everything else is checked against
it, so a test failure points at one layer.

Geometry (`mono.engine`, fast, no GPU):

| Test | Assertion |
|---|---|
| Far field | Ray that misses the lens bounds exits unchanged |
| Symmetry | A to B then B to A returns the start ray within 1e-9 |
| Straight through the centre | Exits on the axis, every shape |
| Speed | Ray and rider speed are constant along the march |
| Lens table vs march (sphere) | Mean exit-direction error under 0.1 degree |
| Tiny throat sweep | `h` from 1 m to 1 mm: no NaN, side choice stable, error bounded |
| Squash and softness sweep | Exit direction is continuous as each parameter moves |
| Live rescale | Rider keeps its fraction of the way through |

Render (image checks, existing `ImageChecks` harness):

| Test | Assertion |
|---|---|
| Shader vs CPU | Read back exit direction per pixel for each shape; under 0.1 degree |
| Golden views | Checker worlds A and B, one view per shape, outside, rim and inside |
| No seam | Square doorway with `h` 1 mm vs flat reference: no gap row, no duplicate row. Passes: 1339 seam pixels, 0 gap, 0 duplicate; 98.3% of the opening matches the reference |
| Occlusion | Object in front of the mouth stays in front |

Traversal and network:

| Test | Assertion |
|---|---|
| Walk through each shape | One authority change; eye frame has no pop (frame-to-frame diff bound) |
| Jump or fall into a mouth | `physics` character jumping through an 8 stud wall doorway at three take-off points, character dropped into a floor-facing disc (from rest and drifting) | Pass | Pass | Pass | Pass |
| Camera arm into a mouth | `physics` poppercam cast through the throat: a wall behind mouth A does not pull the arm in, one in front does, one past mouth B does by the length along the throat, and an eye parked in the throat behind a wall at B's face follows the wall out as it slides away | Pass | Pass | Pass | Pass |
| Carried eye flights (GPU, real mouths, `physics` carrying the eye, closed card rooms) | `render` Studio eye through every shape (no black or non-finite pixels, worst pop, plain-scene match after B); follow camera swept through a doorway | Pass, pop 0.04 to 0.97 | Pass, no picture | Pass, no picture | Pass, pop 0.21 to 2.51 |
| Stop at `w = 0`, turn around | One cancel before Commit, a new crossing after |
| Fast body through a 1 mm throat | Arrives on side B, mapped velocity matches |
| Hit the thin frame | Bounces, never becomes a rider |
| Observer watches a rider | One drawn copy, never two |
| Client predicts its walk through a throat | Reconciles move the prediction under 0.1 studs and the drawn pose not at all; drawn once; held at a cross-world handoff |
| Cross-world at 30, 60, 144, 240 FPS; 0 to 300 ms RTT; loss and reorder | Same fences as `portals.md`; pass (`script/tests/WormholeTransfer.cpp`) |

Cost: release build at 4K with 4 visible mouths of mixed shape, record march
steps per pixel, lens pass time and cube update time. A gate, not a smoke test.
`just bench suite.engine.render.bench.wormholes` (bench preset, RTX 4090, sphere, square doorway,
torus and squashed cylinder, 4.9M of 8.3M pixels lensed). The gate is a lens
pass under 4 ms.

| Build | Steps per lensed pixel | Lens pass | Cube update |
|---|---|---|---|
| Full-resolution march, 3 corner rays where the throat speckles | 7.79 | 43.6 ms | 0.43 ms |
| Half-resolution march with blended exits | 5.64 | 3.6 to 3.8 ms | 0.16 to 0.24 ms |
| With parallax cube-depth reads and the smooth mouth light (2026-12-04) | 5.64 | 3.2 ms | 0.14 ms |
| Ten-read parallax search, faces up to 512 (2026-12-04) | 5.64 | 3.2 ms | 0.18 ms |
| Sphere scene fade and parallax depth edge reads (2026-12-04) | 5.64 | 3.2 to 3.7 ms | 0.18 to 0.20 ms |

Where the 43.6 ms went: the corner rays 35 ms, the march 8.6 ms, the ambient
light under 0.5 ms (but its sphere-sized scissor ran the march shader over
the whole screen per mouth). What took it down, in order: corner rays
replaced by blending four shaded half-resolution exits, the half-resolution
exit pass, analytic surface gradients (the normal and Newton slope from one
evaluation instead of 8 and 2), `-O` on the lens shader, the ambient light in
its own light shader, and skipping pixels a nearer mouth's lens covers.
Steps per pixel count each 2x2 block's half-resolution ray once, plus every
pixel that marched its own ray.

Kept exits (2026-12-18). The half-resolution exits read only the pass
uniforms (camera, mouth, shape), plus the scene depth where a sphere mouth
drawn later covers the lens. Each marched mouth now has its own exit texture
per viewport, sized to the texels its lens covers. A frame whose exit pass
would get the same uniforms over the same texels, with no cover, keeps the
last exits. It does not march them again or break the output pass around
them (`render.wormhole.exits_kept`). Release build, 1280x720, RTX 4090, demo
camera scripts, 5 s each, one binary with keeping switched off and on in turn:

| Demo | `wormholes` GPU ms, marched again | kept |
|---|---|---|
| WormholeBalls (four marched mouths, inset view) | 1.67 | 0.26 |
| WormholeHub (three box mouths) | 0.93 | 0.17 |

More is saved than the exit pass costs alone (0.68 ms in WormholeBalls,
from extra pass marks), because each re-marched mouth also closed and
reopened the output pass, and the full-resolution draw waited on it. A moving
camera or mouth marches each frame as before (WormholeFlythrough, about
1.0 ms). Captures (`capture-wormholes.sh`) are bit-identical with keeping on
and off. `render` test "a still camera on a still marched mouth keeps its
exits" checks that the kept exits match freshly marched ones, and that a
camera or mouth move marches again.

The CPU `wormholes` span has child spans: `wormhole.cube` (one per cube
capture), `wormhole.cube-light`, `wormhole.doorway-bodies`,
`wormhole.body-layer`, `wormhole.lens` and, inside it, `wormhole.far-world`.
In WormholeDoors (release, 1280x720, loaded machine) the span is 0.43 ms. Of
that, the cube captures take 0.10 ms (3.5 a frame, most of it recording each
face's world draws), the lens 0.10 ms (0.04 of it the far worlds behind the
flat doorways), the cube light 0.06 ms and the doorway bodies 0.016 ms. The
doorway bodies are now marked only for a cube captured that frame and a drawn
mouth's partner. Before, every live mouth was marked every frame, measured at
0.07 ms with timers in the same demo. Captures are unchanged.

Refused: skipping the cube light for cubes whose level 0 no lens shows (flat
doorways, pairs kept for their light). The mouth light reads level 0, not the
low mips its comments name. `SurfaceSampler` has `max_lod` 0, so every
`textureLod` level clamps to 0, and the mipmaps generated after each capture
are never read. Making the light read the mips it was built for changes the
light, so the change is not made here. Until then, `SDL_GenerateMipmapsForGPUTexture`
on each cube is work that changes no pixel.

## Demos

Each demo is a Luau scene with a client camera script, and doubles as a capture
scene for the render tests.

- `WormholeLab.luau`: one mouth, every shape on a key, sliders for `Depth`,
  `Squash`, `Softness` and size. Checker world on each side so the bend reads.
- `WormholeFlythrough.luau`: scripted camera flies into a long sphere throat,
  stops at the middle and looks sideways (the video's repeating worlds shot).
- `WormholeDoors.luau`: square, circle and triangle doors in walls with tiny
  throats; a room bigger on the inside; a hallway that turns five right angles.
  Replaces `PortalSeam.luau` and `ImmersivePortals.luau`.
- `WormholeBalls.luau`: physics balls rolled through every shape at many
  speeds, some hitting frames, counted on arrival. Its client script shows room
  A full screen and room B's arrival row in an inset (a `ViewportFrame` holding
  a copy of room B and the balls in it), so a ball is seen going in and coming
  out at once. Balls live 12 seconds, so the slowest is seen rolling on past
  mouth B.
- `WormholeWorlds.luau`: cross-world mouth between two servers, remote player
  walks through while another watches.
- `WormholeLightWorlds.luau`: `WormholeLight.luau` across two worlds; the near
  room's lamp lights the far floor around the far mouth.
- `WormholeBreath.luau`: a mouth that opens from a point, a throat that
  stretches and pinches while a player stands inside.

Every doorway a player can walk leaves room for a character (four wide at its
arms, five tall); a circle door sinks below the floor so its frame does not
narrow to a point at the feet.
`mono.complexsims/suites/physics/tests/Wormholes.cpp` walks a character through each demo's doorway.

`scripts/demos/capture-wormholes.sh` captures fixed views from these scenes and
compares them with the PNG goldens in `scripts/demos/goldens/wormholes`
(`SEED=1` writes new ones).

## Acceptance

All tests above pass at 30, 60, 144 and 240 FPS. The square doorway with a 1 mm
throat passes the no-seam check before planar portals are deleted.

Each tick-rate dependent test takes its rate from a Catch2 generator and gives
its durations in seconds. Results on 2026-12-04 (dev build, RTX 4090):

| Row | Tests | 30 | 60 | 144 | 240 |
|---|---|---|---|---|---|
| Walk through each shape | `physics` straight pass, free camera, Studio editor eye (`RideFreeEye`), character demo doorways; `examples` WormholeDoors and doorway demo rolls; `server` WormholeWalk (Datagram and QUIC) | Pass | Pass | Pass | Pass |
| Eye no pop (GPU, worst change over neighbours, bound 4) | `render` eye flight, per shape, drawn for the frames round each change between room and throat | 0.04 to 0.97 | no picture | no picture | 0.21 to 2.51 |
| Eye no pop, sphere | same, sphere only | 0.95 | no picture | no picture | 2.51 |
| Stop at `w = 0`, turn around | `physics` character and free camera; `script` turn back, plain and impaired | Pass | Pass | Pass | Pass |
| Fast body through a 1 mm throat | `physics` 100 m/s ball; `wormhole` rider ridden a frame at a time | Pass | Pass | Pass | Pass |
| Hit the thin frame | `physics` frame hit, frame shots at 2 to 120 m/s, three balls in a line against the disc, square and triangle frames, every ball in front of the frame face | Pass | Pass | Pass | Pass |
| Ball into resting balls (no overlap past 1 cm, never passed) | `physics` behaviour, 20 and 40 m/s into one and two balls at rest | Pass | Pass | Pass | Pass |
| Hit the thin frame, WormholeBalls demo | frame shots bounced per framed lane (needs 2) | 2 | 2 | 2 | 2 |
| Observer watches a rider | `physics` and `client` replica, one drawn copy | Pass | Pass | Pass | Pass |
| Client predicts its walk through a throat (0 and 100 ms RTT, square and turned mouth B, cross-world held) | `client` replica built by `BuildReplicatedWorld` alone | Pass | Pass | Pass | Pass |
| Rider shrink (GPU, green pixels, one blob) | `render` rider sinking over half a second | 144 to 4 | 144 to 4 | 144 to 4 | 144 to 4 |
| Cross-world, 0 to 300 ms RTT, loss and reorder | `script` matrix | Pass | Pass | Pass | Pass |
| No seam, 512 by 512 (seam, gap, duplicate, opening matching) | `render` gate after five steps of a walk | 1339, 0, 0, 98.3% | not run | not run | not run |
| No seam, 640 by 360 | same | 666, 0, 0, 98.4% | not run | not run | not run |
| No streaks behind a near object (GPU, pixels not matching the room) | `render` pillar in front of a far wall through a doorway | 0 of 33536 | same | same | same |

No frame rate: the Geometry table (CPU library, no time step), and Shader vs
CPU, Golden views and Occlusion, which render fixed poses. The no-seam numbers
do not depend on the rate, because cubes are captured from the mouth centre, not
the eye, so the walk is drawn at 30 only.

The eye no-pop ratio grows with the rate because a fixed-size image step sits
among smaller per-frame changes. The sphere's step where the eye left the lens
sphere on side B (3.65 at 240 FPS) is gone: table exits the throat barely bent
fade to the scene, and the fade eases in from the rider release radius, where
the eye's own throat draw hands over to the table. What is left is where a
marched shape's eye leaves its throat: the throat draw shows the cube for every
ray and the marched draw then sends unbent rays to the scene at once (about 0.003
mean per pixel at 240 FPS against neighbours near 0.0001). The same eased fade for marched mouths would remove it.

A fast ball against balls at rest: a pair already touching at the start of a
step had no closing speed in the sweep, so it was let through, and a ball
driven into the ball it rested against went through it at 30 Hz. Continuous
collision now stops a touching pair 2 cm deeper along its contact normal and
sweeps a dynamic pair once it closes by more than 1 cm in a step (see
`physics/AGENTS.md`). The 4000 fast-body tick bench rises about 5%, from 2.86
to 3.01 ms; contact, pile and stack ticks are unchanged within noise.

Known limits:

- Behind a near object in the far world a cube saw nothing, so the depth edge
  test shows the background beside the silhouette there instead of the edge
  smeared across it. That band is not what the eye would see. It is left in
  mouths that bend light and in doorways between two worlds; a flat doorway in
  one world uses no cube.
- One far side a frame gets a fine map of the sun: that of the nearest mouth whose
  partner stands outside the camera's near map (96 m) and where the next map is clearly
  coarser than the picture. The far sides of the mouths behind it are shaded by the wide
  maps, with texels of a metre or more.
- Rays of the traced frames go through thin mouths and balls alone, see
  `light-through-things.md`. What the eye sees itself is the lens pass in every frame.
- The 4K lens pass measures 3.2 to 3.7 ms run to run with the sphere fade and
  the depth edge reads (3.26 ms before them in the same session).

Doorway frame boxes reach along the mouth normal as far as the frame band is
wide, at most half a stud. At a 30 Hz step a frame shot driven into two settled
ones passes through the middle one and into the frame; a frame only as deep as
the capture slab pushed it out of its back face, past the doorway plane.

## Open decisions

- Thin-shape mouths replace flat doorways. Planar portals are deleted in phase
  6 once the square doorway passes its image checks.
- Throat length `L`: zero (Ellis) or authorable. Longer throats give the
  repeating-world look inside but make traversal slower.
