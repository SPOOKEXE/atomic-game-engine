# Light through clear things

Light on its way to the eye may go through glass, water, fog, a doorway and a wormhole, in any order and more than
once. The picture is the mix of all of it. This page is for a change to that code. What a user sees and may set is in
[RENDERING_PRESETS.md](RENDERING_PRESETS.md), [WATER.md](WATER.md) and [WORMHOLES.md](WORMHOLES.md).

## The rule

Whatever a ray meets answers three things and nothing else: what it **keeps** of the light behind, what it **adds**,
and where the ray **goes on**. Two crossings make one: keep `k1 k2`, add `a1 + k1 a2`. So a stack of any height is one
crossing.

| crossing | keeps | adds | goes on |
|---|---|---|---|
| border of two clear things | what is not reflected | the reflection, a ray of its own | bent by both indices |
| a way through glass | its colour to the power of the metres | nothing | straight |
| a way through water, fog or cloud | what is not absorbed or scattered | light scattered to the eye | straight |
| smoke, a pane without thickness | one less its cover, times its colour | its own light | straight |
| a flat door | all | nothing | moved by the door |
| a wormhole mouth | all | nothing | where the march lets it out |

A new clear thing gets a row here, not a rule for each pair: six kinds would be 36 pairs.

## Frames that trace

`Follow` in `path-common.glsl` asks one crossing after another. It ends when the share left is under a thousandth or
after 16 surfaces.

- **The pile.** A path carries the clear things it is inside of, three at most (`Clears`). The one it entered last
  rules how light bends and dims, so things may overlap and authors need no priority.
- **Sides at one place.** A ray moved off one side may already be past the next. `CrossTouching` looks for it with a
  short second ray.
- **Starting inside.** A path that leaves a solid it never entered began in there, if the solid's box holds its start,
  and pays for the metres.
- **Water.** `RayWater.cpp` packs the bodies and `path-water.glsl` meets them, with waves. The water the eye itself
  sees stays drawn; rays meet it only behind glass and in mirrors.
- **Doors.** `RayDoors.cpp` packs the mouths and `path-doors.glsl` sends a ray on with an empty pile, filled with the
  water the exit stands in. A door to another world gives the picture the frame already made of it,
  `View::DoorwayPictures`.
- **Light toward a surface** takes `SumCover` and `CoverLeaves` of `ray-scene.glsl` and `WaterLeaves`. Light that is
  aimed pays for its whole way, bent once at a flat surface. Light from all round pays for half the depth.

A uniform block may have 4096 bytes. The one with the doors uses 3024, and it was the last free one of these programs.

## Frames that draw

They give the right colour and order, and bend only at the nearest layer.

| what | where |
|---|---|
| colour of all glass in a row | `EyeTint`, in nepers, so the order does not matter |
| the same in a mirror, doorway or capture | `EyeTint::Behind`, `glass-behind.frag` |
| haze before coloured glass | `RecordHazeBefore`: a second march up to the glass, at half size, only where such glass is |
| glass under water, for an eye above | drawn before its water, in `GeometryNodes.cpp` and `WaterNodes.cpp` |
| sun through glass | `SunTint`, a map beside the near shadow map, read by the water's caustics too (`SunShareOf`) |

Nothing of this is made or drawn while no such glass is in view, and then the picture is the same to the byte.

Light bounced through a mouth may come from rays or from the mouth itself. `TemporalViews::DoorsLit` says which pairs
the rays lit, so that it does not count twice.

## How to check a change

Compare with the sum on paper, then the three kinds of frame with each other. The cases are `GlassColourGpu.cpp`,
`HazeBeforeGlass.cpp`, `GlassInWater.cpp`, `WaterThroughGlass.cpp` and `WaterThroughPictures.cpp`, and those tagged
`[raytrace][water]` and `[raytrace][portal]`. The reference has no haze, so paper alone judges that.

The test hooks `test.ray-water-off`, `test.ray-doors-off`, `test.sun-tint-off` and `test.eye-tint-off` take one part
out, for pictures and for times side by side.

## What it costs

Dev build, 1280 by 720 unless it says otherwise.

| case | time more |
|---|---|
| traced, no door in the world; eight out of sight | 0.03 to 0.05 ms; 0.10 to 0.13 ms |
| traced, a still lake behind a pane over the whole picture | 1.2 ms, and 0.4 for waves |
| drawn, sun through a pane; through forty large ones | 0.08 ms; 0.25 ms |
| drawn, three fog volumes before coloured glass, 1920 by 1080 | 0.26 ms |

## Limits

- Water drawn for a grazing look is darker than the reference: its colour is taken along the straight way.
- A near thing seen in a ball ends up to four pixels early at its outline when drawn, and past three radii of the lens
  its place is a guess by one or two pixels. Rays agree with the reference.
- Haze behind water is not drawn, as the march ends at the water. It needs a pass of its own and a second march.
- Haze between two coloured panes takes the colour of both.
- Glass close beside the far mouth of a ball does not colour the world behind that mouth. A ray that leaves a mouth
  within glass does not know that glass.
- Round mouths, the thin ring round a ball and the pictures in mouths of drawn frames have no bounced light.
- Rays go by a torus, a cylinder and thick shapes. Sun and lamps are not aimed through mouths: each lamp would be
  asked for once a door, and a ball leaves no straight way.
- Rays meet no rivers, foam or simulated cells. Light that curved glass would focus is not there.

## Tried and refused

| idea | why not |
|---|---|
| a priority for each part | a property authors must learn. The last one entered rules, and the tank of glass and water is right within a pixel |
| the higher index rules an overlap | ice, 1.31, would vanish in water, 1.33 |
| a picture of the scene for each layer, to bend at all of them | several ms |
| sort and fold fog, water and glass by depth in drawn frames | 2 of 25 views had two layers, and there the fixed order was the order of depth. It would change no pixel |
| fewer waves for a ray | 16 or 12: the same time. The cost is that rays part, not the sum |
| a second ray scene for a world behind a door | memory for each world in view. The picture is there already |
