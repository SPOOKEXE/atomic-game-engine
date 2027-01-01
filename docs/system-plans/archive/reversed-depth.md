# Reversed scene depth plan

**Status: built.** The scene's depth image holds 1 at the near plane and 0 at the far plane. Before v0.28 it was the
other way round, and "today" below means that. Numbers are marked measured, calculated, target or guess. What was
measured after the change stands under Results.

## Goal

A world can be seen to 100 km and more with the default near plane of 0.1 m. Hillsides far off are lit right, far
ground and trees sort right, and the horizon is not taken for sky. Close pictures and old shaders stay as they are.

## Why

A 32-bit float is finest near 0. Today the far end of the scene lies near 1, where a float is coarsest. Reversed,
the far end lies near 0.

Error of the distance rebuilt from depth, 95th percentile. Calculated in 32-bit floats through matrix, vertex, stored
depth and rebuilt point, with the camera 11 km from the origin, near 0.1 m and far 120 km:

| Distance | Today, D32 | Reversed, D32 | Reversed, D24 |
|---|---|---|---|
| 100 m | 0.63 m | 1 mm | 1 mm |
| 1 km | 5.9 m | 2 mm | 0.17 m |
| 5 km | 42 m | 2 mm | 6.8 m |
| 18 km | 426 m | 2 mm | 40 m |
| 100 km | 5.1 km | 15 mm | 1.3 km |

A second fault is cured already. Several shaders called a pixel sky when its depth was 0.999999 or more, so everything
past these distances was sky (calculated). They now ask `NothingDrawn`, which takes only the cleared value:

| Near | Far | Sky from |
|---|---|---|
| 0.1 m | 20 km | 17 km |
| 0.1 m | 100 km | 50 km |
| 0.5 m | 100 km | 83 km |

## The main idea: flip in one place

Every matrix on the CPU stays as it is. Only the matrix handed to a scene pass is flipped: the new z is `w - z`.
Culling, picking rays, level of detail, mirrors, portals, the matrices scripts see and the portal pictures sent between
machines do not change.

The flipped matrix has a type of its own. Handing an unflipped one to a scene pass then does not compile.

Turning the range round in the viewport instead would not help. The value is already rounded near 1 by then.

## What changes and what stays

| Changes | Stays |
|---|---|
| Geometry, plants, impostors, smooth ground, water, particles, ribbons, rain splashes, decals | Shadow maps of the sun and of lamps |
| Highlights and masks, second surface, layer captures | The rain map |
| Sky, clouds, motion, upscaling | The impostor atlas bake |
| Mirror and portal captures | The screen interface |
| World canvases with a depth image of their own | Everything that reads linear depth: occlusion, reflections, fog, ray and path passes, script passes, the water's reads |
| `SurfaceMeans`, which has its own depth image but draws with the scene's pipeline | |

Bending plants and new water shaders belong to the left column, if they have landed when this is built.

## Traps

- **Shared pipeline bases.** The shadow pipelines of parts, plants, mesh particles and smooth ground are copies of the
  scene's. They would flip silently, so each states its own compare.
- **Oblique near planes.** They are built unflipped and flipped last. `ObliqueProjection` does not change.
- **Far plane.** Flipping a float matrix moves it by 0.14% at 120 km and 16% at 500 km (calculated). A camera's matrix
  of floats has moved it by as much already, so there is nothing to win from a second way in from the lens. The flip
  is worked out in doubles, which adds no error of its own, and the way back is the inverse of the same doubles.
- **Flat cameras.** Their depth is linear. The flip neither gains nor loses there.
- **Occlusion pyramid.** Farthest becomes min, nearest becomes max, and "nothing drawn" becomes 0. `hzb-reduce.comp`
  also serves reflections on linear depth, and that use stays.
- **Second surface.** The next value behind is the next smaller float, or one step less on D24 and D16.
- **Depth bias.** Constant and slope change sign. On a float format the constant scales with the depth, so it is checked
  far off.
- **Impostors.** `gl_FragDepth` is declared `depth_greater`, and that turns. A wrong word here switches the early depth
  test off or draws wrong. The fixed pull of 2e-6 towards the eye would be a third of the whole depth at 18 km, so it
  becomes a share. The shadow pass uses the same file and must not turn.
- **Sky test.** `NothingDrawn` becomes exactly 0, with no margin. An older comment said that a cleared D24 reads a
  little below 1 on Vulkan. Measured on an RTX 4090 with driver 620.73: it reads exactly 1, also through a linear
  filter, and so does D16. `render.depth-format` set to `D24` or `D16` forces a format, and a test runs all three.
