"""Judges a network against `temporal` and `fsr2`: `uv run judge.py NAME`.

Judges the demos in TEST, once, when a network has been chosen. `train.py` calls `judge` with the ones in CHOOSE.
"""

import argparse

import numpy as np
import torch

from demos import DATA, JUDGED, STILL, TEST, looked_at
from network import load
from upscale import shown

METHODS = ("temporal", "fsr2", "neural")


def on_device(array, device="cuda"):
    """[..., height, width, channels] as a picture [..., channels, height, width]."""
    return torch.from_numpy(np.array(array)).to(device).float().movedim(-1, -3)


def judge(network, names, pictures=None):
    """The root of the mean square error of a display's values, for each demo: over the frames in
    which nothing moves the eye, over the others, and of the change of the error between two frames.

    @param pictures A folder for some of the frames: truth, `temporal`, `fsr2` and the network.
    """
    results, frames = {}, looked_at()
    for name in names:
        folder = DATA / "frames" / name
        drawn = np.load(folder / "in.npy", mmap_mode="r")
        jitter = torch.from_numpy(np.load(folder / "jitter.npy"))
        truth, own, fsr2 = (np.load(folder / f"{kind}.npy", mmap_mode="r") for kind in ("ref", "temporal", "fsr2"))
        last, state = network.start(1, *drawn.shape[1:3], "cuda")
        squares, before = {}, None
        for index in range(len(drawn)):
            with torch.no_grad():
                last, state = network(on_device(drawn[index])[None], jitter[index : index + 1].cuda(), last, state)
            frame = JUDGED[0] + index
            if frame not in frames:
                before = None
                continue
            look = frames.index(frame)
            right = shown(on_device(truth[look]))
            made = [shown(on_device(own[look])), shown(on_device(fsr2[look])), shown(last[0, :3])]
            errors = [picture - right for picture in made]
            kind = "still" if frame in STILL else "moving"
            squares.setdefault(kind, []).append([float((error**2).mean()) for error in errors])
            if before is not None:
                change = [float(((error - old) ** 2).mean()) for error, old in zip(errors, before)]
                squares.setdefault("flicker", []).append(change)
            before = errors
            if pictures is not None:
                pictures.mkdir(parents=True, exist_ok=True)
                np.save(pictures / f"{name}-{frame}.npy", torch.stack([right, *made]).half().cpu().numpy())
        results[name] = {kind: np.sqrt(np.mean(squares[kind], 0)) for kind in ("still", "moving", "flicker")}
    return results


def report(results):
    """Prints a line a demo and the mean of what the network does better or worse, which it returns."""
    means = {}
    for name, result in results.items():
        columns = [
            f"{kind} " + " ".join(f"{value:.4f}" for value in values) + f" ({values[2] / values[0] - 1:+4.0%})"
            for kind, values in result.items()
        ]
        print(f"  {name:17s}", "   ".join(columns))
    for kind in ("still", "moving", "flicker"):
        for index, other in enumerate(METHODS[:2]):
            ratios = [result[kind][2] / result[kind][index] for result in results.values()]
            means[f"{kind} against {other}"] = float(np.mean(ratios)) - 1
    print("  mean:", ", ".join(f"{name} {value:+.1%}" for name, value in means.items()), flush=True)
    return means


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("name")
    parser.add_argument("--pictures", action="store_true", help="keep the frames that are looked at")
    chosen = parser.parse_args()
    pictures = DATA / "pictures" / chosen.name if chosen.pictures else None
    print(f"error of {', '.join(METHODS)}")
    report(judge(load(DATA / "networks" / f"{chosen.name}.pt", "cuda"), TEST, pictures))
