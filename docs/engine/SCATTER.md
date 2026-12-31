# Biomes and small foliage

Grass, flowers, mushrooms and moss, and scales, feathers, pebbles and spikes, on any part, with none of them a mesh, a
card or a particle. They are cut out of thin layers of the part, the way [fur is](SHELLS.md).

What grows where is a **stack of biomes**:

- A **biome** is a noise that says where it lies. It can lie in another biome, which makes it a micro-biome. It can take
  what is outside that one, or join it, and it can claim ground from the biomes before it.
- A **piece** stands in one biome. It has a shape, and a dozen numbers for its form and its colours.
- A **mask** is a shape of your own: a block of cells that are solid or empty, painted, written down or coded.
- Whatever a biome does to scale, amount, tallness and tint reaches everything in it, however deep. So a whole stack can
  be put into a biome of another one at a scale of its own.

`builtin_demos/Biomes/Biomes.luau` shows it: a mushroom glade between mossy stones, a flower bed whose petals are
pictures of an image graph, a forest floor, pebbles with eggs in scales, spikes, feathers, crystals and cogs, and a meadow with small
glades in its hollows. The hedge of `builtin_demos/Fur/Fur.luau` flowers by the same means.

Use [vegetation](VEGETATION.md) for plants that are walked among, cut down or lit one by one. This is for what is small,
dense or far.

## The shapes

A shape is a form and not a use. The numbers and colours make it one thing or another. Six are worked out from the
sliders, so each has many forms:

| `Enum.ShellShape` | What it is | What it makes |
|---|---|---|
| `Tuft` | Blades from one root | Grass, moss, bristles |
| `Ring` | Leaves in rings about a middle | Broad leaves, clover, ferns, rosettes |
| `Bloom` | Petals about a heart, on a stalk | Flowers, blossom |
| `Cap` | A cap on a stem | Mushrooms, and with `head` at 1 spikes and thorns |
| `Dome` | A lump on the ground | Pebbles, studs, cushions of moss |
| `Scale` | One leaf over the next | Scales, feathers, shingles, dead leaves |

The rest are cut out of a mask. `Box`, `Star`, `Heart`, `Crystal` and `Hoop` name masks that are made already, and
`Custom` is one of the stack's own, which the piece names in `Mask`. All go the same way through the shader and cost the
same.

## Masks of your own

A mask has 2 to 64 cells on a side and 1 to 32 layers, and a stack holds at most 8. Code one with a function that is
asked for every cell: `x` and `y` go from -1 to 1, with `y` up the drawing, and `z` from 0 at the foot to 1 at the top.

```lua
local ring = ScatterService:CreateMask("Ring", function(x, y, z)
	local out = math.sqrt(x * x + y * y)
	return out < 0.9 and out > 0.5 * z
end, 32, 12) -- cells and layers, 24 and 12 when left out

local stack = {
	Pieces = { { Name = "Rings", Mask = "Ring", Spacing = 0.2, Height = 0.8 } },
	Masks = { ring },
}
```

Or draw it, as layers from the foot up. A dot, a space and a 0 are empty, and a layer has as many rows as a row has
letters:

```lua
local arrow = { Name = "Arrow", Drawing = { { "..#..", ".###.", "#####", "..#..", "..#.." } } }
```

Or paint it in the Biome Editor. Good to know:

- A piece that names a `Mask` and no `Shape` is `Custom`.
- `CreateMask` takes about a microsecond a cell: 18 ms for 40 by 40 by 10, 160 ms for the largest. So make it once, while
  the game loads. After that a mask costs nothing more: the shape is baked like any other.
- The drawing is stretched to the piece: `width` of its spacing across, `height` up. One layer is a flat shape.
- Its outline is smooth and not in steps. Corners are rounded over a cell, so what is one cell wide comes out thin.
- `turn` at 1 turns each piece its own way. At 0 all stand like the drawing: its top is up a wall, or north on level
  ground.
- Each column of cells may have holes in it, so a mask can overhang. It is only seen from above and aslant, though: the
  layers of a piece lie along the ground.
- `Add` and `Take` bring the masks along that their pieces wear.