- **Matrices of the sky.** The weather passes use `ClipToEye`, made from `SkyViewProjection`, together with the scene's
  depth. So the sky's matrix is flipped as well, though the sky itself has no depth.
- **Depth into metres.** Two formulas know the direction by themselves. `CameraDepthAt` in `projection.glsl` counts from
  the far plane, whose distance is the last column of the inverse. `CubeStripDistance` in `wormhole.frag` becomes
  `near * far / (near + raw * (far - near))`.
- **Near and far written as 0 and 1.** `projection.glsl`, `grid.glsl`, `lens-pass.glsl`, `wormhole-pass.glsl`,
  `ssr-composite.frag`, `weather-fallback.frag` and `weather-temporal.comp`.
- **Upscaling.** The nearest neighbour is the greatest value. FSR 2 has `FFX_FSR2_OPTION_INVERTED_DEPTH`; the engine's
  own `atomicMin` for it (`fsr2-callbacks.glsl`) becomes `atomicMax`, and `fsr2-luminance.comp` clears to 0 and not
  to the bits of 1.0.
- **Picking.** The depth read back is turned to `1 - raw`, so picks stay as they are.
- **Stage probe.** The images it writes to disk hold flipped values, and it says so.

## What an author sees

- Script passes get linear depth. Nothing changes.
- `raster` and `dispatch` nodes with a shader of their own may read raw `depth` and get the camera's matrices. Both stay
  as in v0.27.0. The engine gives such a node a copy, `1 - raw`, and unflipped matrices. The copy is made only when a
  graph has such a node, and costs one full-screen pass and one R32F image, 8.3 MB at 1080p. It is no finer than today,
  so the guides point to `linear-depth`.
- A `ShaderScript` keeps `gl_FragCoord.z` and `gl_FragDepth` at 0 near and 1 far for good. `AssembleShader` puts the
  turned value where the text names `gl_FragCoord`, and a program that names `gl_FragDepth` gets a `main` around its own
  that turns what was written. Others compile from the same text as before. A screen interface and the shader of
  `PostProcessShader` have no scene depth, so their draws lie at the near plane to read 0 as they did. Words compiled
  outside the engine (`atomic.material.v1`) cannot be turned; nothing in this repository makes them.
  The `engine/...` modules a script includes are turned with it, so none of them may name the depth of its pixel. The
  test "no engine module a script includes names the depth of its pixel" holds that.

## D24 and D16

There is one direction on every format and no second path. D24 gains as well, because most of today's error comes from
the vertex maths and not from the format. It is still 40 m off at 18 km. D16 is poor both ways. On a device without D32
the answer for a far horizon is a larger near plane.

## Steps

Each is a commit that builds and passes.

1. **Names.** `SceneDepth.hpp` and `scene-depth.glsl` hold nearer, clear, bias sign, near, far and sky. Scene passes use
   them, and shadow passes state their own. The direction is still the old one.
2. **The matrix type.** Scene passes take it. The flip does nothing yet.
3. **The author's copy**, with its test. It is still 1:1.
4. **The switch.** The values of step 1, the flip of step 2, `1 - raw` in step 3, the FSR 2 option and the tests that
   expect the old numbers. It is small and can be reverted alone.
5. **Guides**, the tests at a distance, the warning and the release note.

## Proof

- Steps 1 to 3: pictures equal to the byte.
- Step 4, close range: parts, plants, impostors, decals, water, mirrors, portals, flat cameras and each upscaler, before
  and after. Target: a mean difference under 0.5 of 255. Every pixel off by more than 8 is looked at and explained.
- Two walls 1 m apart at 18 km sort right. Ground at 60 km is not sky. The second surface is right. A raster shader
  written for v0.27.0 gives the same picture. Shadow maps are equal to the byte.
- Occlusion culls the same boxes as before. One exception is allowed: a box that was drawn only because of today's
  rounding may now be culled. Those are listed.
- D24 and D16 are each forced once, if the device takes them.
- A walk of 18 km at a near plane of 0.1 m shows no dark hillsides, and a view of 100 km shows its horizon.
- GPU time is compared for each pass, not only for each frame. A wrong early depth test shows there. Target: no change.

## Results

Measured on 2026-12-24 on an RTX 4090 with the dev preset. "Old" is the same source with the old direction put back.

- **Pictures.** Of 1,143 test pictures 28 differ by more than the target. All are trees 20 m off on a ground made of
  one flat piece 6 km wide, and the worst is 1.57 of 255.
