# Drawing small and building back up

A view can draw its scene smaller than it shows it. The interface, adornments and
everything after the `upscale` node are still drawn at the size of the view.

## The `upscale` node

Every image a view node draws before `upscale` is held at `scale` times the view's
size. Every node after it works at the full size. A frame has at most one.

| Setting | Values | Default |
|---|---|---|
| `method` | `temporal`, `fsr1`, `fsr2` | `temporal` |
| `scale` | the drawn part of each side, 0.25 to 1 | 0.667 |
| `sharpness` | 0 to 1 | 0.2 |

A scale of 0.5 draws a quarter of the pixels. A scale of 1 with `temporal` is
antialiasing.

| Method | What it is | Good for |
|---|---|---|
| `temporal` | The engine's own. It moves the camera inside a pixel each frame and adds the frames up. | Most games. It is the default. |
| `fsr2` | AMD FidelityFX Super Resolution 2.2.1. It works the same way with more passes. | Fine wires and patterns that hardly move. |
| `fsr1` | AMD FidelityFX Super Resolution 1. It enlarges one frame by its edges. | Where the picture may not lag at all. Thin things flicker. |

The subgraph `engine.upscale` holds the node with the motion it needs. Put it
between the finished scene and the post effects of a frame:

```
node "temporal" "composite" view
set "graph" "engine.upscale"
reads "wormholed" "colour"
reads "volume-lit" "opaque"
reads "depth"
reads "ordered-entities"
reads "lod-instances"
writes "upscaled" "result"
set "scale" "0.5" "upscale"
```

`opaque` is the scene before anything translucent. Where the two differ, such as
in smoke and particles, old frames count for less, because a particle has no
motion of its own to follow.

## The `velocity` node

`velocity` writes how far each pixel moved since the last frame, as a part of the
image. The camera's motion comes from the depth. Opaque parts that moved, posed
their joints or deformed are drawn over it with where they were. It does nothing
when no node reads its image.

## What each view remembers

Each view, portal, viewport and render camera keeps its own history. It starts over
after any of these:

- the camera jumps more than 10 metres or turns more than 45 degrees in one frame
- a script reports a camera cut
- the world, the pipeline or the size changes
- the view was not drawn for 240 frames, which also frees its images

Inside a view, a pixel starts over when something else stood there last frame, or
when the thing it was following has gone by.

A still scene keeps drawing until its picture has settled, two rounds of the
camera's jitter, and then rests: 64 frames at a scale of 0.5.

## What each costs

`just upscale-bench`, on an RTX 4090 and a Ryzen 9 9900X: 4,001 parts at 1280 by
720, a quarter of them moving, drawn at half of each side. Device time of the
fastest of 60 frames with the card at full clocks. The same passes take up to
fifteen times as long while the card saves power, so compare the rows, not a
row with another machine's.

| Frame | All its passes | `velocity` | `upscale` |
|---|---|---|---|
| Full size, no upscaling | 0.17 ms | | |
| `fsr1` | 0.18 ms | 0.015 ms | 0.030 ms |
| `temporal` | 0.19 ms | 0.015 ms | 0.042 ms |
| `fsr2` | 0.22 ms | 0.015 ms | 0.075 ms |

The scene in that table is so cheap that drawing it small saves nothing. Upscaling
pays when a pixel costs more, as it does with traced light.

Finding the rows that moved takes the processor 0.5 ms for 100,000 rows that
stand still and 2.4 ms when all of them move.

The error against the same scene drawn at 16 samples a pixel, from half of each
side at 256 by 160 (root mean square of the displayed value, one is white):

| Picture | Still for 96 frames | While a part crosses it |
|---|---|---|
| Full size, no antialiasing | 0.022 | |
| `fsr1` | 0.035 | |
| `temporal` | 0.015 | 0.015 |
| `fsr2` | 0.010 | 0.018 |

`UpscaleGpu.cpp` holds these and the histories to limits.

## What cannot run here

`render::UpscalerCapabilityOf` answers for every method, with a reason for those
that cannot run, and a frame that names one is refused with the same reason. Studio
lists them under a selected `upscale` node.

| Upscaler | Why not |
|---|---|
| NVIDIA DLSS | Closed libraries that need the Vulkan or D3D12 device itself, made with NVIDIA's extensions on. SDL_GPU gives out neither. The [licence](https://developer.download.nvidia.com/gameworks/NVIDIA-RTX-SDKs-License-23Jan2023.pdf) also forbids passing the libraries on by themselves or under an open source licence. ([programming guide](https://docs.nvidia.com/rtx/ngx/programming-guide/)) |
| Intel XeSS | Closed libraries for Windows that need the device itself. ([developer guide](https://www.intel.com/content/www/us/en/developer/articles/technical/xess-sr-developer-guide.html)) |
| AMD FSR 3 and later | The current [kit](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) ships its upscalers in binary form only. No FSR 3 code was ported. |
