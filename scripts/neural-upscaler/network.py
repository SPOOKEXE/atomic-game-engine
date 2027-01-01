"""The network, and the picture made with the weights it answers. See docs/engine/RENDERING_PRESETS.md."""

import torch
import torch.nn.functional as F
from torch import nn

from upscale import bilinear, fetch, from_ycocg, history, pair, pixels, step, to_ycocg, unweighed, weighed

# What a drawn pixel gives: its colour, the jitter, four output pixels of history with their weights,
# whether something else stood here, how translucent it is, three speeds, what the network kept for
# itself, the darkest and the lightest it was around here lately, and what `camera_motion` says.
OWN = 6
CAMERA = 4
INPUTS = 3 + 2 + 12 + 4 + 5 + OWN + 2
# What goes on to the next frame at the drawn size: what the network keeps for itself, and the box of
# the colours lately, low and high.
STATE = OWN + 6
# For each of its four output pixels: a weight for nine drawn samples, one for the history and how
# much of that is trimmed to the colours lately. For the drawn pixel: how fast the box of those closes
# on this frame's, and what to keep.
ANSWERS = 11
OUTPUTS = 4 * ANSWERS + OWN + 1
# How much of the way the box of the colours lately closes on a frame's, at the most, where all is still.
CLOSES_STILL = 0.15
TAPS = [(x, y) for y in (-1, 0, 1) for x in (-1, 0, 1)]
SPOTS = [(-0.25, -0.25), (0.25, -0.25), (-0.25, 0.25), (0.25, 0.25)]


