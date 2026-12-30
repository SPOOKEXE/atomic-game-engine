"""Trains a network on what `capture.py` wrote: `uv run train.py NAME`.

It learns through time: a sample is a square cut out of consecutive frames, and what the network leaves
for the next frame is the next frame's input.
"""

import argparse
import queue
import threading
import time

import numpy as np
import torch
import torch.nn.functional as F

from demos import CHOOSE, DATA, LENGTH, TRAIN
from drawings import draw
from judge import judge, on_device, report
from network import Network, save
from upscale import weighed

# Side of the squares the detail of a picture is measured in, in output pixels.
CELL = 32


def seen(picture):
    """What an error is measured in: about as a tone mapped display shows it."""
    return weighed(picture[:, :3], 1.0).clamp_min(1e-8).sqrt()


def other_content(made, truth):
    """Where the truth shows something else than the drawn frames did, 1 for a pixel to leave out.

    A script's own shader may draw by the pixel, so its pattern depends on the size it is drawn at.
    """
    means = F.avg_pool2d(seen(made) - seen(truth), 16, 8, 8, count_include_pad=False)
    apart = means.abs().amax(1, keepdim=True)
    return F.interpolate(F.max_pool2d(apart, 3, 1, 1), size=made.shape[-2:], mode="nearest") > 0.05


