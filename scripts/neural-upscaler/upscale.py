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
