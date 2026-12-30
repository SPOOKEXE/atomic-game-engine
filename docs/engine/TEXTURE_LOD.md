# Texture detail and memory

A large scene has more texture detail than the GPU can hold, and shows little of it at one time. The
renderer keeps each large texture at the mip level that the picture needs, inside a fixed budget. This
page explains how to set the budget, how to read what it does, and how to make smaller levels that stay
correct.

## Set the budget

The client streams texture detail by default. Two options control it, and a third sets the filtering:

| Option | Default | Effect |
|---|---|---|
| `--texture-streaming-mib` | 384 | GPU memory for content textures. 0 keeps every texture whole. |
| `client::Options::TextureStreamingUploadBytes` | 8 MiB | The most that one frame uploads. |
| `--texture-anisotropy` | 4 | How many places a material reads along a surface seen at a low angle, 1 to 16. |

A host with its own renderer calls `engine::render::SetTextureStreaming`. Textures whose mip chain is
larger than the base side (256 pixels) stream. Textures without a mip chain, and small ones, stay whole.

The budget covers everything the table holds on the GPU: textures that do not stream, new levels on
their way in, and old levels that a frame in flight can still read.

The budget limits detail, not what a scene must have. These are held even when they are larger than the
budget together: textures that do not stream, and the smallest levels of each texture that does, up to
an eighth of the base side. When `textures.streaming.held_bytes` stays over
`textures.streaming.budget_bytes`, use a larger budget, or give the textures without mips a mip chain.

## Ground and roads at a low angle

Far ground covers many texels along the view and few across it. Plain filtering uses the larger of the
two numbers, so the ground becomes blurred. A material instead reads each texture at up to four places
along the ground and uses the smaller number. A larger `--texture-anisotropy` keeps the ground sharp
further away and costs more GPU time. 1 is plain filtering.

This is for the textures of materials. The interface, particles and post processing do not use it, and
a surface with `ResampleMode` set to `Pixelated` stays pixelated. A host with its own renderer calls
`engine::render::SetTextureAnisotropy`.

The budget needs no change for it. A view asks for a level by depth only, as if each surface faced the
camera, and that is the level that a read at a low angle uses. Near the edge of a wide picture such a read
could use a slightly finer one. That is not asked for: it costs up to four times the memory, and the
picture is the same to within one step of colour.

## What decides the level

Each frame, every view asks for the detail of what it draws: the camera, mirrors, portals and render
cameras. The level comes from three numbers:

- the depth of the nearest point of the part's box, along the direction of the view
- the size of one pixel at that depth, from the view's own projection and height
- how much of the texture one unit of the mesh covers, measured from its texture coordinates

A material with its own shader can lay out a texture in its own way. The renderer takes one copy of the
texture to cover at least four units there.

A part outside the picture asks for detail two levels coarser than it would inside it.

A moving camera also asks, for later, for what it passes in the next 30 frames. This detail loads after
everything the picture lacks now, and only while the budget has room. A jump of the camera is not taken
as speed. Flight at a steady speed is not a jump, however fast it is.

A texture that a user interface, a particle or a projected decal draws is loaded whole, because nothing
says how large it appears. This is also so when a distant part wears the same texture.

A view whose camera, mirrors and parts are the same as in the frame before asks for the same again, and
reads no part to do it. The host says that the parts are the same with `View::InstanceRevision`.

When the budget is full, detail goes in this order:

1. levels finer than any view asks for, now or later
2. levels that a moving camera asks for later, the smallest on the screen first
3. levels that views ask for now, one from each texture at a time, the smallest on the screen first
4. levels under the base side, down to an eighth of it

A new level uploads in rows over as many frames as the limit needs, and is used when all of it is on the
GPU. It then blends in over 12 frames, and blends out before it goes, so a change of level does not
show as a jump. Plants are the exception: their pictures change level at once.

To change a level, the GPU holds the old and the new copy of a texture for a few frames. The renderer
keeps that much of the budget free, so a change of level does not go over it. Set the budget to at least twice the
largest texture that the scene shows at full size.

## Before a teleport

The renderer cannot see a teleport coming. `engine::render::PrewarmTexture` holds a texture at a level
for a number of frames, before the camera arrives.

## Read the state

