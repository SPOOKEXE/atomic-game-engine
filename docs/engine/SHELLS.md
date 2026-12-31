# Fur, hair and leaves in layers

A part can grow fur, hair, wool, spikes, moss or leaves with no hair cards and no particles. Its mesh is drawn again in
thin layers, each a little further off the skin, and each layer keeps only the pixels where a strand passes through it.
Where the skin turns away from the eye the layers are seen edge on, so there the edges of its triangles stand up as
**fins** and close the outline.

`builtin_demos/Fur/Fur.luau` shows all of it: a leopard ball, spikes, wool, a scarf, a
fox, a sleek rabbit, a head of hair and a hedge.

## Put a coat on a part

```lua
local coat = Instance.new("Fur")
coat.Size = 1.1    -- metres: about the radius of the thing
coat.Height = 0.1  -- how long the fur is, in sizes
coat.Drawn = Enum.StrandDrawing.Curves
coat.Comb = 2      -- how far it lies over, in heights
coat.Parent = part
```

- A `Fur` is a `Material` whose shader is `engine.Fur`. A part wears one as its child or, when many share it, by
  `MaterialInstance`.
- In a `Model` it coats every part of that model that wears no `Material` of its own: one coat for an animal, whose eyes and
  claws keep theirs. The nearest model counts, and the last `Fur` in it. `Workspace` coats nothing.