## Put a stack on a part

```lua
local ScatterService = game:GetService("ScatterService")

local glade = Instance.new("Material")
glade.Shader = "engine.Scatter"
glade.Parent = game:GetService("ReplicatedStorage")
glade:SetMaterialParameter("size", 1)     -- metres: every length of the stack is a share of it
glade:SetMaterialParameter("height", 0.3) -- how tall the tallest piece is, in sizes
glade:SetMaterialTexture("scatter", ScatterService:Write("Mushroom glade"))
part.MaterialInstance = glade
```

| Parameter or texture | What it does | Starts at |
|---|---|---|
| `size` | Metres that the stack counts as one. | 1 |
| `height` | How tall a piece of height 1 is, in sizes. | 0.25 |
| `wind` | How far pieces stir, times the wind. | 0.3 |
| `world` | 1 lays the biomes over the world and not over the part, so parts side by side join. | 0 |
| `scatter` | The stack, as text. | |
| `pictures` | Sixteen pictures of leaves, petals and caps. See below. | |

The part's `Color` and the Material's `ColorMap` are the bare ground. Ready stacks are `Lawn`, `Meadow`,
`Mushroom glade`, `Leaf dome`, `Mossy stone`, `Flower bed`, `Forest floor`, `Blossom`, `Pebbles`, `Dragon scales`,
`Spikes`, `Feathers`, `Geode` and `Confetti`. `GetPresets` also tells the size and height each was made for.

`engine.Hedge` takes a stack in its texture `scatter` too, which then grows on top of its leaves.

## The Biome Editor

In Studio, Windows > Render > Biome Editor, or the button Edit biomes on a Material.

- **Left**, `Biomes`: the tree of biomes, and sliders for the one that is chosen: its noise, its place, and what it does
  to everything in it. `Add inside` makes a micro-biome. `Stack` has the layers, and `size` and `height` of the Material.
- **Right**, `Pieces`: the pieces, and sliders for the shape and colours of the chosen one. A shape shows only the
  sliders that mean something to it.
- **Right**, `Masks`: the stack's own shapes. `Add` starts from an empty one or from one of the ready ones. Paint on the
  grid with the left button and empty cells with the right one: the shown layer, it and all over it, or straight through.
  The layer under it is dim. `Cells` and `Layers` keep the shape, and `Wear it` cuts the chosen piece out of it. Choosing
  `Custom` for a piece makes a mask of the ready shape it had.
- **Right**, `Presets`: the engine's stacks and yours. `Start from it` takes one as the whole stack. `Into` puts it into
  the chosen biome at a scale and an amount, and `Beside all` next to it. `Keep as yours` saves this stack, or only the
  chosen biome with all in it, to be put into others later.
- **Middle**: the picture. Drag to turn it, wheel to come nearer, or take Front, Side, Back, Top or a random look. `Map`
  shows which biome has which ground. Below are the triangles and draws of the picture.
- Right click on a slider sets it back, and `Reset` does it for a group. Ctrl and a click types a number. One drag is one
  undo.
- With a Material selected each change goes to it. Without one, `New Material` makes it and puts it on the selected
  parts. `Copy text` gives the stack as a script sets it.

## From scripts

`ScatterService` takes a stack as a table, as its text or as the name of a preset, and never changes what it is given.

| Method | What it answers |
|---|---|
| `GetPresets()` | The ready stacks: `Name`, `Size`, `Height`. |
| `Read(stack)` | The stack as a table with every field filled in. |
| `Write(stack)` | Its text, for `SetMaterialTexture("scatter", text)`. |
| `Add(stack, other, options?)` | `stack` with `other` in it as one biome. Options: `Name`, `In`, `Scale`, `Amount`. |
| `Take(stack, biome)` | One biome with all that is in it, as a stack. |
| `CreateMask(name, solid, cells?, layers?)` | A mask, for the `Masks` of a stack: see above. |
| `Sample(stack, place, up?)` | How much of each biome there is at `place`, in sizes, 0 to 1 by name. |
| `GetBiomesAt(part, position, normal?)` | The same for a place in the world, or nil for a part without a stack. |

