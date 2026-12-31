# Extreme packed PBR plan

**Status: decided, for v0.29, not started.** Branch: new. Checked against `fb716e6da` on 2026-12-31. Nothing here is built.
Keeps rules V1 to V10 of [the video page](video-features.md).

Tags: `[U]` the user said it, `[M]` measured here, `[C]` read in code, `[W]` from the web, `[E]` worked out from the others,
`[G]` guess with a probe in Unknown. **Every limit is a target** until a slice measures it.

## Goal

Materials look as they do with 4096 pictures, and take a fraction of the memory.

**The blunt answer.** A 128 picture holds 1/1024 of the texels of a 4096 one, a 256 picture 1/256. No shader brings back what was
not stored. Three things are possible:

1. **Any material: 5.5 times less** than today's cook at 4096 for a slightly larger error (0.08 against 0.07), 24 times less than plain
   pixels. This is a 2048 set with the right block format and the right size for each map.
2. **Even, repeating materials (sand, cloth): about 100 times less** `[E]`, a 256 base and one shared 512 tile of detail. It looks like
   the same material, but its grains are other grains.
3. **Text, faces, clothes, painted wear, bricks: only the first.** At 256 they are a blur, whatever the shader does.

| budget | limit | scene, size, machine, build | today |
|---|---|---|---|
| B1 baked pictures of the demos | 300 MiB | all 258, on disk | 962.1 MiB, none in blocks `[M]` |
| B2 one material that is unique | 8.75 MiB, FLIP at most 0.08 mean, 0.16 worst | colour, normal, roughness, occlusion, height; error against 4096 | 48 MiB cooked at 4096: 0.07, worst 0.11. Plain: 208 MiB `[M]` |
| B3 one even material | 0.4 MiB | 256 base and a 512 tile | the same |
| B4 GPU, blocks and smaller maps | not above today | `Materials` demo, 2560 by 1440, RTX 4090, `release` | read in P1 |
| B5 GPU, a full screen of detail from tiles | +0.06 ms | the same | no such thing |
| B6 leaf sheets | 8 MB | 16 kinds, 512 a side | 11.2 MB planned as BC7 |
| B7 processor, a frame | 0 more | Ryzen 9 9900X | - |

