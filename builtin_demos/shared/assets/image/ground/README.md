# ground

What the ground of `Island.luau` and `Oasis.luau` is made of. Every pixel comes out of the
image graphs here. No photograph, scan or downloaded picture is in them, so the pack is ours and under the
repository's MIT licence.

| material | shows | metres a tile |
|---|---|---|
| `meadow` | short grass from above: blades over old straw, herbs, a little bare soil | 3.4 |
| `woodland` | brown leaves, twigs, mould and cushions of moss | 3.2 |
| `stones` | broken and half worn stones of a river, with sand between | 2.9 |
| `pebbles` | round pale shingle | 2.2 |
| `sand` | dry sand close up: soft hollows, grains, chips of shell | 2.6 |
| `ripples` | wind ripples that wander, fork and fade | 8 |
| `beach` | trodden sand of a cold coast with gravel, shell and dry weed | 9 |
| `crag` | a mountain side: slabs of grey rock that stand out of turf, joints, lichen | 30 |
| `cliff` | pale limestone in beds, cracked and streaked by rain | 12 |
| `ledge` | the same stone where the sea has pitted it. Also for boulders | 5 |
| `track` | the packed earth of a cart road, with grit, gravel and straw in its dips | 3 |
| `regolith` | grey dust of a moon: pits over older pits, crumbs and broken stones | 4.2 |

Two more are covers and no materials: pictures for a `ProjectedDecal` with `TileSize` and
`HeightMix = 1`, which lays them over ground and rock alike. The alpha of `colour` is the order in
which their parts go where they thin out. The library `GroundCover` lays them.

| cover | shows | metres a tile |
|---|---|---|
| `litter` | fallen leaves with nothing between them but their shade, each with a random alpha of its own | 1.5 |
| `soil` | crumbling brown earth with small stones and roots, its height as alpha | 2.3 |

Name one as `demoassets/shared/image/ground/meadow.amat`, in a `TerrainLayer` or a `Material`. The levels are those of
real ground in daylight, so a white `Color` is right to begin with. `Color` multiplies, and a demo
may want its grass greener or its rock darker.

A graph has three outputs: `colour`, `normal`, and `surface` with roughness, occlusion and height in
its red, green and blue. All are 1024 pixels a side but `surface`, which is 512. They tile.

`sand`, `ripples` and `beach` also scatter light: `sparkle` and `sparkle_grains` in their `.mat` make dry
grains flash in the sun, and `scattering` softens the edge of shade. See
[LIGHT_SCATTERING.md](../../../../../docs/engine/LIGHT_SCATTERING.md).

## Change one

Open the `.imagegraph` in Studio's Image Composer, change it and save. The next build bakes it.

The graphs were written by `source/make.py`, one function for each, which is easier for changes to
many nodes at once. It writes over what was saved in Studio, so choose one way for each graph:

```sh
python3 builtin_demos/shared/source/ground/make.py stones
```

`source/graph.py` has a call for each node. The stones, leaves and blades are one drawn stamp each, laid
thousands of times by `image.scatter`: the highest wins, and each copy has a random number that picks its
colour. The depth of a normal map is `relief`, in metres, and not a strength found by eye.