```lua
-- A meadow with paths, and the glade a third as large where the paths are not.
local stack = ScatterService:Read({
	Biomes = {
		{ Name = "Field", Noise = Enum.ShellNoise.Everywhere },
		{ Name = "Paths", In = "Field", Noise = Enum.ShellNoise.Ridges, Size = 3, Cover = 0.15, Claim = 1 },
		{ Name = "Hollows", In = "Field", Size = 2, Cover = 0.3 },
	},
	Pieces = {
		{ Name = "Grass", In = "Field", Shape = Enum.ShellShape.Tuft, Spacing = 0.12, Height = 0.6 },
	},
})
stack.Pieces[1].Tip = Color3.fromRGB(150, 170, 60)
local mixed = ScatterService:Add(stack, "Mushroom glade", { In = "Hollows", Scale = 0.35 })
material:SetMaterialTexture("scatter", ScatterService:Write(mixed))

-- What does this foot stand on?
local here = ScatterService:GetBiomesAt(ground, foot.Position)
if here and here.Paths > 0.5 then
	-- play gravel
end
```

A table with a wrong name, a number that is not one, or a biome that lies in a later one is an error that says which.
The same methods are in TypeScript.

Setting the texture again builds one short row of numbers, so a script may move a stack while the game runs, such as a
meadow that comes into flower.

## Pictures of petals and leaves

`pictures` is one image of four by four cells. A piece whose `picture` is 1 to 16 wears that cell, by rows from the top:

- A leaf, petal or blade lies in its cell from its root at the left to its end at the right.
- Of a cap, left is its top and right its rim.
- Where the alpha is under a half there is a hole. A leaf with a picture is as wide as the cell, so its outline is what
  the alpha leaves of it.

An image graph makes such a sheet, and changes to it in the Image Composer show at once:

```lua
bed:SetMaterialTexture("pictures", graph:GetImage("colour"))
```

`Petals` in the Biomes demo is one: waves for the cells, ramps for the colours, and noise for the frayed ends.

## The text

One line. Sections are parted by `|`: first the layers, then biomes, pieces and masks.

```
scatter:layers=48|biome=Meadow;size=2;cover=0.7|biome=Clover;in=Meadow;size=0.5|piece=Grass;in=Meadow;shape=Tuft
```

A key left out keeps the value it starts at. `in` names an earlier biome, and without it a biome or a piece is on all
the ground. A name is letters, digits, spaces, `-` and `_`. There are at most 12 biomes, 16 pieces and 8 masks. It is saved,
undone and sent like the name of a picture. A text with a fault is refused as a whole, and the log says why.

In a table the fields are the same words with a capital: `groundAmount` is `GroundAmount`. `show` is a boolean there, and
`noise`, `mix` and `shape` are members of `Enum.ShellNoise`, `Enum.ShellMix` and `Enum.ShellShape`. The name of a member
as a string does as well.

A mask is `mask=Name;cells=24;layers=12;solid=...`, and a piece wears it by `shape=Custom;mask=Name`. `solid` holds the
cells as runs, written by `CreateMask`, `Write` or the Biome Editor. A mask of 24 by 24 by 12 takes about 500 letters and
the largest there is at most 22 thousand.

### Layers

| Key | Slider | What it does | From, to | Starts at |
|---|---|---|---|---|
| **Layers** | | | | |
| `layers` | Layers | Seen from close by; far off it takes fewer. | 2, 64 | 48 |
| `layerCurve` | Spacing curve | 1 far apart at the ground and close at the tops, -1 the other way. | -1, 1 | 0 |
| `fins` | Fins | How far round from the silhouette fins stand, 0 none. | 0, 1 | 0.6 |
| `seed` | Seed | Another number is another place of the same kind. | 0, 999 | 0 |
| `shade` | Depth shade | How dark it is under pieces and between them. | 0, 1 | 0.7 |

### Biomes

Cover is a true share: a biome at 0.3 takes three tenths of the ground it lies in, whatever its noise is.

