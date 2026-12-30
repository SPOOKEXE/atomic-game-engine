"""Captures the frames the network learns from: `uv run capture.py --client CLIENT [DEMO...]`.

A demo runs headless, 1/60 s a frame whatever that takes, once for each picture wanted of it: `temporal`
with what it read, the truth and, for a demo that is judged, `fsr2`. Every run shows the same frames, as
only the drawn size differs. A demo whose frames are there already is left alone.
"""

import argparse
import os
import pathlib
import re
import shutil
import subprocess

import numpy as np

from demos import CHOOSE, DATA, DRAWN, JUDGED, LENGTH, LOADING, LOOKS, REPOSITORY, TARGET, TEST, TRAIN, looked_at, runs

HERE = pathlib.Path(__file__).resolve().parent
SDL = REPOSITORY / "mono.vendor/sdl"
# How many times the target's size the truth is drawn at in each direction, which `hook.cpp` averages.
LARGER = 4
# FSR1 has no size that enlarges less, so the window is this much larger than the scene.
LEAST_OF_FSR1 = 1.3
# Traced light has noise of its own, which is not an upscaler's to remove.
UNTRACED = re.compile(r"^(\s*)(Lighting\.RenderingProfile = .*Ray.*|Lighting\.RaytraceProfile = .*)$", re.MULTILINE)


def build_hook():
    built = DATA / "hook.so"
    source = HERE / "hook.cpp"
    if not built.exists() or built.stat().st_mtime < source.stat().st_mtime:
        flags = ["-std=c++20", "-O2", "-mf16c", "-mavx", "-shared", "-fPIC", "-fvisibility=hidden"]
        folders = ["-I", SDL / "include", "-I", SDL / "src/dynapi"]
        subprocess.run(["g++", *flags, *folders, source, "-o", built], check=True)
    return built


def entry_of(client):
    """Where the client's own SDL fills its table of functions."""
    symbols = subprocess.run(["nm", client], check=True, capture_output=True, text=True).stdout
    return re.search(r"^([0-9a-f]+) T SDL_DYNAPI_entry$", symbols, re.MULTILINE)[1]


def stage(demo, folder):
    """A copy of the demo whose camera moves as `motion.luau` says."""
    copy = folder / demo
    shutil.copytree(REPOSITORY / "builtin_demos" / demo, copy)
    (folder / "shared").symlink_to(REPOSITORY / "builtin_demos/shared")
    for script in copy.rglob("*.luau"):
        script.write_text(UNTRACED.sub(r"\1do end", script.read_text()))
    motion = (HERE / "motion.luau").read_text().replace("LOADING", str(LOADING.get(demo, 0) / 60))
    with open(copy / f"{demo}.client.luau", "a") as script:
        script.write(motion)
    return copy / f"{demo}.luau"


def frames_of(spans, demo):
    """`first+count,...` as the client counts frames."""
    return ",".join(f"{first + LOADING.get(demo, 0)}+{count}" for first, count in spans)


class Client:
    def __init__(self, program):
        self.program, self.entry, self.hook = program, entry_of(program), build_hook()

    def run(self, demo, folder, picture, frames, inputs=(), results=()):
        """Runs a demo with one upscaler. @param inputs, results The frames to write, as (first, count)."""
        staged = folder / f"staged-{picture}"
        script = stage(demo, staged)
        # The truth is the scene FSR1 reads, which is never jittered. A frame of no method has no node to stop at.
        method = {"temporal": "Temporal", "large": "FSR1", "other": "FSR2"}[picture]
        scale = "77%" if picture == "large" else "50%"
        size = [round(side * LARGER * LEAST_OF_FSR1) if picture == "large" else side for side in TARGET]
        settings = {
            "SDL_AUDIO_DRIVER": "dummy",
            # A player's own choice of an upscaler would come before this one.
            "XDG_CONFIG_HOME": folder / "config",
            "XDG_DATA_HOME": folder / "config",
            "SDL3_DYNAMIC_API": self.hook,
            "HOOK_ENTRY": self.entry,
            "HOOK_DIR": folder,
            "HOOK_WIDTH": TARGET[0],
            "HOOK_PICTURE": picture,
            "HOOK_INPUTS": frames_of(inputs, demo),
            "HOOK_RESULTS": frames_of(results, demo),
            "HOOK_REST": 60 if picture == "large" else 0,
        }
        command = [self.program, "--headless", "--script", script]
        command += ["--upscaler", method, "--render-scale", scale, "--upscale-sharpness", "0"]
        command += ["--frames", frames + LOADING.get(demo, 0), "--max-fps", "60"]
        command += ["--width", size[0], "--height", size[1], "--capture-sequence", folder / f"sequence-{picture}"]
        # The truth would otherwise show finer textures than the drawn picture had yet.
        command += ["--texture-streaming-mib", "0", "--texture-budget-mib", "4000"]
        with open(folder / f"{picture}.log", "w") as log:
            subprocess.run(
                ["nice", "-n", "19", *map(str, command)],
                env={**os.environ, **{name: str(value) for name, value in settings.items()}},
                stdout=log,
                stderr=subprocess.STDOUT,
                timeout=900,
                check=True,
                cwd=REPOSITORY,
            )


