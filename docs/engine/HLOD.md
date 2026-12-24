# Distant cells

A streamed world sends and builds only the cells near a viewer. A baked proxy is
what the viewer sees of the others: one coarse mesh with one picture for each
cell, and a coarser one for each block of four by four by four cells further out.

A proxy is a picture of a place and nothing else. Nothing collides with it,
scripts and agents do not see the cell through it, and what is replicated does not
change because of it.

## Using it

1. Declare the cells (Windows, Engine, World Streaming, `Declare cells`).
2. Press `Bake proxies`. Only cells that changed since the last bake are made
   again. Hold Shift to make all of them again, which is for when a mesh or a
   texture changed under its old name.
3. Choose `Proxies` or `Far proxies` in the box beside the button to see in the
   edit view what a player will see, and `Cells` to go back.
4. Save and publish. `Validate` names the number of cells that no longer look like
   their proxy and the number of proxy files the content store does not have, and
   the `Proxy` column of the table says which cells have one.

A bake is one undo step. It writes meshes and pictures below `baked/cells/<world>/`
in the content store. A file is named after its bytes, so a proxy that changed is a
new file and the old one stays: a world saved earlier, an undo step or another game
with a world of the same name may still ask for it. The bundles that hold the cells
themselves are kept in the same way. `cdn` publishes them all, but a cell brings only
the newest files of its neighbours to a player.

Nothing deletes old files, so the folder grows with each bake that changed
something. What you may delete by hand:

- Proxy files, which end in `.amesh` and `.atex`, about 1 MiB for each changed cell
  and bake. Once they are gone, `Validate` counts the ones this world misses, and
  `Bake proxies` makes those again. Another game that shares the store has to do the
  same.
- Not the bundles, which end in `.acell`. The document of a saved game that streams
  leaves its cells out, so a bundle can be the only copy of what stood there. There is
  no command yet that says which bundles no saved game uses.

Splitting or merging cells removes the baked proxies, because they are of cells
that are gone, and starts a new bake. Undo brings the old ones back.

## Properties

On `WorldStreamingService`:

| Property | Default | What it does |
|---|---|---|
| `PlaceholderFade` | 0.5 | Seconds a proxy takes to appear over a cell that leaves, or to go from one that arrived. 0 swaps at once. |
| `FarPlaceholderRange` | 2048 | Metres to a block from which its one proxy replaces those of its cells. |

On `StreamingCell`:

| Property | What it does |
|---|---|
| `Placeholder` | What stands in for the cell. A bake sets it. One made by hand is left alone. |
| `FarPlaceholder` | What stands in for the block the cell is in. All cells of a block name the same one. |

A block shows its one proxy only when the whole block is further than the range
and none of its cells is loaded. It gives way again 10 % nearer, so a viewer on
the line does not make it flicker.

## What a proxy is

The parts are ordinary `MeshPart`s in the folder `CellProxies` of the Workspace,
set to `AlwaysLoaded` with `Visible` off. Edit worlds, servers and worlds that do
not stream therefore never draw them. A client's `CellStreamer` shows one with
`scene::LocalReveal`, a component of that client alone which is never saved or
sent. Shadows, mirrors, doorways and every pipeline draw them as the parts they
are.

A proxy that is partly there is drawn in some of its pixels, picked by a fixed
pattern on the screen (interleaved gradient noise), so nothing is sorted or blended
and depth is right.

- **A cell and its proxy.** The cell is always drawn whole. When it arrives, its
  proxy is thinned out over it, and when it leaves, the proxy fills in over it
  during the last `PlaceholderFade` seconds of `GraceSeconds`. Until then a cell that
  is only kept is drawn alone. A cell that has to go early, because a budget is
  full, is replaced at once.
- **The parts of a cell appear at once.** Only the proxy fades. Where the parts look
  different from it, that is a step you can see. In the test wood, in a picture of 1280
  by 720, the square of 16 by 16 pixels that changes most in one frame changes by 20
  of 255. It is 23 when the proxy goes at once too, and 123 with no proxies.