| Key | Slider | What it does | From, to | Starts at |
|---|---|---|---|---|
| **Noise** | | | | |
| `noise` | Noise | Smooth patches, winding paths, a patchwork, round spots, or all the ground. | `Smooth`, `Ridges`, `Cells`, `Spots`, `Everywhere` | `Smooth` |
| `size` | Size | How wide its patches are, in sizes. | 0.02, 50 | 1 |
| `detail` | Detail | How many finer noises are laid over it. | 1, 5 | 2 |
| `rough` | Roughness | How strong each finer one is. | 0, 1 | 0.5 |
| `warp` | Warp | How far its edge is pulled about. | 0, 1 | 0 |
| `seed` | Seed | Another number lies elsewhere. | 0, 999 | 0 |
| **Place** | | | | |
| `cover` | Cover | The share of the ground it takes. | 0, 1 | 0.5 |
| `edge` | Soft edge | How far it thins out at its edge. | 0, 1 | 0.25 |
| `mix` | Mix | It lies inside the one it is in, takes what is outside it, or joins it. | `Inside`, `Outside`, `Joined` | `Inside` |
| `claim` | Claim | How much of its ground the biomes before it lose. | 0, 1 | 0 |
| `facing` | Facing up | 1 only where the skin faces up, -1 only below, 0 anywhere. | -1, 1 | 0 |
| **All in it** | | | | |
| `scale` | Scale | How large everything in it is, biomes too. | 0.05, 10 | 1 |
| `amount` | Amount | How dense everything in it stands. | 0, 1 | 1 |
| `tall` | Tallness | How tall its pieces are. | 0.1, 3 | 1 |
| `tint` | Tint | Multiplies the colours of its pieces. | 0, 4 | 1, 1, 1 |
| `ground` | Ground | The colour of its ground. | 0, 4 | 0.05, 0.06, 0.02 |
| `groundAmount` | Ground cover | How much that covers the Material's own colour. | 0, 1 | 0 |
| `show` | Shown | 0 leaves it out with all that is in it. | 0, 1 | 1 |

### Pieces

| Key | Slider | What it does | From, to | Starts at |
|---|---|---|---|---|
| **Place** | | | | |
| `shape` | Shape | A tuft of blades, a ring of leaves, a bloom on a stalk, a cap on a stem, a dome, scales that lie over one another, or a block of cells. | `Tuft`, `Ring`, `Bloom`, `Cap`, `Dome`, `Scale`, `Custom`, `Box`, `Star`, `Heart`, `Crystal`, `Hoop` | `Tuft` |
| `mask` | | The mask a `Custom` piece is cut out of, by name. | | |
| `spacing` | Spacing | How far one is from the next, in sizes. | 0.004, 4 | 0.12 |
| `density` | Density | The share of places that hold one. | 0, 1 | 1 |
| `gather` | Gather | 0 evenly spread, 1 in groups with bare places between. | 0, 1 | 0 |
| `scatter` | Scatter | 0 they stand in rows, 1 anywhere. | 0, 1 | 0.8 |
| **Form** | | | | |
| `width` | Width | How much of its spacing it fills. | 0.05, 1 | 0.9 |
| `height` | Height | A share of the Material's height. | 0.01, 1 | 0.5 |
| `uneven` | Uneven | How much they differ in size. | 0, 1 | 0.4 |
| `lean` | Lean | How far each leans its own way. Blades of a tuft fall apart by it. | 0, 1 | 0.3 |
| `count` | Count | Blades across a tuft, leaves in a ring or petals. | 2, 24 | 6 |
| `rows` | Rows | Rings of leaves or petals, or layers of scales, over one another. | 1, 4 | 2 |
| `leaf` | Leaf width | How wide a leaf, petal or blade is for its length. | 0.02, 1.5 | 0.6 |
| `point` | Pointed | 0 round ends, 1 sharp ones. Of a cap, how steep it is. | 0, 1 | 0.4 |
| `cup` | Cup | -1 leaves droop, 0 they arch, 1 they rise to their ends. | -1, 1 | 0 |
| `stem` | Stem | How thick the stalk is for the width. | 0, 1 | 0.18 |
| `head` | Head | The share of the height the bloom or the cap takes. | 0.05, 1 | 0.45 |
| `spots` | Veins and spots | How strong the veins of a leaf, the spots of a cap or the lumps of a dome are. | 0, 1 | 0.4 |
| `turn` | Turn | How far each block of cells is turned its own way. At 0 all stand like the drawing. | 0, 1 | 1 |
| **Colour** | | | | |
| `root` | Root colour | At the foot of a blade, the heart of a leaf or the rim of a cap. | 0, 4 | 0.03, 0.1, 0.02 |
| `tip` | Tip colour | And at the end or the top. | 0, 4 | 0.3, 0.5, 0.08 |
| `heart` | Heart colour | The heart of a bloom and the spots of a cap. | 0, 4 | 0.85, 0.5, 0.05 |
| `stalk` | Stalk colour | The stalk of a bloom or a cap. | 0, 4 | 0.12, 0.25, 0.05 |
| `vary` | Contrast | How much they differ in brightness. | 0, 1 | 0.3 |
| `shine` | Shine | 0 dull, 1 wet. | 0, 1 | 0.2 |
| `picture` | Picture | Which cell of the texture `pictures` it wears, 1 to 16 by rows of four. 0 is none. | 0, 16 | 0 |
| `show` | Shown | 0 leaves it out. | 0, 1 | 1 |

