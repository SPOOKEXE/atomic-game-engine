"""Writes a trained network as the shaders the engine runs: `uv run shaders.py NAME`.

Every layer becomes unrolled sums of 4x4 matrices, so its weights are immediate values and no pass
reads a buffer. `passes.py` holds them to the network.
"""

import argparse
import pathlib

import numpy as np

from demos import DATA, REPOSITORY
from network import ANSWERS, CLOSES_STILL, load

SHADERS = REPOSITORY / "mono.engine/resources/shaders"
WRITTEN = "// Written by scripts/neural-upscaler/shaders.py from a trained network. Do not edit.\n"
HEAD = "#version 450\n#extension GL_GOOGLE_include_directive : require\n\n"
# The images a pass reads for one group of four inputs, in the order `neural-gather.comp` fills them,
# as the places of those in the inputs of `Network.forward`.
GATHERED = [index for spot in range(4) for index in (5 + spot, 9 + spot, 13 + spot, 17 + spot)]
GATHERED += [0, 1, 2, *range(21, 38)]


def number(value):
    text = f"{value:.4g}"
    return text if "." in text or "e" in text else text + ".0"


def vector(values):
    return f"vec4({', '.join(number(value) for value in values)})"


def matrix(weights):
    """`weights[output][input]` as GLSL writes a matrix, a column after another."""
    return f"mat4({', '.join(number(weights[row][column]) for column in range(4) for row in range(4))})"


def layer(weights, bias, load, out):
    """The sums of a layer. `load(x, y, group)` gives the lines that fetch four inputs and their name."""
    groups, reach = weights.shape[0] // 4, weights.shape[2] // 2
    lines = [f"\tvec4 {out}{group} = {vector(bias[4 * group :][:4])};" for group in range(groups)]
    for y in range(-reach, reach + 1):
        for x in range(-reach, reach + 1):
            for read in range(weights.shape[1] // 4):
                fetch, name = load(x, y, read)
                lines += [f"\t{line}" for line in fetch]
                for group in range(groups):
                    block = weights[4 * group :][:4, 4 * read :][:, :4, y + reach, x + reach]
                    lines.append(f"\t{out}{group} += {matrix(block)} * {name};")
    return "\n".join(lines) + "\n"


def images(names, first=0):
    return "".join(
        f"layout(set = 0, binding = {first + index}) uniform sampler2D {name};\n" for index, name in enumerate(names)
    )


def outputs(groups):
    return "".join(
        f"layout(set = 1, binding = {group}, rgba16f) uniform writeonly image2D layer{group};\n"
        for group in range(groups)
    )


START = """
void main() {
	ivec2 cell = ivec2(gl_GlobalInvocationID.xy), last = neural.Drawn.xy - 1, at;
	if (any(greaterThan(cell, last))) return;
"""


def kept(groups):
    return "".join(f"\timageStore(layer{group}, cell, max(sum{group}, vec4(0.0)));\n" for group in range(groups))


def write(network, folder):
    weights = {key: value.double().numpy() for key, value in network.state_dict().items()}
    channels = network.settings["channels"]
    groups = channels // 4

    def step(x, y, first):
        moved = f"at = clamp(cell + ivec2({x}, {y}), ivec2(0), last);"
        return [moved] if first else []

    def declare(x, y, size=1):
        return "vec4 " if x == -size and y == -size else ""

    def gathered(x, y, read):
        if read < 4:
            spot = f"2 * at + ivec2({read % 2}, {read // 2})"
            return [
                *step(x, y, read == 0),
                f"{declare(x, y)}h{read} = texelFetch(historyImage, {spot}, 0);",
            ], f"h{read}"
        name = "ABCDE"[read - 4]
        return [f"{declare(x, y)}f{name} = texelFetch(feature{name}, at, 0);"], f"f{name}"

    def middle(x, y, read):
        return [*step(x, y, read == 0), f"{declare(x, y)}x{read} = texelFetch(input{read}, at, 0);"], f"x{read}"

    def last(x, y, read):
        return [f"vec4 x{read} = texelFetch(input{read}, cell, 0);"], f"x{read}"

    (folder / "neural-size.glsl").write_text(
        WRITTEN
        + "\n// About how many frames a still pixel averages.\n"
        + f"const float MOST_KEPT = {number(network.most_kept)};\n"
        + "// The colour `Weighed` halves.\n"
        + f"const float RANGE = {number(network.range)};\n"
        + "// How much of the way the box of the colours lately closes on a frame's, at the most, where\n"
        + "// all is still and where the picture moves.\n"
        + f"const float CLOSES_STILL = {number(CLOSES_STILL)};\n"
        + f"const float CLOSES_MOVING = {number(network.closes_moving)};\n"
    )

    first = weights["first.weight"]
    # The jitter is one value for the whole picture, so its nine weights are one.
    jitter = first[:, 3:5].sum((2, 3))
    text = HEAD + WRITTEN + '\n#include "neural-common.glsl"\n\n'
    text += images(["historyImage", *(f"feature{name}" for name in "ABCDE")]) + outputs(groups) + START
    text += layer(first[:, GATHERED], weights["first.bias"], gathered, "sum")
    for group in range(groups):
        block = ", ".join(number(jitter[4 * group + row][axis]) for axis in range(2) for row in range(4))
        text += f"\tsum{group} += mat2x4({block}) * neural.Jitter.xy;\n"
    (folder / "neural-first.comp").write_text(text + kept(groups) + "}\n")

    text = HEAD + WRITTEN + '\n#include "neural-common.glsl"\n\n'
    text += images([f"input{group}" for group in range(groups)]) + outputs(groups) + START
    text += layer(weights["middle.weight"], weights["middle.bias"], middle, "sum")
    (folder / "neural-middle.comp").write_text(text + kept(groups) + "}\n")

    # The answers, then what is kept and how fast the box closes, and a value nothing reads.
    final = np.concatenate([weights["last.weight"], np.zeros((1, channels, 1, 1))])
    text = WRITTEN + "\n" + images([f"input{group}" for group in range(groups)], 4)
    text += f"\nvoid Answer(ivec2 cell, out float answers[{4 * ANSWERS}], out vec4 stateA, out vec4 stateB) {{\n"
    text += layer(final, np.concatenate([weights["last.bias"], np.zeros(1)]), last, "o")
    for answer in range(4 * ANSWERS):
        text += f"\tanswers[{answer}] = o{answer // 4}.{'xyzw'[answer % 4]};\n"
    (folder / "neural-last.glsl").write_text(text + "\tstateA = o11;\n\tstateB = o12;\n}\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("name")
    parser.add_argument("--into", type=pathlib.Path, default=SHADERS)
    chosen = parser.parse_args()
    write(load(DATA / "networks" / f"{chosen.name}.pt"), chosen.into)