- **A cell's proxy and its block's.** Neither lies under the other, so each takes the
  pixels the other leaves, and the two shares make one whole.

A shadow does not fade: it is there as soon as anything of its part is.

A cell that names another placeholder shows that one from the next tick, and the
one it named before goes back to how it was. A `FarPlaceholder` that is destroyed or
has not been sent yet counts as not there, and the cells' own proxies stand in.

`assets::BuildProxyMesh` makes the mesh. It reduces each part's mesh, drops pieces
too small to see, and paints every face's colour, tint and texture into one
picture. Equal faces share their place in it.

A piece the reducer leaves less than about an eighth of, such as the leaves of a
tree, is drawn on three crossed cards instead: pictures of it from the front, the
side and above. So a tree far off stays a tree and does not become its trunk.

## What it leaves out

- Moving things. Parts that are not anchored are not baked.
- A second way of drawing far things. A proxy is an ordinary mesh in the ordinary
  LOD ladder, so [impostors](IMPOSTORS.md) follow the same rule for it as for any
  part. Each proxy is one of a kind and saves too little to be given one by itself.
- Light a part gives off, reflections, and what its own shader draws. A proxy is
  a rough surface with a colour.
- Plants of a `FoliageField`. Fields are always loaded and have their own
  distances (`FOLIAGE.md`).
- Whether a proxy's own mesh has arrived. The viewer fetches it like any other
  mesh, and until it is there the place is a hole.
- Whether the meshes of a cell have arrived. A cell the server sends counts as
  loaded when its first parts are there, so on a slow connection its proxy can go
  before the last mesh has come.

## What it costs

Measured by the case "a forest and its village stay in sight while their cells are
not loaded" in `mono.client/tests/StreamedLandRender.cpp`: 12,121 parts in 256
cells, seen at 1280 by 720 from a hill, from a street and from the air. `dev`
preset, RTX 4090, on a machine that was busy with other builds (load average near
70). Draws and triangles are exact, times are not.

| | everything loaded | near cells alone | near cells and proxies |
|---|---|---|---|
| parts held, hill | 12,393 | 2,417 | 2,417 |
| cell content held, hill | 7,312 KiB | 1,271 KiB | 1,271 KiB |
| triangles, hill | 903,888 | 36,744 | 389,416 |
| triangles, air | 1,370,760 | 94,284 | 491,276 |
| triangles, street | 779,064 | 81,456 | 322,240 |
| draws, hill | 94 | 254 | 353 |
| draws, air | 113 | 66 | 336 |
| draws, street | 103 | 105 | 342 |
| apart from everything loaded, hill | 0 | 8.19 | 2.28 |
| apart from everything loaded, air | 0 | 13.28 | 4.98 |
| apart from everything loaded, street | 0 | 0.173 | 0.021 |

"Apart" is the mean difference of a colour channel, out of 255. When the ring of
loaded cells grows by two, the largest change from one frame to the next is 0.24
with the fade, 0.25 without it, and 1.22 with no proxies at all.

- **Draws go up.** Forty copies of one tree are one draw while they are loaded.
  Every proxy is a mesh of its own, so each one is a draw in each pass that sees
  it. Proxies save parts, memory for cells and triangles, not draws.
- **Proxies are large.** These 272 are 264 MiB of content, about 1 MiB each. 101
  MiB of that is pictures on the device and most of the rest is geometry, because
  a corner cannot be shared by two faces that read different places of the
  picture. There is no block compressed picture format yet.
- **`CellTriangles` is the dial.** At 2,048 in place of 4,096 the content is 190
  MiB, and the air view is 7.09 apart in place of 4.98: crowns grow thin.
- **Baking** all of them took 22 to 34 seconds. It runs in the background in
  Studio.

## From C++

`game/CellProxies.hpp` has `CellProxyBaker`, which reads a world once and makes
the proxies on every core, a few at a time. `CellProxyOptions` sets the triangles
and the picture size, `StaleCellProxies` lists the cells to bake again, and
`MissingProxyContent` lists the files a store has lost.
