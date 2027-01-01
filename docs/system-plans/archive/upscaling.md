# Upscaling for players: a choice of upscaler, drawn size and target size

Status: built on 2026-12-30, S1 to S7. `neural` passed its gate and ships. How to use it all is in
[RENDERING_PRESETS.md](../../engine/RENDERING_PRESETS.md#choosing-an-upscaler).

## What there is and what is missing

The `upscale` node draws a scene small and builds it up with `temporal`, `fsr1` or `fsr2`
([RENDERING_PRESETS.md](../../engine/RENDERING_PRESETS.md#the-upscale-node)). A frame's author picks the method and the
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
| S6 | `neural` | at least 10 % less error than `temporal`, still and moving, on demos it was not trained on, no more flicker, and 2 ms at 1440 lines, else it does not ship |
| S7 | Guide, skill rows, notices, benchmark rows | `just skills-check` |

## The network

`neural` is temporal: it takes the place of the fixed rules by which `temporal` mixes this frame with the history, and it
carries a small state of its own from frame to frame. It does not paint. For each output pixel it answers how much of the
history to keep and which of this frame's nearby samples to take, so a wrong answer is blurred or aliased and never a
colour that was not drawn.

A tracker such as [CoWTracker2](https://facebookresearch.github.io/cowtracker2/) finds from video where every point went, which
of them are hidden and which move by themselves. The engine knows all three for every pixel, so the network is told
instead of having to guess:

| Input, per drawn pixel | From |
|---|---|
| this frame's colour, and where in the pixel it was sampled | the scene and the camera's jitter |
| the history's colour at this place, and how many frames are in it | the last output, moved by the exact velocity |
| whether this place was hidden before | the last depth against this one, moved by the velocity |
| the darkest and the lightest it was around here lately | a box of colours that closes bit by bit |
| how the thing moves by itself, and how that changed since the last frame | the velocity less the camera's part: rigid bodies, bones and cloth are in it |
| what the camera did since the last frame, see below | its position, rotation and field of view, now and then |
| the network's own state | its last output, moved the same way |

The camera is told as each pixel feels it, in four numbers `neural-gather.comp` makes from the matrix between the two
frames' views and from the depth: how much the picture grew here (coming nearer, or zooming in), how far a point far off
moved (turning), how much more this surface did (sliding past), and how many metres one pixel covers (the field of view
and the distance). The bare position and angles would tell a pixel nothing but which demo it is in, and a network that
learnt those by heart would fail in every other game.

Entity ids were left out: the depth already told where one thing had covered another. In training, the two
inputs of a thing's own motion brought no gain that could be measured. They stay, as they cost next to nothing.

It has two layers of 24 channels at the drawn size and one more that answers, 13,752 multiply-adds a drawn pixel. The box
of colours is there for things thinner than a drawn pixel: most frames miss them, and the colours of one frame alone
would trim them away. For the same reason it was also trained on drawn fences, bars and discs.

What no velocity describes (particles, water, moving shadows, reflections) is what it has to learn from the colours.

It is trained on runs of consecutive frames of the built-in demos, against the same frames drawn at sixteen samples a pixel,
with whole demos kept back to judge it. The weights are in the shader. Nothing in it comes from another model, so there is
no licence but ours: the code and weights of CoWTracker2 and
[ActionMeshV2](https://actionmeshv2.rsabathier.com/) are for noncommercial research only, and both run on finished video.

Judged once on eight demos that neither trained nor chose it, mean change of the error:

| | against `temporal` | against `fsr2` |
|---|---|---|
| Settled | -27 % | -14 % |
| Moving | -26 % | -13 % |
| Flicker | -20 % | -10 % |

`fsr2` is still better on two of the eight when settled, RainYard and Workshop. Fast small parts leave short faint trails,
weaker than those of `temporal`; `fsr2` leaves none.

A frame at 125 a second has 8 ms for everything. The upscaler gets 2 of them at 1440 lines on the RTX 4090, and at most 4 at
2160. It takes 0.73 and 1.6.

## Not built

| Upscaler | Why |
|---|---|
| FSR 4 | [AMD's SDK 2.4](https://gpuopen.com/amd-fsr-sdk/) has Vulkan, as signed Windows libraries. It could follow the road of `dlss` on Windows, and nobody could test it here |
| XeSS | the same: libraries for Windows |
| A scale that follows the frame time | stays in v0.29: it needs a device time that does not move with the card's power saving |
