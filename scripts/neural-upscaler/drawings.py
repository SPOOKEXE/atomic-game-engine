"""Made up scenes for what the demos hold too little of: things thinner than a drawn pixel.

A wire that a frame in four hits is a pixel or two of a whole picture, and yet a fence that fades is what one
sees first. So part of every batch is flat layers of fences, bars and discs over each other, still or
sliding, with the hints `temporal-hints.comp` would give for them and the exact picture.
"""

import math

import torch

from upscale import fetch, pair, pixels, step

LAYERS = 7
# Samples of the truth in each output pixel, in each direction.
FINE = 4


def uniform(low, high, *shape, device):
    return torch.rand(shape, device=device) * (high - low) + low


def chance(odds, *shape, device):
    return torch.rand(shape, device=device) < odds


class Scenes:
    """A batch of scenes. Lengths are in drawn pixels, and the first layer is the nearest."""

    def __init__(self, count, frames, size, device):
        def each(low, high, *shape):
            return uniform(low, high, count, LAYERS, *shape, device=device)

        self.count, self.device = count, device
        self.centre = each(0, size, 2)
        turn = torch.where(chance(0.4, count, LAYERS, device=device), each(-0.05, 0.05), each(0, math.pi))
        turn = turn + math.pi / 2 * torch.randint(0, 2, turn.shape, device=device)
        self.across = torch.stack([turn.cos(), turn.sin()], -1)
        self.wide, self.long = torch.exp2(each(-3.5, 3.5)), torch.exp2(each(3, 7))
        # Apart far enough to leave gaps.
        self.apart = torch.maximum(self.wide * 1.7, torch.exp2(each(1.2, 4.5)))
        self.fence, self.disc = chance(0.5, count, LAYERS, device=device), chance(0.15, count, LAYERS, device=device)
        self.colour = torch.exp2(each(-5, 0.7, 1)) * each(0.25, 1, 3)
        self.pattern, self.strength = each(-2.4, 2.4, 2), each(0, 1) ** 2 * 0.9
        # The last layer is the ground, which is everywhere.
        self.pattern[:, -1] *= 0.5

        # The eye moves in some scenes and some layers move by themselves, for part of the time.
        def moving(odds, low, high, *shape):
            angle = uniform(0, 2 * math.pi, count, *shape, device=device)
            speed = torch.exp2(uniform(low, high, count, *shape, device=device))
            speed = speed * chance(odds, count, *shape, device=device)
            began = torch.randint(-frames, frames, (count, *shape, 1), device=device)
            ended = began + torch.randint(3, 3 * frames, (count, *shape, 1), device=device)
            time = torch.arange(frames, device=device)
            going = ((time >= began) & (time < ended))[..., None]
            return torch.stack([angle.cos(), angle.sin()], -1)[..., None, :] * speed[..., None, None] * going

        nearness = each(0.2, 1.6).sort(1, descending=True).values
        # As if the ground were far off and what is nearer stood that much closer to the eye.
        self.turned = nearness[:, -1:].expand(-1, LAYERS)
        self.past = nearness - self.turned
        self.metres = uniform(-9, -2, count, 1, device=device) - torch.log2(self.past + 0.02)
        self.camera = moving(0.5, -4, 2.3)[:, None] * nearness[..., None, None]
        own = moving(0.2, -3, 2.3, LAYERS)
        own[:, -1] = 0
        self.speed = self.camera + own
        self.own = torch.linalg.vector_norm(own, dim=-1)
        self.offset = self.speed.cumsum(2)
        # What has no motion to follow, such as a shadow, and a light that is switched.
        self.unseen = chance(0.12, count, LAYERS, device=device)
        self.unseen[:, -1] = False
        switched = torch.randint(1, 8 * frames, (count, 1), device=device)
        after = torch.arange(frames, device=device) >= switched
        self.light = torch.where(after, torch.exp2(uniform(-1.5, 1.5, count, 1, device=device)), 1.0)

    def look(self, points, frame):
        """The colour at `points` [N, 2, ...] and the nearest layer that has a motion."""
        colour = torch.zeros(self.count, 3, *points.shape[2:], device=self.device)
        nearest = torch.full((self.count, 1, *points.shape[2:]), LAYERS - 1, device=self.device)
        shape = (-1, *[1] * (points.dim() - 2))
        for layer in reversed(range(LAYERS)):
            place = self.centre[:, layer] + self.offset[:, layer, frame]
            x, y = points[:, 0] - place[:, 0].view(shape), points[:, 1] - place[:, 1].view(shape)
            cos, sin = (self.across[:, layer, axis].view(shape) for axis in (0, 1))
            wide, long, apart = (side[:, layer].view(shape) for side in (self.wide, self.long, self.apart))
            along, over = y * cos - x * sin, x * cos + y * sin
            within = over - apart * torch.round(over / apart).clamp(-4, 4)
            within = torch.where(self.fence[:, layer].view(shape), within, over)
            covered = (within.abs() < wide / 2) & (along.abs() < long / 2)
            disc = x * x + y * y < (long / 4) ** 2
            covered = torch.where(self.disc[:, layer].view(shape), disc, covered)
            if layer == LAYERS - 1:
                covered = torch.ones_like(covered)
            wave = torch.sin(x * self.pattern[:, layer, 0].view(shape) + y * self.pattern[:, layer, 1].view(shape))
            shade = 1 + self.strength[:, layer].view(shape) * wave
            made = self.colour[:, layer].view(self.count, 3, *shape[1:]) * shade[:, None]
            colour = torch.where(covered[:, None], made, colour)
            solid = covered & ~self.unseen[:, layer].view(shape)
            nearest = torch.where(solid[:, None], layer, nearest)
        return colour * self.light[:, frame].view(self.count, 1, *shape[1:]), nearest

    def of(self, values, layer):
        """The value of the layer at each pixel. @param values [N, LAYERS, ...] @param layer [N, 1, h, w]"""
        picked = values.view(self.count, LAYERS, -1).gather(
            1, layer.flatten(1)[..., None].expand(-1, -1, values.shape[2:].numel())
        )
        return picked.movedim(1, 2).reshape(self.count, -1, *layer.shape[2:])

    def eye(self, frame, layer):
        """What `camera_motion` would say of the layer at each pixel. The eye slides here, so nothing grows."""
        went = torch.linalg.vector_norm(self.camera[:, -1, frame], dim=-1, keepdim=True) / self.turned
        said = torch.stack([torch.zeros_like(went), went * self.turned, went * self.past, self.metres], -1)
        return self.of(said, layer)