Colours are linear, 0 to 4 for each channel, in the text. In a table they are a `Color3`.

## What it costs

The pieces of a part are found once, by a compute pass, and kept. What each kind looks like is baked once too, by another
one, as pictures of its layers. A frame then has one draw for each kind of piece: a stack of small quads for each piece,
as many as its height on the screen needs. A quad stands for eight layers, and its pixels look down through them in the
baked pictures. The G-buffer of `Biomes.luau` at 1920 by 1080 on an RTX 4090, the best of 64 frames, with another
program at work on the card:

| View | Every pixel looks for its pieces | Found ahead | Found and baked |
|---|---|---|---|
| Glade | 17.3 ms | 2.3 ms | 0.56 ms |
| Bank | 19.0 ms | 2.2 ms | 0.59 ms |
| Bed | 9.1 ms | 0.9 ms | 0.28 ms |
| Forest | 4.6 ms | 0.6 ms | 0.24 ms |
| Standing in the glade | | 4.8 ms | 1.36 ms |

- **Triangles**: two for each quad. A tuft across the glade is one or two quads and one up close is at most seven.
- **Memory**: pictures are kept for each piece and not for each stack, so all stacks that have a piece share them. They
  are as fine as the nearest one on the screen needs, 32, 64 or 128 texels wide: 0.5, 2 or 7 MB for a piece, and at most
  half of one for a tuft. They get finer when you come close, and go when nothing has worn them for 600 frames.
- Two of each kind are baked, and every piece is turned, tinted and sized for itself.
- The depth of a quad is a plane through its piece, not the depth of each pixel. Where grass is thick a near tuft hides a
  bit more of the one behind it, so up close grass is darker than the layers draw it: 14 % on the ball of the test.
- **When they are found**: when a part, a stack or a size is new, a few frames after it is first drawn, and
  a frame more for each kind of piece to bake. Until then the layers look the pieces up themselves, which looks nearly
  the same and costs more. Any change of the stack's text finds and bakes them again, and turning a part finds them
  again when a biome has `facing`. Moving the part, its `Color` and wind do neither.
- With `world` at 1 they are found again wherever the part comes to rest. While it moves, the layers look them up.
- **What stays with the slow way**: a posed mesh, `engine.Hedge`, a part with over 262144 pieces, and one with over 4
  million places to look at, such as wide ground with a tiny `size`. Split such ground into parts with `world` at 1.
  All but the hedge have a more ragged outline then, as the quads that fill it are of single pieces.
- Far off it takes fewer layers, and a piece finer than a pixel and a half gives way to its colour on the ground. A part
  none of whose pieces are told apart is its skin alone, and looks for no pieces.
- Shadows and masks take the ground and not the pieces. Pieces darken what is under them.

### How it scales

`builtin_demos/ScatterStress/ScatterStress.luau` turns up one thing at a time. These are a whole frame at 1920 by 1080
on an RTX 4090 and an optimised client, seen from among balls in the 14 ready stacks and three sizes:

| Balls | Frame, CPU | Frame, GPU | Draws | The same balls with no stack, CPU and GPU |
|---|---|---|---|---|
| 256 | 0.5 ms | 2.4 ms | 1044 | |
| 1024 | 0.6 ms | 2.8 ms | 1043 | |
| 4096 | 1.8 ms | 2.8 ms | 985 | 0.5 and 0.7 ms |
| 16384 | 4.3 ms | 4.2 ms | 750 | 2.0 and 1.3 ms |
| 65536 | 12 ms | 11 ms | 774 | 8.1 and 2.5 ms |

All of them hold 0.8 to 1.0 GB on the device, and the scene with no stack holds 0.5 GB. With 300 different stacks,
4096 balls take 3.8 and 3.0 ms, 3329 draws and 0.9 GB.

- **Number of parts** costs little. Parts with the same mesh, Material and size share their pieces, and those about as
  far away share a draw wherever they stand among others. Only what stands near has pieces, so a wider field adds skins
  alone.
- **Order**: coats are drawn after all plain parts, and the nearest first, so what stands behind something costs its
  vertices and no pixels.
- **Different sizes and stacks** cost draws, as only parts of one size share their pieces. Give parts a handful of sizes.
- **Memory** grows with different pieces and not with parts or stacks. How a Material's `height` stands to its `size` is part of a
  piece's pictures too. A picture is as fine as the piece is large on the screen, and made again when the eye comes
  nearer. After 512 MB new pictures are at most half as fine, and after 1 GB a quarter.
- **Wide ground** is cheapest in equal tiles. 256 tiles of 16 m of `Meadow` take 0.4 ms of G-buffer from above. With
  `world` at 1 each has its own pieces, which costs memory and more draws.
- A frame starts at most 24 passes that find pieces, and bakes at most 16, so many new parts at once are
  filled in over some frames.

## Where it is

| What | Where |
|---|---|
| Text, fields, edits, noise and packing | `mono.engine/scene/include/engine/scene/materials/ScatterStyle.hpp` |
| Masks and the ready ones | `mono.engine/scene/include/engine/scene/materials/CellMask.hpp` |
| Presets | `mono.engine/scene/src/materials/ScatterPresets.cpp` |
| Shader | `mono.engine/resources/shaders/engine-scatter.glsl`, `mono.engine/scene/shaders/engine.Scatter.glsl` |
| What the shader and the compute pass both read | `mono.engine/resources/shaders/engine-scatter-stack.glsl` |
| The pass that finds pieces | `mono.engine/resources/shaders/scatter-points.glsl`, `mono.engine/render/src/scatter/ScatterPoints.hpp` |
| What pieces are shaped like | `mono.engine/resources/shaders/engine-scatter-shape.glsl` |
| The pass that bakes them | `mono.engine/resources/shaders/scatter-shapes.comp`, `mono.engine/render/src/scatter/ScatterShapes.hpp` |
| The quads of pieces | `PlacePiece` in `mono.engine/resources/shaders/fin-corner.glsl` |
| Biome Editor | `mono.studio/src/BiomeEditor.hpp` |

The enums are declared in `mono.engine/scene/include/engine/scene/materials/ShellShapes.hpp`, and nowhere else.

A new number is one row in a table of `ScatterStyle.cpp`: the slider, the field in scripts and its check come from it.
Then pack it in `ScatterTexels`, read it in the shader, run the `bindings` tool and add it to the tables above.
`SampleBiomes` is the twin of `ReadBiomes` in the shader; a test compares them on the GPU, so change both. A rule for
where a piece stands or how large it is belongs in `ReadScatter` and in `scatter-points.glsl`; another test compares
their pictures. A shape that is a formula belongs in `engine-scatter-shape.glsl`, which both the layers and the baked
sheets are cut with, and `SurfaceOf` in `ScatterPoints.cpp` says at what height its depth lies. A ready mask is a member
of `ShellShape`, a function in `CellMask.cpp` and a constant in `engine-scatter-stack.glsl`.
