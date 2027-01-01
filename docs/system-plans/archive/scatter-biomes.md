# Biomes and small foliage in layers

A meadow, a mushroom glade or a hedge in flower on any part, drawn by the slices of
[Shells](../../engine/SHELLS.md) and nothing else: no plant is an instance, a card or a particle.

## Goal

- One `Material` holds a stack of **biomes**. A biome is a noise that says where it lies. It can lie
  inside another one, cut a hole in it or join it, and push out what is under it: that is a
  micro-biome, at any scale.
- Each biome has its own **pieces** of six shapes: tufts, rings of leaves, blooms, caps, domes and
  scales. They make grass and flowers, and pebbles, spikes and feathers just as well. Their colours
  and outlines may be pictures of an image graph.
- Every number is a slider in Studio and a field of a table in a script. A stack is a preset, and a
  preset goes into another preset at its own scale.

## Known

| # | fact | where | what follows |
|---|---|---|---|
| K1 | A Material has 16 numbers and 2 textures for its shader | `MaterialRef.hpp` | a stack cannot be shader parameters |
| K2 | `strand:` text in a texture slot is parsed, uploaded as floats and drawn | `StrandStyle.hpp`, `RenderInstances.cpp` | the same way carries a stack, so save, undo and replication come free. A text may be 64 KB |
| K3 | A coat has at most 64 layers, one for each pixel and a half of its height | `ShellLayersOf` | cost is pixels times layers times plants looked at |
| K4 | Seats of a jittered grid are found in eight cells | `ShellSeat` | a plant may reach half a cell, and no neighbour list is needed |
| K5 | `VegetationLayer` places real plants by climate and species | `vegetation` | it stays the system for what is walked among. This one is for what is small or far |
| K6 | The shader's noise is hashes of floats with `precise` | `engine-noise.glsl` | a C++ twin gives the same map for the editor and for scripts, near enough for looks |

## Learnt elsewhere

- Horizon Zero Dawn places all vegetation from ecotopes: one description of an environment gives its
  plants, their spread and their colour. Placement is by density and one layer at a time.
  [Guerrilla, GDC 2017](https://www.guerrilla-games.com/read/gpu-based-procedural-placement-in-horizon-zero-dawn)
- Unreal's Biome Core puts biomes and then their generators in an order, and the higher one takes the
  ground from the lower.
  [Epic, PCG Biome Core](https://dev.epicgames.com/documentation/en-us/unreal-engine/procedural-content-generation-pcg-biome-core-and-sample-plugins-overview-guide-in-unreal-engine)

Taken over: a biome owns plants, density and tint; the order decides, by `claim`.

## Design

- **Text.** `scatter:layers=48|biome=Meadow;size=2;cover=0.7|biome=Clover;in=Meadow;size=0.5|piece=Grass;in=Meadow;shape=Tuft`.
  A section is a biome or a piece, a key left out keeps its default. Biomes come in their order, and
  `in` names an earlier one.
- **Choices are enums.** `ShellShapes.hpp` declares each once. The text, Studio's lists and `Enum.ShellShape` in a script
  come from it, and a test holds the shader's numbers to it.
- **A shape can be a block of cells.** `CellMask` is up to 64 by 64 cells and 32 layers. The enum's members after
  `Custom` name blocks the engine makes from a formula, `Custom` a block of the stack's own, and the bake cuts both the
  same way. A column of cells is one texel, its layers are bits. The surface is where the cells about a place are solid by
  more than half, so few cells give a smooth outline. The cells lie in the stack's text, so they are saved, sent and undone
  with it.
- **Cover is a share of the ground.** The packer samples the noise and takes the threshold that covers
  that share, so a slider at 0.3 is three tenths whatever the noise is.
- **Order.** For a place: each biome's noise, then mixed with the biome it lies in, then every later
  biome takes `claim` of its own weight from all before it.
- **A piece is whole or not there.** Shape is tested first, as it is cheap and mostly says no. Only then
  is the stack read, at the piece's root and not at the pixel, so an edge never cuts a piece.
- **Pieces are packed tallest first.** A layer above a piece's height stops there.
- **Leaves are sheets.** A leaf is a height over the ground. A layer shows it when the leaf lies
  within one gap below it, so a slanted eye sees no steps, and its normal is worked out, not sampled.
- **Shade.** Whatever stands over a place darkens it. It is known from the same loop.
- **Finer than a pixel**, pieces give way to their mean colour on the ground.
- **Scale and amount of a biome reach everything in it.** Putting a preset into a stack is
  copying its sections under one biome that has them.

- **Pieces are points.** Which seats grow never changes from frame to frame, so a compute pass over triangles and
  pieces finds them once and slices draw quads. The first run counts and the second writes, as only the counts say how
  large the buffer has to be. A seat belongs to the triangle its foot lies in, so none is found twice.
- **Two programs from one shader.** A pixel pays for the registers of the longest path in its program, taken or not.
  So the piece and the skin with its search are settled apart when pipelines are made.
- **Shapes are baked.** Pieces of a kind differ by size, turn and tint, so two of each are baked and a pixel looks them
  up. A layer keeps how high the surface is in it, not only where it is cut, so slices may lie anywhere between.
- **Grass is baked by its roots.** Blades are finer than any affordable texel. All heights of a tuft have the same
  blades, only further apart, so one tile with the way to the nearest root gives an exact edge at every height.
- **One draw a kind.** The vertex stage gives each piece the slices its own height on the screen needs and folds the rest.

## Order of work

1. `ScatterStyle`: text, fields, noise twin, packer, sampling, presets. Tests.
2. `engine/scatter` and `engine.Scatter`: judge the glade picture.
3. Renderer: the text as a texture, as strand styles.
4. `ScatterService` for scripts, with its bindings.
5. Studio: a dock with boards of sliders left and right, tabs, presets and a map.
6. `engine.Hedge` takes its flowers from a stack. A demo of a glade.
7. Pieces found ahead by a compute pass, for `engine.Scatter`.
8. Their shapes baked once, and one draw for each kind of piece.
9. Masks: shapes painted, written down or coded, and the ready ones made of the same blocks.

## Risks

| risk | how it shows | answer |
|---|---|---|
| too dear on a full screen | frame timings of the glade | fewer layers for low pieces, the height order, a cap on sections |
| a driver takes seconds over the shader | compile time in the log | one call site for the noise |
| leaves look like stacked paper | pictures at 15 degrees | the gap rule, more layers near the top |