MiB of one material are the top level alone; mips add a third. FLIP is a [measure of seen difference](https://github.com/NVlabs/flip),
0 is equal. Here one texel is one pixel, the worst case. **Near the same means B2.**

**Three sizes** (V2). Cost follows kinds of material: 1,000, 100,000 and 1,000,000 parts with 33 materials hold the same bytes. Kinds are
bounded by the streaming budget of 384 MiB. A kind keeps 256 a side of each map at all times, 0.29 MiB, so about 1,300 kinds fit in view
`[E]`; plain pixels allow 355. Past it the streamer gives fewer levels and counts it (K6), as today.

Real uses: walls, ground and props of the demos; [leaves](extreme_foliage_trees.md); models people bring in.

## Decisions for you

**Settled on 2026-12-31: the user took every recommendation, D1 to D5** `[U]`. The last column says what was turned down.

| # | question | recommended | if not |
|---|---|---|---|
| D1 | May the demos ship block textures, not plain pixels? | yes. 962 MiB becomes about 240. A card without the format gets them unpacked at upload, as now | demos stay four times bigger than they need to be |
| D2 | How big is a picture by default? | 2048 for colour and normal. 4096 only when the author asks: a 2 m tile shows it only nearer than half a metre | four times the memory for a difference seen with the nose on the wall |
| D3 | Who turns on detail from a tile? | the author, for each material. The cook prints how even the picture is, warns from 0.55, refuses from 1 | automatic choice would put mortar in brick faces: brick reads 0.49 and still looks wrong |
| D4 | Small neural networks in the material shader? | not now. At equal bytes they were about level with blocks, and cost two to four times the read | a second kind of texture, only on newest cards |
| D5 | May a material that has an image graph ship as the graph alone? | yes, last slice: 20 KB instead of megabytes to download. Card memory stays the same | bigger downloads, nothing else |

Assumed, say if wrong: author files stay untouched at full size, only cooked copies shrink. Wetness is a mix at shading time, never a
map `[U]`. Materials keep their names and settings.

## Known

Paths are in `mono.engine` unless they say otherwise. All `[C]`, counts `[M]`.

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | block encoder, ours, on the processor | `bake/src/TextureEncode.cpp:171`, `:212`, `:243` | BC1, BC4, BC7 in mode 6 only, ASTC 4x4 | BC5 is two BC4 blocks |
| K2 | choice of format | `bake/src/TextureEncode.cpp:373` | opaque colour to BC1, one channel to BC4, rest to BC7. Sides that are no multiple of 4 stay plain | opaque colour to BC7, normals to BC5 |
| K3 | list of formats | `assets/include/engine/assets/Texture.hpp:91` | 16 formats, the number goes over the wire, only appended | add one at the end |
| K4 | unpacking | `assets/src/TextureBlocks.cpp:80`, `render/src/resources/TextureTable.cpp:479` | used when a card lacks a format | BC5 |
| K5 | card formats | `render/src/resources/TextureFormatSupport.hpp:22`, `mono.vendor/sdl/include/SDL3/SDL_gpu.h:781` | SDL has BC5 | one row |
| K6 | streaming | `render/src/resources/TextureResidencyPlan.hpp:14`, `render/src/resources/TextureResidency.cpp:281` | whole levels by need, 384 MiB, 8 MiB sent a frame, a blend over 12 frames | nothing |
| K7 | cook | `mono.tools/assetc/src/Bake.cpp:382`, `:465`, `:755` | knows the role of each map; mips are a plain mean for all roles; always writes the plain copy, blocks for `@desktop` | sizes, formats and mips by role |
| K8 | demo bake | `mono.build/DemoAssets.cmake:71` | plain copy only | blocks |
| K9 | maps of a material | `assets/include/engine/assets/Material.hpp:94` | `PackedPbrMap` with a channel number for each of four values, any size of its own | roughness and occlusion go through it as they are |
| K10 | readers of normals | `resources/shaders/surface-shading.glsl:446`, `gbuffer.frag:81`, `engine-surface.glsl:54`, `impostor-bake-part.frag:62`, `decal-paint.glsl:121` | read x, y, z. `terrain-layer.frag:31` reads x and y already | z is worked out |
| K11 | samplers | `resources/shaders/surface-shading.glsl:23` | all 16 taken, 5 is roughness, 6 occlusion, 10 packed | packing frees 5 and 6 |
| K12 | tiling that hides repeats | `resources/shaders/engine-ground.glsl:25`, `:113` | turned patches, gradients kept | its patch function is shared |
| K13 | image graphs | `builtin_demos/shared/assets/image/ground`, `mono.client/include/client/LiveImageGraphs.hpp` | 14 ground materials of 19 to 28 KB each; run on the card in client and Studio | P5 |
| K14 | packing on the card | `resources/shaders/impostor-pack.comp:5` | BC7, four modes; blocks go through the processor, since SDL copies no buffer into a texture of blocks | used by P5 |
| K15 | mips by role | `docs/engine/TEXTURE_LOD.md` | `image.reduce` has modes for colour, normal, roughness and cutout | the cook calls the same code |
| K16 | wet state | `scene/include/engine/scene/environment/SurfaceWetness.hpp:68`, `resources/shaders/engine-wet.glsl:60` | film and soak in the part's own UV, stepped each frame, mixed in by `ApplyWetness` | see "How seldom" |

**The demos, counted.** 258 pictures: 159 colour 621.0 MiB, 98 data 340.7 MiB, 1 of floats. 44 have a side that is no multiple of 4. The largest
side is 2048. Of the 110 colour pictures with sides of 256 or more, by evenness (see Model): up to 0.55, 37 pictures, 135 MiB, some of them
smooth with no detail at all; 0.55 to 1, 8 pictures, 43 MiB; over 1, 65 pictures, **437 MiB, 71 %**. So tiles cannot be the main saving. Blocks are.

### Measured

Eight scanned materials of [Poly Haven](https://polyhaven.com) (CC0) at 4096: river stones, forest floor, sand, grass, brick, rusty paint, planks,
denim. Reduced, packed, built up again with bicubic, and lit. PSNR over 8 lights, FLIP over 3. Mean of 8, worst in brackets `[M]`.

| set of maps | MiB | colour dB | normal error | lit dB | FLIP |
|---|---|---|---|---|---|
| today's cook, 4096 | 48 | 36.5 | 3.8° | 31.7 | 0.07 (0.11) |
| today's cook, 2048 / 1024 | 12 / 3 | 30.8 / 27.0 | 6.9 / 9.9° | 26.5 / 23.2 | 0.12 (0.22) / 0.19 (0.34) |
| today's cook, 512 / 256 / 128 | 0.75 / 0.19 / 0.05 | 25.0 / 23.8 / 22.9 | 12 / 14 / 15° | 21.4 / 20.2 / 19.3 | 0.26 / 0.30 / **0.33 (0.55)** |
| plain pixels, 256 / 128 | 1 / 0.25 | 24.1 / 23.1 | 14 / 15° | 20.4 / 19.4 | 0.28 / 0.32 |
| **lean**, 4096 | 35 | 44.6 | 1.5° | 39.5 | 0.035 (0.053) |
| **lean**, 2048 | **8.75** | 32.0 | 4.9° | 28.1 | **0.080 (0.153)** |
| lean, brightness and tint apart, 2048 / 1024 | 7 / 1.75 | 31.4 / 27.2 | 4.9 / 8.3° | 27.9 / 23.7 | 0.091 / 0.171 |

*Lean* is BC7 colour, BC5 normal, roughness and occlusion in one BC5 at a quarter of the side, height in BC4 at half: 2.19 bytes a texel.
Rows 256 and 128 say it: plain or packed they are equally far off. The loss is the missing texels, not the packing.

**One map made smaller, FLIP** at a half / quarter / eighth of the side: colour 0.048 / 0.115 / 0.175; normal 0.042 / 0.091 / 0.140; roughness
0.005 / 0.010 / 0.014; occlusion 0.005 / 0.011 / 0.019. Colour and normal carry the picture.

**Encoders:** colour in BC1 0.050, our BC7 0.025, BC7 with four modes 0.022. Normals in our BC7 3.8°, in BC5 1.5°. So a new
encoder buys nothing; the right choice of format does.

**How few bits** (user's idea) `[M]`. FLIP, plain / dithered:

| map | 8 bits | 6 | 5 | 4 | verdict |
|---|---|---|---|---|---|
| colour | - | 0.022 / 0.019 | 0.036 / 0.033 | 0.066 / 0.058 | BC7 is 0.025 at 8 bits a texel in all; fewer bits save nothing over it |
| normal, rough things | 0.014 | 0.019 / 0.019 | 0.025 | 0.039 / 0.037 | 6 would do |
| normal, polished things | **0.046** / 0.022 | 0.120 | 0.179 | 0.359 | even 8 show bands: 30 steps of 255 between neighbours |
| roughness, scanned | - | 0.003 | 0.006 / 0.005 | 0.011 / 0.009 | 5 |
| roughness, polished things | 0.009 | 0.025 / 0.013 | 0.041 / 0.023 | 0.064 / 0.048 | 6 with dither |
| occlusion | - | 0.003 / 0.002 | 0.004 | 0.007 | 4 |

Polished surfaces need more, not fewer. The remedy costs one number a material: store the largest slope and stretch the map over it. BC5 then
falls from 0.041 to **0.012**, as good as 10 bits. The card has no 5 or 6 bit maps that beat blocks: BC4 is 4 bits a texel.

**How seldom** (user's idea) `[M]`:

| what is kept and mixed between two times | 30 Hz | 15 Hz | 10 Hz | verdict |
|---|---|---|---|---|
| lit texels, light or eye turning 90° a second: FLIP, held / mixed | 0.012 / 0.039 | 0.028 / 0.064 | 0.042 / 0.087 | never: shine depends on the eye. Mixing trails by one step |
| wetness drying over 60 s: worst error, mixed | - | - | 0.005 | yes |
| rain starting over 5 s | - | 0.013 | 0.020 | yes |
| a splash in 0.1 s | - | - | 0.5 to 1.0 | write at once |

So slow *inputs* may run at 10 Hz with a linear mix, *results* may not. State lives in the UV of its own part, so nothing drags behind a moving
thing, and a camera cut finds it where it was. A part seen for the first time takes its state unmixed.

**From one map to another:** normals worked out from a 16 bit height are 9.1° off (worst 26.8), FLIP 0.115, worse than a normal map at a quarter of
the side: rejected. Occlusion from height explains 53 % (19 to 85). Roughness from brightness 62 % (-36 to 94), from height 8 %.

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | is lean 2048 as near in the engine, with mips, anisotropy and motion? | my pictures are flat and still | P1: one wall at 0.5, 1, 2 and 8 m, 60 frames of slow motion | over 0.08 at 1 m: colour stays 4096 | open |
| U2 | does the number for evenness hold for other eyes? | one pair of eyes set it on 13 pictures | 20 pictures, pairs shown blind to two fresh judges | move 0.55, or drop the warning | open. Brick shows it can miss |
| U3 | what does a detail tile cost, and does it shimmer? | B5 comes from another table `[E]` | P4 behind one material, turns with and without | over 0.06 ms: one read, repeats visible | open |
| U4 | may a buffer's blocks reach a BC7 texture without the processor? | P5 would skip a readback | copy a picture of four 32 bit whole numbers into BC7 on Vulkan; SDL compares formats only in debug (`mono.vendor/sdl/src/gpu/SDL_gpu.c:2943`) | no: read back, as impostors do | open. D3D12's [list](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-copyresource) lacks BC7 `[W]` |
| U5 | do scripts read or edit cooked demo pictures by pixel? | a block has no pixel to read | P2: list the callers of pixel reads on demo assets | those stay plain by name | open |
| U6 | does BC7 at half size hold normal, roughness and height of a leaf together? | two sheets instead of three | P3: one kind, both ways | over 0.02 FLIP apart: three sheets | open |
| U7 | how long does a ground graph take at 2048 on the card? | P5 | run the 14 graphs, read their GPU time | over 100 ms a level: cook them instead | open. On one core about 2 s at 1024 `[C]` |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| map | author picture | block texture | lossy; format and size by role | cook | build | the plain copy is used |
| map | normal x, y | normal | z = sqrt(1 - x² - y²), then the material's range | `packed-maps.glsl` (new) | each pixel | range 1 is today's map |
| join | detail tile | sampler 6 | takes the place of the separate occlusion map | material | load | a material with both is refused in words |
| join | [leaves](extreme_foliage_trees.md) | sheets | two arrays, 16 kinds: colour and alpha BC7 at 512; normal x, y, roughness, height BC7 at 256. **7.0 MB with mips** `[E]`. Read through `packed-maps.glsl` | leaf plan owns the arrays | first use | plain BC7 at 512, 11.2 MB: the leaf plan never waits for this one |
| join | cook | alpha of leaves | cover is kept in every mip (K15) | cook | build | leaves thin out far away |
| join | image graph | streamer | a level asked for is made, not read | P5 | late, on a worker | base level stays |
| join | wetness | roughness, colour | a mix after all maps are read | `ApplyWetness` | each pixel | dry |
| join | [card scene](card-scene.md) | materials | pictures of equal side and format may share an array; fewer sides and formats means fewer arrays | card scene | load | separate pictures |
| join | [browser](browser-client.md) | textures | BC5 and BC7 come with the same WebGPU feature; phones unpack | client | load | plain |

A leaf of 8 cm seen from 30 cm covers 274 pixels at 1440 lines `[E]`, so 512 is enough up to 15 cm. The leaf shader has no storage buffer left,
and this plan needs none.

Not touched: physics, sound, network, scripts' API but for the settings of P2 and P4, light maps, sky, impostor atlases, terrain's own arrays.

## Model

**Rule: a texel that means something is stored; a texel that only has to look right is made, from a tile or a graph; and a shader reads
nothing but ordinary textures.**

A case nobody listed: moss on a statue. The moss's place means something: a stored mask at low size. Its fibres do not: a tile.

```
author 4096 -> cook -> colour      BC7  side/1, 2048 at most unless asked
                       normal x,y  BC5  side/1, stretched by the largest slope
                       rough + occ BC5  side/4    -> PackedPbrMap
                       height      BC4  side/2
even material -> base at 256 + detail tile BC7 512: slope x,y | brightness | roughness, all as changes to the base
graph material -> 20 KB, levels made when the streamer asks
```

Metal, when a map has any, is a BC4 of its own at half the side; alpha rides in the BC7 of the colour; emissive is BC7. The engine has no
specular map and gets none.

**Evenness**, the number that tells the groups apart: take the brightness, remove what a picture an eighth as wide would hold, and measure how
much of it is left in each 16 by 16 patch. Evenness is the spread of the logarithm of that. 0 is the same everywhere.

| evenness | pictures `[M]` | may be made from a tile |
|---|---|---|
| to 0.55 | denim 0.28, brick 0.49, sand 0.53 | yes, if it has no pattern: brick needs a mask for its mortar |
| 0.55 to 1 | forest floor 0.67, grass 0.68, river stones 0.86, planks 0.87 | far off or as layers; near by, big stones and leaves turn to mush |
| over 1 | rusty paint 1.46, dress 1.92, skirt 2.63, skin 3.35, text 3.95, a woven runner 4.17 | never |

FLIP cannot judge tiles: it punishes a grain for lying elsewhere (denim 0.37 with the tile, 0.34 blurred). There the distance between the
spreads of detail by size is used: 0.34 to 0.65 for a blur, 0.07 to 0.13 with a tile of all maps (0.55 MiB). The single BC7 tile
above is `[G]`, tried in P4.

**Rivals.** Times are for 2560 by 1440 on an RTX 4090. Published ones are scaled by the count of pixels `[E]`.

| way | bytes a texel | bits | reads | ms | mips, slant, shimmer | what breaks | verdict |
|---|---|---|---|---|---|---|---|
| **lean blocks** | 2.19 | 8 | 4 | 0.22 `[W]` | hardware | nothing new | **chosen** |
| brightness BC4, tint BC5 at a quarter | 1.75 | 8 | 5 | one read more | hardware | one more sampler; 0.091 against 0.080 for 20 % less | rejected |
| **tile over a small base** | 0.02, spread over the 4096 | 8 | 4 + 3 | +0.03 to 0.06 `[E]` | hardware, gradients kept; the tile fades into its mean | anything that means something | **chosen**, even materials |
| page cache (virtual texture) | any | 8 | 2 to 3 | saves part of 0.05 to 0.075 at 1280 by 720 | seams, slant at borders | 60 to 377 MiB of pages, a frame late | rejected, [measured](terrain-system.md) |
| network for each pixel | 0.2 to 2.25 bits x 9 channels | - | 4 to 8 | 0.51 to 0.85 `[W]` | one mip and noise, or 8 times the work | needs a cleaner over time; cooperative vectors, which SDL lacks | rejected |

Sources: [neural texture compression](https://arxiv.org/pdf/2305.17105) (at 3840 by 2160: blocks 0.49 ms, network 1.15 to 1.92 ms);
[Ubisoft's](https://arxiv.org/pdf/2311.16121): 7.08 MB at FLIP 0.069 where blocks of 11.65 MB have 0.036, about 30 % saved in
[a shipped game](https://www.ubisoft.com/en-us/studio/laforge/news/415slmB3ZGzv8d2LhO9QT/shipping-neural-texture-compression-in-assassins-creed-mirage);
[histogram-preserving blend](https://hal.archives-ouvertes.fr/LJK/hal-01824773v1) and [hex tiling](https://jcgt.org/published/0011/03/05/paper.pdf), three reads a map.

**A network of my own** (1,984 multiply-adds, BC1 inputs, trained 1 to 2.5 minutes a material) against lean blocks, their error read off
at equal bytes `[M]`, FLIP: stones at 10.5 / 4.5 / 1.1 MiB 0.095 / 0.129 / 0.206 against 0.075 / 0.113 / 0.207; grass at 4.5 / 1.1 0.224 / 0.340
against 0.236 / 0.360; planks 0.059 / 0.080 against 0.052 / 0.084; denim at 4.5 0.130 against 0.167. Four wins, three losses, one draw; the
mean is 2 % lower. About 0.43 ms `[E]`. A bigger one trained longer may win; Ubisoft's did on PSNR, not on FLIP.

### Use and avoid

| use | pays when | avoid | because |
|---|---|---|---|
| roughness and occlusion at a quarter | scans and paint | the same for masks with hard edges | metal and rust borders: keep the side |
| roughness raised where the normals of a mip disagree | far, shiny, bumpy things | a plain mean for normals | sparkle in motion |

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| block textures | disk, then card, by level | streamer | 8 MiB at most, as today; 0 in a still view | shown |
| detail tiles | card, whole, 0.33 MiB with mips | load | once | shown |
| range of slopes, scale of the tile | the material's uniforms | material edit | none new | shown |
| levels made from a graph | card | streamer asks | 0, or the blocks once through the processor (U4) | shown |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| packing, evenness, mips | cook, workers | nothing at run time | a row of blocks |
| graph to level | GPU, after the frame's needs; packing after it | its own pass before; never the frame | one level, at most 1 ms a frame |

The processor gets no new work in a frame. The hot path is the pixel shader: one square root, and three reads with a tile.

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `textures.streaming.held_bytes`, exists | `TextureResidency.cpp:282` | bytes | B1, B2 on the card |
| `textures.plain_bytes` (new), `textures.block_bytes` (new) | upload in `TextureTable.cpp` | bytes | nothing stayed plain by mistake |
| `textures.unpacked` (new) | the unpacking branch, K4 | count | a card without the format |
| cook report: side, format, error in dB, evenness for each map | `mono.tools/assetc/src/Bake.cpp:465` | lines | D2, D3 |
| `material.detail.refused` (new) | material load | count, said once | no silent fallback |
| `material.slow_state.age_ms` (new) | wetness step | ms, worst | input older than 100 ms: the ghost the user asked about |

Gauges cost one write at load, none in a frame. Errors are worked out in the cook alone. `just bench` and `just bottlenecks` print the passes for B4 and B5.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| BC1 for opaque colour, BC7 for normals | replace by BC7 and BC5; unpacking stays for old files | FLIP 0.050 to 0.025, 3.8° to 1.5° | P2, P1 |
| one mean for mips of all roles in the cook | replace by the modes of K15 | the docs call it wrong | P2 |
| plain copies of demo pictures | delete, but for the list of U5 | `textures.plain_bytes` | P2 |
| z read from normal maps | delete in all five readers | search finds none | P1 |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| P1 | `BC5_UNORM` (new) from cook to card and back to pixels; z worked out in all readers; one wall as lean 2048 beside 4096 | Q1: unpacked blocks equal the card's to 1 of 255. Q2: normals at most 2° off. Q3: the wall, lean 2048 against plain 4096: FLIP at most 0.08 at 1 m, and its flicker in slow motion not above plain. Q4: the demo with old maps, before and after: at most 0.01 | `just render-check "[texture]"`, `just bench demo.materials` | B4 | Q3 fails at 4096 too: the error is in the shader, stop and look |
| P2 | cook by role: sides, formats, mips, `NormalRange` (new), the report; all demos baked so | Q5: B1. Q6: every demo's pictures before and after, FLIP at most 0.05, worst ones judged by a fresh helper, side by side. Q7: polished ball: no step over 8 of 255 between neighbours. Q8: 0 plain textures outside the list | `just test-pr`, `just bench suite.tool.assetc.bench.asset-cook` | cook at most twice today's time | a demo looks worse to that judge: its maps keep their side |
| P3 | leaf sheets in the form of Joins | Q9: 16 kinds take at most 8 MB. Q10: leaf at 30 cm, FLIP at most 0.08 against 2048 plain. Q11: cover of a far leaf within 5 % in every mip | `just render-check "[foliage]"` | 0 ms over plain BC7 | U6 says three sheets: 7.3 MB, still inside |
| P4 | `DetailMap` (new), `DetailScale` (new) on a material, evenness in the cook, refusal in words | Q12: sand and denim at 256 and a tile: B3, and a fresh judge takes them for the same material in 8 of 10 blind pairs. Q13: a page of text is refused and its number said. Q14: B5 | `just bench demo.materials`, `just test` | 0.06 ms | blind pairs under 8 of 10: the slice is dropped, blocks stay |
| P5 | graph materials ship as graphs; levels made on request | Q15: the 14 ground materials take under 400 KB to download. Q16: same picture as cooked, FLIP at most 0.02. Q17: no frame over its usual time by 1 ms | `just bench suite.engine.render.bench.imagegraph_gpu` | 1 ms a frame while making | U7 over 100 ms a level |
| P6 | wet state stepped at 10 Hz and mixed; splashes at once | Q18: drying differs by at most 0.005 from every frame. Q19: age never over 100 ms. Q20: a splash shows in the next frame | `just render-check "[rain]"` | none | the step costs under 0.05 ms today: not worth it, dropped |
| P7 | three rounds of optimisation against B1 to B7, then this page is cut to what is true | Q21: each budget met, or its number and reason written here | `just updates`, `just check-pr` | - | a round gains under 3 % |

**P2, the walk.** Import a model with 4096 maps in Studio. The report says for each map: side, format, error, evenness. Set
`MaxSide` (new) to 4096 on one material: only that one grows. Legal: 4 to 16384, powers of two; 0 is the default; junk is refused with the name.

**P4, the walk.** Pick sand. Set `DetailMap`, `DetailScale` 0.1 to 64 tiles a base tile, `DetailStrength` (new) 0 to 2; 0 is the base alone and
reads no tile. Go near: grains; go back: the same colour, no grid. Then try it on a poster: refused.

## Not doing

- Neural textures, until the row below opens. Page tables. New encoders. HDR and light maps (BC6H).
- Making detail for old low pictures people bring in: a tile is chosen by an author, never made up.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| palettes of 16 / 64 / 256 colours | FLIP 0.069 / 0.042 / 0.026 | an index cannot be mixed, so no hardware mips; 256 only equal BC7 | - |
| 128 or 256 built up to 4096 by a filter | FLIP 0.33 / 0.30, lit 19 to 20 dB | the texels are gone | never for unique pictures |
| a network for each pixel | equal bytes: 2 % lower on 8 pairs; 2 to 4 times the read | above | SDL offers cooperative vectors, or a net is 20 % lower in FLIP at equal bytes |
| a learned upscaler at load | 0.138 / 0.149, 0.258 / 0.256, 0.061 / 0.063 against bicubic | gains nothing one can see, and saves no card memory | a net trained on hundreds of materials |

Probes, results and pictures: `~/.cache/packed-pbr` on the machine that measured (scripts and numbers, no sources).