- Every key of the [strand styles](#strand-styles) below is a property with a capital: `rootWidth` is `RootWidth`. The colours
  are `RootColor`, `MiddleColor` and `TipColor`, and `colourAt` is `ColorAt`. Studio shows them in the Properties panel and hides
  those that `Drawn` does not use.
- `Style` is all of them as one line of text. Only that text is saved and sent, so a plain `Material` with the shader
  `engine.Fur` and the same text looks the same, and older worlds stay as they are.
- Each new style is a new small texture. To move a coat in every frame, move `Size`, `Height`, `Droop` or `Wind`.
- Every other length is a share of `Size`, so one coat fits a mouse and a bear.
- The colour is the part's `Color` times the Material's `ColorMap`, so an image graph paints it.
- The picture `CoatMap`, the texture `coat` of the shader, says where it grows and which way it lies: red is the share of the
  height, 0 bare skin; green and blue are the way along the picture's u and v, where a half is upright. The leopard's and the
  fox's are image graphs.
- `engine.Hedge` is the same technique with leaves: hedges, ivy, clipped balls and far bushes. The stack of biomes in its
  `scatter` texture flowers on them.
- `engine.Scatter` grows grass, leaves, flowers and mushrooms on any part from [stacks of biomes](SCATTER.md).
- Shadows and masks take the skin and not the coat.

## The Strand Editor

In Studio, Windows > Render > Strand Editor, or the button Edit strands on a Material.

- The two drawings at the top left are one strand: the cut through it and its side. Pull the squares to make it flat,
  square or a star, and to set its thickness at the root, the middle and the tip. The lines are the layers that cut it.
- The picture below follows every change. Drag to turn it, wheel to come nearer. It says how many triangles it took.
- The sliders on the right are the tables below.
- With a Material selected each change goes to it, and one drag is one undo. Without one, `New Fur` makes it and
  puts it on the selected parts.
- `Start from` has ready coats: fur, fox, sleek, wool, long hair, moustache, stubble, spikes and grass.
- The shape `Head` is a head with long hair, a moustache and stubble. Choose which of them the sliders change, and
  `Insert head` puts it into the world with four `Fur`s.
- `Copy text` gives the style as a script sets it.

## Strand styles

A style is one line of text, the `Style` of a `Fur` and the texture `strand` of any Material with the shader:

```lua
coat.Style = "strand:strands=95;tufts=14;clump=0.5;loose=1;tip=1.5,1.4,1.2;layers=40"
material:SetMaterialTexture("strand", "strand:strands=95;tufts=14;clump=0.5;loose=1;tip=1.5,1.4,1.2;layers=40")
```

It is saved and sent like the name of a picture. A key left out keeps the value it starts at. With a style the shader
reads only `size`, `height`, `droop` and `wind` from its own numbers. A text with a fault is refused as a whole, the
log says why, and the coat falls back to the shader's numbers.

### Drawing

| Key | Choice or slider | What it does | From, to | Starts at |
|---|---|---|---|---|
| `drawn` | Drawn as | What the coat is made of, one of the names below. | | `Strands` |
| `ground` | Lines up to | With `Both`, how far up the lines go, as a share of the height. | 0.05, 0.95 | 0.5 |

- `Strands`: single strands and locks, cut by the layers.
- `Curves`: fine hairs that lie in many directions, in locks of eight around a guide. Take it for animals.
- `Streaks`: soft lines along the way the hair lies, with no single hairs: noise in three sizes, as terrain has it, drawn out
  along the hair. The smoothest and the cheapest.
- `Both`: such lines are the ground of the coat, and locks and strands stand on it with no dark holes between them.

All but `Strands` need `comb` above 0. They go on hair that stands (`lying=0`) and on hair that a `coat` picture lays
(`lying=1`). Hair that lies down the UVs keeps its strands.

`Curves` and `Streaks` leave no gaps. So where the coat faces the eye one layer shows all of it and the shader drops the
others first, and only at the silhouette do the layers and fins thin out into hairs. A dozen `layers` are enough. The rabbit
of the Fur demo takes less than half the time of the same coat in `Strands`. The cut of a strand counts in neither.
`Streaks` has no thickness and no `density` either: `strands` and `tufts` are its finest and its broadest lines, `smooth`
goes from drawn lines to brushed ones, and `stray` and `curl` bend them.

### Path

These shape `Curves`. Every lock has a guide, and every guide is this one path, turned over, stretched and leaning by chance.
Nothing is stored of a lock: the shader makes it from the number of its place.

| Key | Slider | What it does | From, to | Starts at |
|---|---|---|---|---|
| `path1` | At a quarter | How far to the side the path lies there, in lengths of the hair. | -0.3, 0.3 | 0.006 |
| `path2` | At a half | And at its middle. | -0.3, 0.3 | -0.008 |
| `path3` | At three quarters | And there. | -0.3, 0.3 | 0.006 |
| `path4` | At the tip | And at its end. | -0.3, 0.3 | 0.03 |
| `mixed` | Thick and thin | How much hairs differ in thickness. | 0, 1 | 0.4 |

- `comb` is how long the hairs are, `tufts` how many locks lie across one size, and `strands` with the three widths how thick
  a hair is. A hair thinner than a pixel covers a share of it, so it does not sparkle.
- `clump` above 0 draws the hairs of a lock to its guide, and below 0 they part from it. `loose` lets each go its own way.
- `stray` turns whole patches of locks and leans each guide. `curl` waves the guides, `smooth` blends hairs that cross.

### Strand

| Key | Slider | What it does | From, to | Starts at |
|---|---|---|---|---|
| `aspect` | Roundness | 1 is round, less is an ellipse and then a blade. | 0.08, 1 | 1 |
| `square` | Squareness | -1 a star, 0 an ellipse, 1 a rectangle. | -1, 1 | 0 |
| `turn` | Turned apart | 0 all strands face one way, 1 each its own. | 0, 1 | 0 |
| `twist` | Twist | Whole turns round itself from root to tip. | -4, 4 | 0 |

### Thickness

| Key | Slider | What it does | From, to | Starts at |
|---|---|---|---|---|
| `rootWidth` | Root thickness | How much of its cell a strand fills at the skin. | 0, 1.5 | 0.85 |
| `middleWidth` | Middle thickness | And at its middle. | 0, 1.5 | 0.56 |
| `tipWidth` | Tip thickness | And at its end: 0 is a point. | 0, 1.5 | 0 |
| `middleAt` | Middle at | Where its middle is, from root to tip. | 0.05, 0.95 | 0.5 |

### Density

| Key | Slider | What it does | From, to | Starts at |
|---|---|---|---|---|
| `strands` | Strands | Across one size. More stand closer and are thinner. | 2, 1200 | 70 |
| `density` | Density | The share of places that hold a strand. | 0, 1 | 1 |
| `scatter` | Scatter | 0 strands stand in rows, 1 anywhere. | 0, 1 | 0.7 |
| `patches` | Thin patches | How bare the thin places get. | 0, 1 | 0 |
| `patchSize` | Patch size | How wide they are, in sizes. | 0.02, 4 | 0.3 |
| `fill` | Solid base | The share of the height with no gaps. | 0, 1 | 0.12 |

### Lie

| Key | Slider | What it does | From, to | Starts at |
|---|---|---|---|---|
| `lying` | Along the skin | 0 strands stand up, 1 they lie: the way the `coat` picture says, or down the UVs like long hair. | 0, 1 | 0 |
| `comb` | Combed over | How far tips lie over, in heights. | 0, 8 | 0 |
| `combTurn` | Combed towards | Degrees from the way it lies by itself. | -180, 180 | 0 |
| `stray` | Deviation | How far each strand leans its own way. | 0, 1 | 0 |
| `curl` | Curl | How wide a strand waves. | 0, 1 | 0 |
| `curlTurns` | Curl turns | How often it waves on its way up. | 0, 8 | 1.5 |
| `uneven` | Uneven length | How much strands differ in length. | 0, 1 | 0.5 |

### Clumps

| Key | Slider | What it does | From, to | Starts at |
|---|---|---|---|---|
| `tufts` | Tufts | Across one size. | 0.5, 400 | 9 |
| `clump` | Clumping | 0 strands stand alone, 1 each tuft closes to a point. | -1, 1 | 0.6 |
| `loose` | Free ends | How far ends come away from their tuft again. | 0, 1 | 0 |
| `biomeSize` | Biome size | How wide the places are that differ, in sizes. | 0.05, 8 | 0.8 |
| `biomeClump` | Biome clumping | How much they differ in clumping. | 0, 1 | 0 |
| `biomeLength` | Biome length | And in length. | 0, 1 | 0 |
| `biomeLean` | Biome swirl | And in the way they are combed. | 0, 1 | 0 |

### Gradient

| Key | Slider | What it does | From, to | Starts at |
|---|---|---|---|---|
| `root` | Root colour | Multiplies the Material's colour at the skin. | 0, 4 | 1, 1, 1 |
| `middle` | Middle colour | And at the middle of the gradient. | 0, 4 | 1, 1, 1 |
| `tip` | Tip colour | And at the ends. | 0, 4 | 1.35, 1.3, 1.22 |
| `colourAt` | Gradient middle | Where the middle colour is, from root to tip. | 0.05, 0.95 | 0.45 |
| `shade` | Depth shade | How dark it is down between the strands. | 0, 1 | 0.72 |
| `strandTint` | Strand contrast | How much strands differ in brightness. | 0, 1 | 0.35 |
| `tuftTint` | Tuft contrast | How much tufts do. | 0, 1 | 0.25 |
| `shine` | Shine | 0 dull wool, 1 wet hair. | 0, 1 | 0.3 |

### Smoothness

| Key | Slider | What it does | From, to | Starts at |
|---|---|---|---|---|
| `smooth` | Smoothness | How far strands run into their neighbours in colour, length and light: 0 coarse lines, 1 a brushed coat. | 0, 1 | 0 |
| `smoothShare` | Smooth share | How many locks do, the others stay coarse. | 0, 1 | 1 |

### Layers

| Key | Slider | What it does | From, to | Starts at |
|---|---|---|---|---|
| `layers` | Layers | Seen from close by; far off it takes fewer. | 2, 64 | 32 |
| `layerCurve` | Spacing curve | 1 far apart at the roots and close at the tips, -1 the other way. | -1, 1 | 0 |

### Silhouette

| Key | Slider | What it does | From, to | Starts at |
|---|---|---|---|---|
| `fins` | Fins | How far round from the silhouette fins stand, 0 none. Hair that lies down the UVs has none. | 0, 1 | 1 |
| `accent` | Accent length | How far some strands reach over the coat, in heights. | 0, 1.5 | 0 |
| `accentShare` | Accent share | How many strands do. | 0, 1 | 0.15 |

### Spacing of the layers

`layerCurve` moves the layers and not the strands. Above 0 the ones at the roots are far apart, which gives depth when
the eye moves, and the ones at the tips are close, so tips do not float apart. The Strand Editor also shows the mean
gap in millimetres; it moves `height`.

### Long hair

With `lying` at 1 strands run down the picture, from their roots at `v` 0 to ragged ends at 1, in three beds over one
another. Make the mesh a sheet that hangs as the hair does, with `u` across it, and give it a second sheet facing the
other way where its inside is seen. `strands`, `tufts` and the biome sizes then count across the picture and not in
sizes. It has no fins.

### Sleek hair

With `lying` at 1 and a picture in the texture `coat`, hair lies along the skin the way the picture says, in locks that
overlap like shingles. Each strand is seen along its length, where strands that only lean show the eye their ends. Use it
for smooth animals. All of it is slices in the shader: the mesh is the skin alone.

- `comb` is how long a strand is, in heights, times how far the picture's green and blue lie off a half.
- `tufts` is how many locks lie across one size, and `clump` how much they close to a tip. Where hair is short, locks
  are finer, so that no skin shows between them.
- `stray` bends locks apart, `curl` waves them, and `accent` lets some tips stand off the outline.

The rabbit of the Fur demo wears it. `builtin_demos/Fur/source/rabbit.py` paints such a picture for a mesh.

## What it costs

- A coat has as many layers as it needs on the screen: one for each pixel and a half that it is thick, and at most
  `layers`. Under three quarters of a pixel it has none, so a crowd far off costs its skins only.
- Triangles are those of the mesh times the layers, and 6 more for each triangle of the mesh for the fins. So keep the
  mesh plain: the fur hides its corners. The scarf of the demo is a tube of 768 triangles.
- What it mostly costs is pixels: each layer is drawn over the last. A coat that fills the screen is the worst case.
- Strands finer than a pixel give way to their average, so nothing sparkles as it goes away.

Its edges are hard, a pixel is strand or it is not. TAA or an upscaler smooths them, and FXAA hardly.

## A shader of your own

```glsl
#include "engine/shell"
#pragma shells 32 height size // most layers, then the parameters whose product is the height in metres
#pragma parameter float size = 1
#pragma parameter float height = 0.1

void Vertex(inout VertexInput v) {
	GrowShell(v, height * size, vec3(0.0)); // the last is how far tips lean, in heights
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Shell k = ReadShell(i);       // where on the skin, and how high: k.S is 0 to 1
	DefaultSurface(i, o);
	ShellCoat fur = EvenCoat(70.0 / size);
	ShellStrand hair = ReadStrand(k, fur);
	if (!hair.Solid) discard;
	o.Albedo *= StrandColour(fur, hair, ShellSeen(k));
}
```

Call `ReadShell` before anything discards. The skin itself is layer 0 and never has holes.

`#pragma points size world` is for a shader that reads a stack of [biomes](SCATTER.md) as `engine.Scatter` does. The
engine then finds the pieces ahead and draws each by itself. The two names are the parameters with the metres of a
length of 1, and with 1 where the stack lies over the world. The shader is built twice: in the program for pieces the
constant `surfacePoint` is true, and `Surface` asks `ReadScatterPoint` in place of `ReadScatter`. There the two textures
of the Material are the sheets the engine baked of the pieces, whatever the Material has in them. The depth of a piece is
the engine's: a plane for each quad, by the shape of the piece. `Surface` has no say in it.

`builtin_demos/WildForest/libraries/ForestFall/Face.luau` does all of this in one shader: rock, moss of fur where the rock
looks up, and clover and flowers from a stack in the moss. A piece knows its place and its slope but not the UVs under it.

## Far grass on terrain

Smooth terrain draws its far grass the same way: slices of the ground with only the tufts that reach there. See
`TurfHeight` in [SMOOTH_TERRAIN.md](SMOOTH_TERRAIN.md).