- **Why those 28.** The old depth puts that ground 0.1% too near, 11 mm at 10 m, so the edges of the leaves' shadows
  on it move. It places the eye 5.406 m above the ground and the new one 5.412 m, which is where the scene has it. The
  old program given the new program's distances draws the new picture to 0.006 of 255 on average, and the other way
  round. In the worst picture 17,153 of 17,399 changed pixels are ground. The step of the stored depth is not the
  cause: the new depth rounded to the old one's steps moves the picture by 0.005. The new program with an eighth
  of the old error is 0.063 off, with a quarter 0.123, and with all of it 0.464.
- **Far off.** Two walls 1 m apart at 18 km sort right, and a lamp in front of them lights its circle on the nearer
  one. The old direction fails both. Over 18 km of hills at a near plane of 0.1 m, and 90 km down a long lens, no
  pixel is darker or lighter than with a near plane of 10 m. The old direction fails at each of the five stops.
- **Clicks.** The ray of a pixel hits what the picture's depth shows there, from 0.6 m to 18 km, to 1 part in 10,000
  and a millimetre. Parallel rays, whose depth has the same steps everywhere, add 2 cm.
- **Occlusion.** In a world of 1,697 boxes 1,329 are drawn, 1,337 before. The eight are boxes 2 m or 20 m behind a
  wall 3.3 to 14.4 km off. No other box changed, and no pixel.
- **Far plane.** A camera's float matrix could not hold a far plane a million near planes off, whichever way the depth
  runs. With 10 cm and 120 km, a fifth of all looks lost ground at 119 km, and with 1 cm hills ended near 84 km. The
  projection now moves that plane out by 2^-22 of the depth, so it is never nearer than asked. What is left
  is an eye 18 km from the origin with a near plane of 1 cm, whose own place a float holds to 2 mm.
- **Shadow maps.** The sun's own maps keep the old direction. For smooth ground they are the same to the byte before and
  after in the three cases that could be compared, on an AMD Radeon.
- **GPU time.** No clear change in any pass, at 1440p and a near plane of 0.1 m. In the village no pass is slower by
  more than its runs differ among themselves. On the island from the air most passes read up to 3% higher, those of the
  shadow maps too, which did not change. With two runs each that is more likely the card's clock than the depth (guess).

  | View | Runs each | Old | New |
  |---|---|---|---|
  | Village, street | 6 | 0.511 ms | 0.501 ms |
  | Village, above | 6 | 2.785 ms | 2.755 ms |
  | Island, shore | 2 | 1.316 ms | 1.295 ms |
  | Island, above | 2 | 1.416 ms | 1.450 ms |

- **Mirrors and portals gain little.** Their near plane is oblique, which leaves the far end between 0 and 1 and not
  near 0. At 60 km a place seen through one is still 45 to 70 m off.

## Before: projected decals

Measured by the world lane on 2026-12-24, on an RTX 4090 with the dev preset and today's depth. The largest error in
metres of the place a decal pixel is put, against the exact place:

- **Main view** is how decal shaders find the place there: `RaysOf`, made in doubles.
- **Mirror way** is `ClipToEye` from a float matrix, as in `decal-capture.frag`.
- **Best possible** is the best the stored depth allows.

| View | Near | Distance | Main view | Mirror way | Best possible |
|---|---|---|---|---|---|
| Plain | 0.1 m | 5 km | 29.1 | 36.6 | 10.8 |
| Plain | 0.1 m | 60 km | 3,875 | 5,718 | 1,672 |
| Plain | 0.5 m | 5 km | 3.6 | 4.9 | 2.3 |
| Plain | 0.5 m | 60 km | 542 | 915 | 343 |
| Portal | 0.1 m | 5 km | 0.58 | 0.85 | 0.41 |
| Portal | 0.1 m | 60 km | 95 | 92 | 73 |
| Portal | 0.5 m | 5 km | 0.67 | 0.72 | 0.45 |
| Portal | 0.5 m | 60 km | 92 | 113 | 74 |
| Mirror | 0.1 m | 5 km | 0.71 | 1.13 | 0.40 |
| Mirror | 0.1 m | 60 km | 107 | 171 | 64 |
| Mirror | 0.5 m | 5 km | 0.86 | 1.19 | 0.46 |
| Mirror | 0.5 m | 60 km | 127 | 143 | 63 |

The error is all along the line of sight. Sideways every row is right to about 1 cm. With an exact depth put in, the
error along the line is 0.014 m or less at 60 km. So the rays are right, and the stored depth is the whole error. Decal
shaders need no change for precision, only the turned sky test and compare.
