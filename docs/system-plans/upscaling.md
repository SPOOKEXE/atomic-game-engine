# Upscaling for players: a choice of upscaler, drawn size and target size

Status: in work for v0.28, started 2026-12-30.

## What there is and what is missing

The `upscale` node draws a scene small and builds it up with `temporal`, `fsr1` or `fsr2`
([RENDERING_PRESETS.md](../engine/RENDERING_PRESETS.md#the-upscale-node)). A frame's author picks the method and the
scale. A player cannot, a server cannot, a game can only with its rays on, and no method uses a neural network.

The docs said DLSS cannot run on SDL_GPU, because SDL gives out neither the device nor a say in its extensions. That
is no longer true, and a probe on this machine showed it (RTX 4090, Linux driver 620.73, DLSS 310.9.16):

- SDL 3.4 takes a list of device extensions. DLSS asks for `VK_NVX_binary_import`, `VK_NVX_image_view_handle`,
  `VK_KHR_buffer_device_address` and `VK_KHR_push_descriptor`, and starts on an instance of Vulkan 1.0.
- Our own SDL patch already hands out the device and the native command buffer. Only the native image is missing.

## Decisions

| | Question | Decision |
|---|---|---|
| D1 | Who decides? | The player, then the game's `Lighting`, then the frame. A server's settings write `Lighting` |
| D2 | What is chosen? | An upscaler, the drawn part of each side, the lines it is built up to, and sharpness |
| D3 | Which sizes? | Each upscaler has a list. A size that is not on it moves to the nearest that is |
| D4 | A target that is not the window's size? | The picture is built up to the target and then fitted to the window. The interface stays at the window's size |
| D5 | DLSS files? | Never in this repository. `MONO_DLSS_SDK` names a copy of NVIDIA's SDK, and a build without it says so |
| D6 | An AI upscaler on every card? | `neural`: a small network of our own, trained on our own frames, in compute shaders |
| D7 | A choice that cannot run here? | The next best that can, with the reason in the log and in the settings |

D5 follows the [licence](https://developer.download.nvidia.com/gameworks/NVIDIA-RTX-SDKs-License-23Jan2023.pdf): the
library may be passed on inside an application (1c, 2), not by itself (4b) and not under an open source licence (4e).
Who releases a game with it has to tell NVIDIA first and show their mark (supplement, 3 and 6).

## Sizes

| Upscaler | Drawn part of each side | Why |
|---|---|---|
| `temporal` | 100, 77, 67, 58, 50, 33, 25 % | any from 25 to 100 |
| `fsr1` | 77, 67, 58, 50 % | AMD's four modes |
| `fsr2` | 100, 67, 58, 50, 33 % | AMD's modes, and 100 as antialiasing |
| `neural` | 50 % | the network doubles each side and does nothing else |
| `dlss` | 100, 67, 58, 50, 33 % | the SDK answers 50 to 100 %, or exactly a third |

Targets: the window, 720, 1080, 1440 or 2160 lines, in the window's own shape.

## Pieces

| | Piece | Done when |
|---|---|---|
| S1 | `scene::UpscaleOptions` on `Lighting`: properties, enum, saving, replication, lists of sizes | a server's choice reaches a client, and a `LocalScript` overrides it for its own player |
| S2 | A view with a target of its own: drawn, built up, fitted | a picture built up to twice the window and fitted is nearer to the reference than one built up to the window |
| S3 | The choice over any frame: `UpscaledDocument` | it works on every built-in 3D frame and a game's own, and says why where it cannot |
| S4 | Client: settings, command line and menu. Server: settings. Studio: Client Settings and preferences | each is tested without a window |
| S5 | `dlss` | the same test limits as `fsr2` on an NVIDIA card, and a clean refusal on any other |
| S6 | `neural` | at least 10 % less error than `temporal` on scenes it was not trained on, else it does not ship |
| S7 | Guide, skill rows, notices, benchmark rows | `just skills-check` |

## The network

`temporal` stays as it is and keeps the history. The network cleans its picture before it is shown and never feeds the
history, so its mistakes cannot add up, and it can be trained on single pictures. It works on drawn pixels: the four
output pixels of each go in as channels and come out as a correction.

It is trained on frames of the built-in demos against the same frame drawn at sixteen samples a pixel. The weights are in the shader.
Nothing in it comes from another model, so there is no licence but ours.

## Not built

| Upscaler | Why |
|---|---|
| FSR 4 | [AMD's SDK 2.4](https://gpuopen.com/amd-fsr-sdk/) has Vulkan, as signed Windows libraries. It could follow the road of `dlss` on Windows, and nobody could test it here |
| XeSS | the same: libraries for Windows |
| A scale that follows the frame time | stays in v0.29: it needs a device time that does not move with the card's power saving |