class Frames:
    """What the hook wrote of one demo."""

    def __init__(self, folder, demo):
        self.folder, self.late = folder, LOADING.get(demo, 0)

    def read(self, frame, kind, size, precision=np.float16):
        path = self.folder / f"{frame + self.late}.{kind}"
        return np.fromfile(path, precision).reshape(size[1], size[0], 4)

    def inputs(self, frame):
        """The nine channels `Network.forward` takes."""
        colour, hints = (self.read(frame, kind, DRAWN) for kind in ("src", "hnt"))
        surface = self.read(frame, "srf", DRAWN, np.float32).astype(np.float16)
        return np.concatenate([colour[..., :3], hints, surface[..., 1:2], surface[..., 3:4]], -1)

    def jitter(self, frames):
        notes = [(self.folder / f"{frame + self.late}.txt").read_text().split() for frame in frames]
        return np.array([note[4:6] for note in notes], np.float32)


def pack(path, frames, read):
    first = read(frames[0])
    packed = np.lib.format.open_memmap(path, "w+", np.float16, (len(frames), *first.shape))
    for index, frame in enumerate(frames):
        packed[index] = read(frame)
    packed.flush()


def capture(client, demo, folder, into):
    frames = Frames(folder, demo)
    if demo in TRAIN:
        spans = [(first, LENGTH) for first in runs(demo)]
        count = max(runs(demo)) + LENGTH + 2
        # The picture before a run is the history it starts from.
        client.run(demo, folder, "temporal", count, spans, [(first - 1, 1) for first, _ in spans])
        client.run(demo, folder, "large", count, results=spans)
        for first, _ in spans:
            span = range(first, first + LENGTH)
            pack(into / f"in-{first}.npy", span, frames.inputs)
            pack(into / f"ref-{first}.npy", span, lambda frame: frames.read(frame, "ref", TARGET)[..., :3])
            np.save(into / f"start-{first}.npy", frames.read(first - 1, "out", TARGET))
            np.save(into / f"jitter-{first}.npy", frames.jitter(span))
        return
    count, span, looks = sum(JUDGED) + 2, range(JUDGED[0], sum(JUDGED)), looked_at()
    client.run(demo, folder, "temporal", count, [JUDGED], LOOKS)
    pack(into / "in.npy", span, frames.inputs)
    np.save(into / "jitter.npy", frames.jitter(span))
    pack(into / "temporal.npy", looks, lambda frame: frames.read(frame, "out", TARGET)[..., :3])
    client.run(demo, folder, "large", count, results=LOOKS)
    pack(into / "ref.npy", looks, lambda frame: frames.read(frame, "ref", TARGET)[..., :3])
    client.run(demo, folder, "other", count, results=LOOKS)
    pack(into / "fsr2.npy", looks, lambda frame: frames.read(frame, "out", TARGET)[..., :3])


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("demos", nargs="*", metavar="DEMO")
    parser.add_argument("--client", type=pathlib.Path, required=True)
    chosen = parser.parse_args()
    DATA.mkdir(parents=True, exist_ok=True)
    client = Client(chosen.client.resolve())
    for demo in chosen.demos or [*TEST, *CHOOSE, *TRAIN]:
        into, folder, made = DATA / "frames" / demo, DATA / "raw" / demo, DATA / "raw" / f"{demo} packed"
        if into.is_dir():
            continue
        for old in (folder, made):
            shutil.rmtree(old, ignore_errors=True)
            old.mkdir(parents=True)
        try:
            capture(client, demo, folder, made)
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            # The logs of its runs stay in `folder`.
            print(f"{demo} failed: {error}", flush=True)
            continue
        into.parent.mkdir(exist_ok=True)
        made.rename(into)
        shutil.rmtree(folder)
        print(demo, flush=True)


if __name__ == "__main__":
    main()
