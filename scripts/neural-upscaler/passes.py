"""Holds the written shaders to the network, and times them: `uv run passes.py NAME`.

The network upscales a stretch of a demo in CHOOSE, and the shaders then draw its last frame from the same
history. Halves in the images between the passes are all that may tell the two apart. The time is for the
four passes of the network alone; `temporal-hints.comp` runs before them in the engine.
"""

import argparse
import os
import subprocess

import numpy as np
import torch

from demos import CHOOSE, DATA, JUDGED, REPOSITORY, looked_at
from judge import on_device
from network import load
from shaders import SHADERS
from upscale import shown

HERE = REPOSITORY / "scripts/neural-upscaler"
# The part of the pixels that may differ by more than one of a display's 255 steps. A channel next to black
# does by the halves alone, as a display's steps are finest there.
MOST_APART = 1e-4


def built(library):
    """The program, and the folder of the shaders as SPIR-V."""
    folder = DATA / "passes"
    folder.mkdir(parents=True, exist_ok=True)
    for shader in SHADERS.glob("neural-*.comp"):
        output = folder / f"{shader.stem}.spv"
        subprocess.run(["glslc", "-O", "--target-env=vulkan1.0", "-I", SHADERS, shader, "-o", output], check=True)
    program = folder / "passes"
    include = REPOSITORY / "mono.vendor/sdl/include"
    command = ["g++", "-std=c++20", "-O2", "-I", include, HERE / "passes.cpp", library]
    subprocess.run([*command, f"-Wl,-rpath,{library.parent}", "-o", program], check=True)
    return program, folder


def picture(tensor):
    return tensor[0].movedim(0, -1).cpu().numpy().astype(np.float16)


def compare(network, demo, program, folder, look=17):
    """@param look Which of the frames looked at, see `demos.py`: the last is of the eye turning, sliding and
    walking by then, and the one after them of its zooming in."""
    frames = looked_at()[look] - JUDGED[0] + 1
    drawn = np.load(DATA / "frames" / demo / "in.npy", mmap_mode="r")[:frames]
    jitter = np.load(DATA / "frames" / demo / "jitter.npy")
    height, width = drawn.shape[1:3]
    last, state = network.start(1, height, width, "cuda")
    for index in range(frames):
        # As the engine keeps them.
        before = last.half().float(), state.half().float()
        with torch.no_grad():
            last, state = network(on_device(drawn[index])[None], torch.from_numpy(jitter[index]).cuda(), *before)
    frame, blank = drawn[-1], np.zeros((height, width, 1), np.float16)
    kept = picture(before[1])
    inputs = {
        "src": np.concatenate([frame[..., :3], blank], -1),
        "hnt": frame[..., 3:7],
        "srf": np.load(DATA / "frames" / demo / "surface.npy", mmap_mode="r")[look],
        "eye": np.load(DATA / "frames" / demo / "eye.npy")[frames - 1],
        "last": picture(before[0]),
        "stateA": kept[..., :4],
        "stateB": kept[..., 4:8],
        "stateC": kept[..., 8:],
    }
    for name, pixels in inputs.items():
        np.ascontiguousarray(pixels).tofile(folder / name)
    run(program, "once", folder, network, folder, 2 * width, 2 * height, *jitter[frames - 1])
    made = np.fromfile(folder / "picture", np.float16).reshape(2 * height, 2 * width, 4)
    apart = 255 * (shown(on_device(made[..., :3])) - shown(last[0, :3])).abs()
    part = float((apart.amax(0) > 1).float().mean())
    print(f"{demo}: shaders and network differ by {apart.mean():.3f} of 255, by over 1 in {part:.4%} of the pixels")
    return part


def run(program, what, folder, network, *more):
    layers = network.settings["channels"] // 4
    command = [program, what, folder, layers, *more]
    subprocess.run([str(word) for word in command], check=True, env={**os.environ, "SDL_VIDEO_DRIVER": "offscreen"})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("name")
    parser.add_argument(
        "--sdl",
        type=lambda text: REPOSITORY / text,
        default=".cache/build/dev/client/libSDL3.so.0",
        help="a shared SDL, such as a build's",
    )
    chosen = parser.parse_args()
    trained = load(DATA / "networks" / f"{chosen.name}.pt", "cuda")
    program, folder = built(chosen.sdl)
    worst = max(compare(trained, demo, program, folder, look) for demo in CHOOSE for look in (17, 23))
    for lines in (1440, 2160):
        run(program, "time", folder, trained, lines * 16 // 9, lines)
    if worst > MOST_APART:
        raise SystemExit("the shaders are not this network's; write them with shaders.py")
