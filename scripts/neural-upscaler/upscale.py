"""What the shaders around the network do, in PyTorch.

Pictures are [N, C, height, width] and the jitter is [N, 2] in drawn pixels. `neural-common.glsl`,
`neural-gather.comp` and `neural-resolve.comp` hold the same sums; `passes.py` compares the two.
"""

import torch
import torch.nn.functional as F


def weighed(colour, range_):
    colour = colour.clamp(0, 65000)
    return colour / (1 + colour.amax(1, keepdim=True) / range_)


def unweighed(colour, range_):
    colour = colour.clamp(0, range_)
    return colour / (1 - colour.amax(1, keepdim=True) / range_).clamp_min(1 / 65000)


def shown(colour):
    """As a display shows light, which is where errors are measured."""
    return colour.clamp(0, 1) ** (1 / 2.2)


def step(edge, over, value):
    """`smoothstep`."""
    part = ((value - edge) / (over - edge)).clamp(0, 1)
    return part * part * (3 - 2 * part)


def to_ycocg(colour, axis):
    r, g, b = colour.unbind(axis)
    return torch.stack([0.25 * r + 0.5 * g + 0.25 * b, 0.5 * r - 0.5 * b, -0.25 * r + 0.5 * g - 0.25 * b], axis)


def from_ycocg(colour, axis):
    y, orange, green = colour.unbind(axis)
    return torch.stack([y - green + orange, y + green, y - green - orange], axis)


def camera_motion(reprojection, jitter, depth, distance, pixel):
    """What `neural-gather.comp` knows of each drawn pixel from where the eye is, how it is turned and
    how wide it sees, now and in the frame before.

    @param reprojection [4, 4] From this frame's clip space to the last one's.
    @param depth        [h, w] The nearest around, as the scene stores it.
    @param distance     [h, w] From the eye.
    @param pixel        The height of a drawn pixel a metre away.
    @return [4, h, w]: the logarithm of how much the picture grew here, how many pixels a point far off
            moved, how many more this surface did, and the logarithm of the metres in a pixel of it.
    """
    height, width = depth.shape
    size = pair(width, height, depth)
    clip = (pixels(height, width, depth) - jitter.view(1, 2, 1, 1)) / size * 2 - 1
    x, y = clip[0, 0], -clip[0, 1]

    def before(at):
        was = torch.einsum("ij,jhw->ihw", reprojection, torch.stack([x, y, at, torch.ones_like(at)]))
        return was[:2] / was[3].clamp_min(1e-9), was[3]

    def moved(place):
        return (torch.stack([x, y]) - place) * 0.5 * size[0]

    here, w = before(depth)
    turned = moved(before(torch.zeros_like(depth))[0])
    across, up = (reprojection[:2, axis, None, None] - here * reprojection[3, axis] for axis in (0, 1))
    area = (across[0] * up[1] - across[1] * up[0]).abs() / w.clamp_min(1e-9) ** 2
    grew = -0.5 * torch.log2(area.clamp_min(1e-6))
    past = torch.linalg.vector_norm(moved(here) - turned, dim=0)
    motion = torch.stack([grew, torch.linalg.vector_norm(turned, dim=0), past]) * (w > 0)
    return torch.cat([motion, torch.log2(distance * pixel)[None]])


def pair(first, second, like):
    return torch.tensor([first, second], device=like.device, dtype=torch.float32).view(1, 2, 1, 1)


def pixels(height, width, like):
    """The middle of every pixel of a picture, [1, 2, height, width]."""
    across, down = (torch.arange(side, device=like.device) + 0.5 for side in (width, height))
    return torch.stack(torch.meshgrid(across, down, indexing="xy"))[None].float()


def bilinear(image, uv):
    grid = (uv * 2 - 1).movedim(1, -1)
    return F.grid_sample(image, grid, mode="bilinear", padding_mode="border", align_corners=False)


def fetch(image, at):
    """`texelFetch` at whole places [N, 2, H, W], held to the picture."""
    count, channels, height, width = image.shape
    across, down = at[:, 0].clamp(0, width - 1).long(), at[:, 1].clamp(0, height - 1).long()
    index = (down * width + across).flatten(1)[:, None].expand(-1, channels, -1)
    return image.flatten(2).gather(2, index).view(count, channels, *across.shape[1:])


def history(image, uv, range_):
    """The last picture by Catmull-Rom in five taps: its weighed colour, and its fourth channel."""
    size = pair(image.shape[3], image.shape[2], image)
    position = uv * size
    centre = torch.floor(position - 0.5) + 0.5
    f = position - centre
    w0 = f * (-0.5 + f * (1 - 0.5 * f))
    w1 = 1 + f * f * (-2.5 + 1.5 * f)
    w2 = f * (0.5 + f * (2 - 1.5 * f))
    w3 = f * f * (-0.5 + 0.5 * f)
    w12 = w1 + w2
    near, middle, far = (centre - 1) / size, (centre + w2 / w12) / size, (centre + 2) / size
    taps = [(middle, middle, w12, w12), (middle, near, w12, w0), (near, middle, w0, w12)]
    taps += [(far, middle, w3, w12), (middle, far, w12, w3)]
    total, weight = 0, 0
    for across, down, wide, high in taps:
        tap = bilinear(image, torch.stack([across[:, 0], down[:, 1]], 1))
        held = wide[:, :1] * high[:, 1:]
        total, weight = total + weighed(tap[:, :3], range_) * held, weight + held
    return (total / weight).clamp_min(0), bilinear(image, middle)[:, 3:4]