class Network(nn.Module):
    """Two layers of 3x3 and one of 1x1 at the drawn size.

    @param channels  Of the layers, in fours: a pass writes one image for each four, and eight is
                     the most it can write.
    @param range_    The colour that counts for half in a mean.
    @param most_kept About how many frames a still pixel averages.
    @param closes_moving What `CLOSES_STILL` is where the picture moves. Less keeps more of a thin
                     thing the eye passes, and more of what a shadow left.
    @param camera    Whether it is told how the eye moved.
    """

    def __init__(self, channels=24, range_=4.0, most_kept=32.0, closes_moving=0.5, camera=True):
        super().__init__()
        self.settings = {"channels": channels, "range_": range_, "most_kept": most_kept, "closes_moving": closes_moving}
        self.settings["camera"] = camera
        self.range, self.most_kept, self.closes_moving = range_, most_kept, closes_moving
        self.first = nn.Conv2d(INPUTS + CAMERA * camera, channels, 3, padding=1, padding_mode="replicate")
        self.middle = nn.Conv2d(channels, channels, 3, padding=1, padding_mode="replicate")
        self.last = nn.Conv2d(channels, OUTPUTS, 1)
        # Untrained it answers next to nothing, which is a fixed filter that already works.
        with torch.no_grad():
            self.last.weight *= 0.05
            self.last.bias.zero_()

    def multiply_adds(self):
        """Of one drawn pixel."""
        channels = self.settings["channels"]
        return 9 * self.first.in_channels * channels + 9 * channels * channels + channels * OUTPUTS

    def start(self, count, height, width, device):
        """The picture and the state before the first frame."""
        last = torch.zeros(count, 4, 2 * height, 2 * width, device=device)
        return last, self.state_of(last)

    def state_of(self, last):
        """About the state that a picture somebody else built up would have come with."""
        split = to_ycocg(weighed(last[:, :3], self.range), 1)
        low, high = -F.max_pool2d(-split, 6, 2, 2), F.max_pool2d(split, 6, 2, 2)
        return torch.cat([torch.zeros_like(low), torch.zeros_like(low), low, high], 1)

    def forward(self, drawn, jitter, last, state):
        """One frame.

        @param drawn  [N, 13, h, w]: colour, motion in parts of the picture, whether something else
                      stood here, translucency, the surface's own motion in pixels, that of late, and what
                      `camera_motion` gives.
        @param last   [N, 4, 2h, 2w]: the picture before, and how much was added up in it.
        @return The picture and the state, for the next frame too.
        """
        count, _, height, width = drawn.shape
        small, large = pair(width, height, drawn), pair(2 * width, 2 * height, drawn)
        shift = jitter.view(-1, 2, 1, 1)

        # neural-gather.comp
        middle = pixels(2 * height, 2 * width, drawn)
        hint = fetch(drawn[:, 3:6], torch.floor(middle / 2 + shift))
        before = middle / large - hint[:, :2]
        kept = (1 - hint[:, 2:3]) * on_picture(before)
        held, age = history(last, before, self.range)
        held, age = torch.where(kept > 0, held, torch.zeros_like(held)), age * kept
        cell = pixels(height, width, drawn) / small - drawn[:, 3:5]
        stays = on_picture(cell) * (1 - drawn[:, 5:6])
        state = bilinear(state, cell)
        own, low, high = state[:, :OWN] * stays, state[:, OWN : OWN + 3], state[:, OWN + 3 :]
        colour = weighed(drawn[:, :3], self.range)
        speed = torch.linalg.vector_norm(drawn[:, 3:5] * small, dim=1, keepdim=True)
        inputs = [
            root(colour),
            shift.expand(count, -1, height, width),
            F.pixel_unshuffle(root(held), 2),
            F.pixel_unshuffle(age / self.most_kept, 2),
            drawn[:, 5:6],
            drawn[:, 6:7] * 0.5,
            soft(speed),
            soft(drawn[:, 7:9]),
            own,
            root(low[:, :1]) * stays,
            root(high[:, :1]) * stays,
        ]
        if self.settings["camera"]:
            grew, motion, metres = drawn[:, 9:10], drawn[:, 10:12], drawn[:, 12:13]
            inputs += [grew / (0.02 + grew.abs()), soft(motion), ((metres + 9) / 11).clamp(0, 1)]

        answers = self.last(F.relu(self.middle(F.relu(self.first(torch.cat(inputs, 1))))))

        # neural-resolve.comp
        own = torch.tanh(answers[:, 4 * ANSWERS :][:, :OWN])
        closes = torch.sigmoid(answers[:, -1:] + 0.5)
        answers = answers[:, : 4 * ANSWERS].view(count, 4, ANSWERS, height, width)
        around = F.pad(colour, (1, 1, 1, 1), mode="replicate")
        around = torch.stack([around[:, :, 1 + y :, 1 + x :][:, :, :height, :width] for x, y in TAPS], 1)
        taps = torch.tensor(TAPS, device=drawn.device).view(1, 1, 9, 2)
        spots = torch.tensor(SPOTS, device=drawn.device).view(1, 4, 1, 2)
        away = taps - jitter.view(-1, 1, 1, 2) - spots
        near = -9.16 * (away * away).sum(-1).view(-1, 4, 9, 1, 1)
        weights = torch.exp(near + answers[:, :, :9].clamp(-8, 4))
        held = F.pixel_unshuffle(held, 2).view(count, 3, 4, height, width).movedim(1, 2)
        # A wire thinner than a drawn pixel is missed by most frames, so the colours of one frame
        # alone would trim it away. The box of the frames before closes on this one's bit by bit.
        box = to_ycocg(around, 2)
        darkest, lightest = box.amin(1), box.amax(1)
        # While nothing moves it may only do so slowly, unless both of its ends went the same way, for
        # then the light changed: a wire hit or missed moves one of them. The network by itself gives
        # wires up, as they are too few to weigh in an error.
        brighter = torch.minimum(darkest[:, :1] - low[:, :1], lightest[:, :1] - high[:, :1])
        dimmer = torch.minimum(low[:, :1] - darkest[:, :1], high[:, :1] - lightest[:, :1])
        relit = torch.maximum(brighter, dimmer) / (lightest[:, :1] - darkest[:, :1] + 0.02)
        most = CLOSES_STILL + (self.closes_moving - CLOSES_STILL) * step(0.02, 1, 2 * speed)
        held_back = (1 - most) * (1 - drawn[:, 6:7].clamp_max(1)) * (1 - step(0.2, 0.6, relit))
        closes = 1 - stays * (1 - closes * (1 - held_back))
        low = torch.minimum(low + (darkest - low) * closes, darkest)
        high = torch.maximum(high + (lightest - high) * closes, lightest)
        trimmed = to_ycocg(held, 2).maximum(low[:, None]).minimum(high[:, None])
        trimmed = from_ycocg(trimmed, 2)
        held = held + (trimmed - held) * torch.sigmoid(answers[:, :, 10:11] - 1)
        kept = F.pixel_unshuffle(age, 2) * torch.sigmoid(answers[:, :, 9] + 3)
        total = weights.sum(2) + kept
        mean = torch.einsum("nskhw,nkchw->nschw", weights, around) + held * kept[:, :, None]
        mean = F.pixel_shuffle((mean / total[:, :, None]).movedim(2, 1).flatten(1, 2), 2)
        total = F.pixel_shuffle(total, 2).clamp_max(self.most_kept)
        return torch.cat([unweighed(mean, self.range), total], 1), torch.cat([own, low, high], 1)


def root(colour):
    return colour.clamp_min(1e-8).sqrt()


def soft(motion):
    return motion / (1 + motion)


def on_picture(uv):
    return ((uv >= 0) & (uv <= 1)).all(1, keepdim=True)


def save(network, path, **more):
    path.parent.mkdir(parents=True, exist_ok=True)
    torch.save({"weights": network.state_dict(), "settings": network.settings, **more}, path)


def load(path, device="cpu"):
    kept = torch.load(path, map_location=device)
    # The first networks were not told how the eye moved.
    network = Network(**{"camera": False, **kept["settings"]}).to(device)
    network.load_state_dict(kept["weights"])
    return network.eval()