class Run:
    """One run of consecutive frames, and where in it there is something to see."""

    def __init__(self, inputs):
        folder, first = inputs.parent, inputs.stem.removeprefix("in-")
        self.drawn, self.truth, self.start = (
            np.load(folder / f"{kind}-{first}.npy", mmap_mode="r") for kind in ("in", "ref", "start")
        )
        self.jitter = np.load(folder / f"jitter-{first}.npy")
        picture = seen(on_device(self.truth[LENGTH // 2], "cpu")[None])
        steps = (picture[..., 1:, :-1] - picture[..., :-1, :-1]).abs()
        steps += (picture[..., :-1, 1:] - picture[..., :-1, :-1]).abs()
        detail = F.avg_pool2d(steps.mean(1, keepdim=True), 2 * CELL, CELL)[0, 0].numpy()
        self.detail = np.minimum(detail, 0.05) + 0.002

    def cut(self, chance, frames, size):
        """A square of `size` drawn pixels, more often where the picture has detail."""
        odds = self.detail.ravel() / self.detail.sum()
        cells = np.unravel_index(chance.choice(odds.size, p=odds), self.detail.shape)
        limits = np.array(self.drawn.shape[1:3]) - size
        corner = (np.array(cells) * CELL + CELL) // 2 - size // 2 + chance.integers(-16, 17, 2)
        y, x = np.clip(corner, 0, limits)
        first = 0 if chance.random() < 0.65 else int(chance.integers(0, LENGTH - frames + 1))
        large = np.s_[2 * y : 2 * (y + size), 2 * x : 2 * (x + size)]
        # Mostly from a history that has been added to for a while, and else from none.
        start = np.array(self.start[large])
        if first != 0 or chance.random() < 0.2:
            start[:] = 0
        span = slice(first, first + frames)
        drawn = np.array(self.drawn[span, y : y + size, x : x + size])
        return drawn, np.array(self.truth[span, *large]), start, self.jitter[span]


def feed(demos, batch, drawings, frames, size, seed):
    """Batches from threads, every demo as often as any other, and jitters for as many drawings."""
    ready = queue.Queue(6)

    def work(chance):
        while True:
            chosen = [demos[chance.integers(len(demos))] for _ in range(batch)]
            cuts = [demo[chance.integers(len(demo))].cut(chance, frames, size) for demo in chosen]
            parts = [np.stack(part) for part in zip(*cuts)]
            shifts = []
            for _ in range(drawings):
                demo = demos[chance.integers(len(demos))]
                first = chance.integers(0, LENGTH - frames)
                shifts.append(demo[chance.integers(len(demo))].jitter[first : first + frames + 1])
            ready.put([torch.from_numpy(part).pin_memory() for part in [*parts, np.array(shifts, np.float32)]])

    for thread in range(6):
        threading.Thread(target=work, args=(np.random.default_rng([seed, thread]),), daemon=True).start()
    return ready


def varied(drawn, truth, start, jitter):
    """Turns and mirrors a batch, swaps its colours and makes it brighter or darker."""
    count, _, _, size = drawn.shape[0], *drawn.shape[2:]
    # Motion is in parts of the picture, which is now the square.
    drawn[:, :, 3] *= 640 / size
    drawn[:, :, 4] *= 360 / size
    for axis in (0, 1):
        if torch.rand(1) < 0.5:
            drawn, truth, start = (picture.flip(-1 - axis) for picture in (drawn, truth, start))
            drawn[:, :, 3 + axis] *= -1
            jitter[..., axis] *= -1
    if torch.rand(1) < 0.5:
        drawn, truth, start = (picture.transpose(-1, -2) for picture in (drawn, truth, start))
        drawn = torch.cat([drawn[:, :, :3], drawn[:, :, 3:5].flip(2), drawn[:, :, 5:]], 2)
        jitter = jitter.flip(-1)
    colours = torch.randperm(3, device=drawn.device)
    light = torch.exp2(torch.rand(count, 1, 1, 1, 1, device=drawn.device) * 3 - 1.5)
    drawn = torch.cat([drawn[:, :, colours] * light, drawn[:, :, 3:]], 2)
    start = torch.cat([start[:, colours] * light[:, 0], start[:, 3:]], 1)
    return drawn, truth[:, :, colours] * light, start, jitter


def loss_of(network, drawn, truth, start, jitter, flicker):
    """The error of every frame and of its edges, and how much the error changes between frames."""
    frames = drawn.shape[1]
    last, state, before, loss = start, network.state_of(start), None, 0
    for frame in range(frames):
        last, state = network(drawn[:, frame], jitter[:, frame], last, state)
        error = (seen(last) - seen(truth[:, frame])) * ~other_content(last.detach(), truth[:, frame])
        loss = loss + torch.sqrt(error**2 + 1e-6).mean() + 8 * (error**2).mean()
        edges = (error[..., 1:] - error[..., :-1]).abs().mean()
        edges = edges + (error[..., 1:, :] - error[..., :-1, :]).abs().mean()
        loss = loss + 0.25 * edges
        if before is not None:
            change = error - before
            loss = loss + flicker * (change.abs().mean() + 8 * (change**2).mean())
        before = error
    return loss / frames


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("name")
    parser.add_argument("--channels", type=int, default=24)
    parser.add_argument("--range", type=float, default=4.0)
    parser.add_argument("--closes-moving", type=float, default=0.5)
    parser.add_argument("--blind", action="store_true", help="tell it nothing of the camera, to compare")
    parser.add_argument("--steps", type=int, default=8000)
    parser.add_argument("--frames", type=int, default=15, help=f"at most {LENGTH - 1}")
    parser.add_argument("--batch", type=int, default=4, help="squares out of demos")
    parser.add_argument("--drawings", type=int, default=2, help="made up scenes beside them, see drawings.py")
    parser.add_argument("--size", type=int, default=112, help="drawn pixels on a side")
    parser.add_argument("--rate", type=float, default=2e-3)
    parser.add_argument("--flicker", type=float, default=2.0, help="what a change of the error weighs")
    parser.add_argument("--every", type=int, default=2000, help="steps between two looks at CHOOSE")
    parser.add_argument("--seed", type=int, default=1)
    chosen = parser.parse_args()
    torch.manual_seed(chosen.seed)

    demos = [[Run(inputs) for inputs in (DATA / "frames" / demo).glob("in-*.npy")] for demo in TRAIN]
    demos = [demo for demo in demos if demo]
    network = Network(chosen.channels, chosen.range, closes_moving=chosen.closes_moving, camera=not chosen.blind)
    network = network.cuda()
    print(f"{len(demos)} demos, {network.multiply_adds()} multiply-adds a drawn pixel", flush=True)
    optimiser = torch.optim.AdamW(network.parameters(), chosen.rate, weight_decay=1e-5, betas=(0.9, 0.99))
    schedule = torch.optim.lr_scheduler.OneCycleLR(optimiser, chosen.rate, chosen.steps, pct_start=0.1)
    # The mean of the weights of late is what gets judged and kept.
    mean = {name: value.clone() for name, value in network.state_dict().items()}
    ready = feed(demos, chosen.batch, chosen.drawings, chosen.frames, chosen.size, chosen.seed)
    losses, began = [], time.monotonic()
    for step in range(1, chosen.steps + 1):
        drawn, truth, start, jitter, shifts = (part.cuda(non_blocking=True).float() for part in ready.get())
        pictures = drawn.movedim(-1, 2), truth.movedim(-1, 2), start.movedim(-1, 1)
        parts = varied(*(picture.contiguous() for picture in pictures), jitter)
        if chosen.drawings > 0:
            with torch.no_grad():
                made = *draw(chosen.drawings, chosen.frames, chosen.size, shifts), shifts[:, 1:]
            parts = [torch.cat(both) for both in zip(parts, made)]
        loss = loss_of(network, *parts, chosen.flicker)
        optimiser.zero_grad(set_to_none=True)
        loss.backward()
        if torch.isfinite(torch.nn.utils.clip_grad_norm_(network.parameters(), 0.5)):
            optimiser.step()
        schedule.step()
        losses.append(loss.detach())
        with torch.no_grad():
            for name, value in network.state_dict().items():
                mean[name].lerp_(value, max(0.001, 100 / (step + 100)))
        if step % chosen.every == 0 or step == chosen.steps:
            print(f"step {step}, loss {torch.stack(losses).mean():.5f}, {time.monotonic() - began:.0f} s")
            losses = []
            judged = Network(**network.settings).cuda()
            judged.load_state_dict(mean)
            save(judged, DATA / "networks" / f"{chosen.name}.pt", judged=report(judge(judged, CHOOSE)))


if __name__ == "__main__":
    main()