def draw(count, frames, size, jitter):
    """What a run of a demo gives, already cut: drawn, truth and a history to start from.

    @param jitter [N, frames + 1, 2], the first of the frame before.
    """
    device = jitter.device
    scenes = Scenes(count, frames + 1, size, device)
    cells = pixels(size, size, jitter).expand(count, -1, -1, -1)
    fine = (pixels(2 * size * FINE, 2 * size * FINE, jitter) / (2 * FINE)).expand(count, -1, -1, -1)
    drawn, truth, kept = [], [], None
    for frame in range(frames + 1):
        shift = jitter[:, frame].view(-1, 2, 1, 1)
        colour, own = scenes.look(cells - shift, frame)
        around = -torch.nn.functional.max_pool2d(-own.float(), 3, 1, 1).long()
        picture = scenes.look(fine, frame)[0]
        truth.append(torch.nn.functional.avg_pool2d(picture, FINE))
        itself = scenes.of(scenes.own[:, :, frame], around)
        moves = itself
        if kept is not None:
            speed = scenes.of(scenes.speed[:, :, frame], around)
            camera = scenes.of(scenes.camera[:, :, frame], around)
            before = cells - shift - speed + jitter[:, frame - 1].view(-1, 2, 1, 1) - 0.5
            taps = [fetch(kept[0], torch.floor(before) + pair(x, y, before)) for x in (0, 1) for y in (0, 1)]
            hidden = (torch.stack(taps).amax(0) < around).float()
            there, moved, late = (fetch(image, torch.round(before)) for image in kept[1:])
            left = (moved - itself).abs() / (1 + 0.5 * torch.maximum(moved, itself))
            past = scenes.of(scenes.camera[:, :, frame], there) - camera
            nearer = there < around
            left = torch.where(nearer, left.maximum(torch.linalg.vector_norm(past, dim=1, keepdim=True)), left)
            left = torch.where(nearer, left.maximum(late), left)
            moves = torch.where(nearer, moves, moves.maximum(0.8 * late))
            hidden = hidden.maximum(step(0.15, 0.3, left))
            clear = torch.zeros_like(hidden)
            eye = scenes.eye(frame, around)
            drawn.append(torch.cat([colour, speed / size, hidden, clear, itself, moves, eye], 1))
        kept = own, around, itself, moves
    held = uniform(1, 32, count, 1, 1, 1, device=device) * chance(0.6, count, 1, 1, 1, device=device)
    start = torch.cat([truth[0], held.expand(-1, -1, 2 * size, 2 * size)], 1) * (held > 0)
    return torch.stack(drawn, 1), torch.stack(truth[1:], 1), start