`engine::render::TextureStreamingTotals` gives the budget, the bytes held now, the highest value since
the budget was set, the bytes uploaded in the last frame, and how many textures are coarser than views
ask. `engine::render::TextureStreaming` gives the requested and the resident level of one texture.

The same values are metrics: `textures.streaming.budget_bytes`, `textures.streaming.held_bytes`,
`textures.streaming.waiting`, `textures.streaming.rows_read` (parts weighed against a camera in the last
frame), `textures.streaming.rows_named` (parts whose textures were looked up again, none while the parts
of a world stay as they are) and `textures.streamed_bytes`. To read them from a running client, start it
with `--mcp-port 8799` and call the MCP tool `metrics_read` with the prefix `textures.`. Held bytes are
also reported with a budget of 0, so you can see what a scene takes whole before you choose a budget.

## What it costs and saves

`BlockValley` for 500 frames at 1280 by 720, headless, with the camera of the demo:

| Budget | Most held | Held at the end | `Renderer::Render views`, mean |
|---|---|---|---|
| 0 (off) | 63.4 MiB | 63.4 MiB | 1.94 to 3.28 ms |
| 384 MiB | 27.7 MiB | 22.4 MiB | 2.44 to 2.81 ms |
| 48 MiB | 27.4 MiB | 22.4 MiB | 2.56 to 4.12 ms |

The range is over three rounds in a different order each. They ran on an RTX 4090 with the `dev` preset
(Debug) while other builds kept the CPU load average between 67 and 94, so the frame times differ by
less than their noise. Two spans show the cost itself: `texture demand` takes 0.18 to 0.27 ms a frame on
the CPU, and `texture streaming` 0.04 to 0.07 ms.

This scene needs less than either budget, so both hold the same. The renderer test "a fast ride and a
teleport through a textured town stay in budget and never pop" covers a budget that is too small: 12 MiB
for textures of 128 MiB. Run it with `test_render "[town-ride]"`.

## Make smaller levels that stay correct

An ordinary mip chain averages the stored bytes. That is wrong for most maps. `image.reduce` in an image
graph halves an image `levels` times, from 1 to 6, in the way its `map` needs:

| `map` | How pixels are averaged |
|---|---|
| `colour` | As light, weighted by alpha. Colour under transparent pixels does not bleed in. |
| `data` | As numbers. |
| `normal` | As directions, then brought back to unit length. |
| `roughness` | As squared GGX alpha, in `channels`. With the normal map on the Normal input, roughness rises by the detail that the normals lose. |
| `cutout` | As `colour`, and the share of pixels at or above `threshold` stays the same in each 8 by 8 tile. |

Without the roughness correction a bumpy surface turns shiny in the distance, because its averaged normals
are flat. The method is Toksvig's ([Mipmapping Normal
Maps](https://developer.download.nvidia.com/whitepapers/2006/Mipmapping_Normal_Maps.pdf)) in the von
Mises-Fisher form of David Neubelt and Matt Pettineo ([Crafting a Next-Gen Material Pipeline for The
Order: 1886](https://blog.selfshadow.com/publications/s2013-shading-course/rad/s2013_pbs_rad_notes.pdf)).
Their notes and their code differ by a factor of two. This engine adds 2 / κ to squared alpha, which is
twice the variance of the slopes while they are gentle. `imagegraph/tests/Reduce.cpp` checks it against
bumps of known slope: within 12 % of squared alpha up to a slope of 0.3. At a slope of 0.6 the stored
roughness is 7 % too low, so very steep detail stays a little too smooth.

Without the cutout correction leaves and fences get thinner with distance. Ignacio Castaño described the
problem and a correction for a whole level ([Computing Alpha
Mipmaps](https://www.ludicon.com/castano/blog/articles/computing-alpha-mipmaps/)). `image.reduce` makes
the correction for each tile, so a part of a texture cannot take coverage from another part.

## Fewer maps

Two arrangements read fewer textures:

- Put roughness, occlusion and metalness into the channels of one image with `image.channels`, and set it
  as `PackedPbrMap` with its channel numbers. The material then reads one data texture instead of three.
- Give a coarse mesh level its own sheet. A mesh in `Lod1MeshId` to `Lod3MeshId` whose submesh names a
  texture wears that texture when the part names none, so one reduced and merged sheet can serve the
  whole far model.

The renderer does not unbind a map that is too far away to matter. The map falls to its coarsest kept
level, which is at most 32 pixels across with the default base side.
