"""Writes image graphs as text: one call is one node, and a node is named by what it is for.

A picture is square, SIDE pixels, and tiles. Values are 0 to 1 and are kept at 16 bits, so a height
can be blurred and bent many times. Everything that takes `a` or `b` takes a node.
"""

import json
from pathlib import Path

SIDE = 1024
# A node may have so many properties that most calls would name none of them. The file has to.
DEFAULTS = {
    "solid": {"colour": [255, 255, 255, 255]},
    "blend": {"opacity": 1},
    "noise": {"type": "gradient", "scale": 4, "octaves": 5, "lacunarity": 2, "gain": 0.5, "seed": 0, "seamless": True},
    "voronoi": {"scale": 8, "randomness": 1, "feature": "f1", "seed": 0, "seamless": True},
    "gradient": {"type": "linear", "start_x": 0, "start_y": 0, "end_x": 1, "end_y": 0},
    "wave": {
        "type": "bands", "profile": "sine", "scale": 4, "degrees": 0, "phase": 0, "distortion": 0,
        "detail_scale": 2, "detail": 2, "seed": 0,
    },
    "phasor": {
        "scale": 4, "frequency": 3, "bandwidth": 0.8, "impulses": 8, "degrees": 0, "turn": 180, "turn_scale": 3,
        "profile": "sine", "seed": 0, "seamless": True,
    },
    "polar": {"centre_x": 0.5, "centre_y": 0.5, "degrees": 0, "radius": 0.5},
    "ramp": {"factor": "red", "interpolation": "linear"},
    "levels": {
        "input_minimum": 0, "input_maximum": 1, "output_minimum": 0, "output_maximum": 1, "gamma": 1,
        "clamp": True, "channels": "rgb",
    },
    "math": {"operation": "multiply", "value": [1, 1, 1, 1], "channels": "rgb"},
    "channels": {},
    "invert": {"channels": "rgb"},
    "flip": {"horizontal": True, "vertical": False},
    "blur": {"radius": 2, "seamless": True},
    "normal": {"strength": 1, "height": "red", "flip_y": False, "seamless": True},
    "warp": {"strength": 8, "filter": "bilinear", "seamless": True},
    "lookup": {"filter": "bilinear", "wrap": "repeat", "scale_x": 1, "scale_y": 1, "offset_x": 0, "offset_y": 0},
    "curves": {"channels": "rgb"},
    "reduce": {"levels": 1, "map": "data", "channels": "rgb", "threshold": 0.5},
    "scatter": {
        "cells": 8, "copies": 1, "size_x": 1, "size_y": 1, "size_random": 0.3, "degrees": 0,
        "degrees_random": 180, "depth": 0.5, "lean": 0, "seed": 0,
    },
}
MAKERS = ("solid", "noise", "voronoi", "gradient", "wave", "scatter", "phasor", "polar")


def colour(text: str) -> list[int]:
    """`#5a4e3e` as sRGB bytes."""
    return [int(text[at : at + 2], 16) for at in (1, 3, 5)] + [255]


class Graph:
    def __init__(self, side: int = SIDE):
        self.side = side
        self.nodes: dict[str, dict] = {}
        self.outputs: list[dict] = []
        self.coordinates: str | None = None

    def add(self, kind: str, inputs: list[str], name: str | None = None, **set_: object) -> str:
        if name is None:
            count = 1
            while f"{kind}{count}" in self.nodes:
                count += 1
            name = f"{kind}{count}"
        assert name not in self.nodes, name
        properties = dict(DEFAULTS[kind])
        if kind in MAKERS:
            properties = {"width": self.side, "height": self.side} | properties
        # A flag that is off is left out, as the engine itself writes it.
        properties = {key: value for key, value in (properties | set_).items() if value is not None}
        self.nodes[name] = {"kind": f"image.{kind}", "inputs": inputs, "properties": properties}
        return name

    # Patterns.
    def noise(self, scale: float, octaves: int = 5, seed: int = 0, **more) -> str:
        return self.add("noise", [], scale=scale, octaves=octaves, seed=seed, **more)

    def cells(self, scale: float, feature: str = "f1", seed: int = 0, **more) -> str:
        return self.add("voronoi", [], scale=scale, feature=feature, seed=seed, **more)

    def grey(self, value: float, side: int | None = None) -> str:
        level = round(value * 255)
        return self.add("solid", [], colour=[level, level, level, 255], width=side or self.side, height=side or self.side)

    def scatter(self, stamp: str, density: str | None = None, **more) -> str:
        return self.add("scatter", [stamp] + ([density] if density else []), **more)

    def ridges(self, scale: float, frequency: float, turn: float, on: str | None = None, **more) -> str:
        """Ridges of one width that wind and fork, over the picture or over the red and green of `on`."""
        return self.add("phasor", [on] if on else [], scale=scale, frequency=frequency, turn=turn, **more)

    # Arithmetic.
    def levels(self, a: str, low: float, high: float, to_low: float = 0, to_high: float = 1, gamma: float = 1, **more) -> str:
        return self.add(
            "levels", [a], input_minimum=low, input_maximum=high, output_minimum=to_low, output_maximum=to_high,
            gamma=gamma, **more,
        )

    def math(self, operation: str, a: str, b: str | float, **more) -> str:
        if isinstance(b, str):
            return self.add("math", [a, b], operation=operation, **more)
        return self.add("math", [a], operation=operation, value=[b, b, b, 1], **more)

    def plus(self, a, b, **more):
        return self.math("add", a, b, **more)

    def minus(self, a, b, **more):
        return self.math("subtract", a, b, **more)

    def times(self, a, b, **more):
        return self.math("multiply", a, b, **more)

    def highest(self, a, b, **more):
        return self.math("maximum", a, b, **more)

    def lowest(self, a, b, **more):
        return self.math("minimum", a, b, **more)

    def invert(self, a: str, **more) -> str:
        return self.add("invert", [a], **more)

    def curve(self, a: str, *points: tuple[float, float], **more) -> str:
        return self.add("curves", [a], points=[list(point) for point in points], **more)

    def blur(self, a: str, radius: float, **more) -> str:
        return self.add("blur", [a], radius=radius, **more)

    def pick(self, picks: str, *inputs: str, **more) -> str:
        return self.add("channels", list(inputs), picks=picks.split(), **more)

    def ramp(self, a: str, *stops: tuple[float, str], factor: str = "red", interpolation: str = "linear", **more) -> str:
        rows = [{"position": at, "colour": colour(text)} for at, text in stops]
        return self.add("ramp", [a], stops=rows, factor=factor, interpolation=interpolation, **more)

    def mix(self, back: str, front: str, mask: str | float, mode: str | None = None, **more) -> str:
        """`front` over `back`, as far as the red of `mask` or the number says."""
        if isinstance(mask, str):
            return self.add("blend", [back, front, mask], mode=mode, **more)
        return self.add("blend", [back, front], opacity=mask, mode=mode, **more)

    # Moving pixels.
    def bend(self, a: str, by: str, pixels: float, **more) -> str:
        """Moves the pixels of `a` by the red and green of `by`."""
        return self.add("warp", [a, by], strength=pixels, **more)

    def flow(self, scale: float, octaves: int = 3, seed: int = 0, gain: float = 0.5) -> str:
        """Two unlike noises in red and green, for `bend`."""
        return self.pick("0.r 1.r zero one", self.noise(scale, octaves, seed, gain=gain), self.noise(scale, octaves, seed + 71, gain=gain))

    def stretch(self, a: str, across: int, down: int) -> str:
        """`a` repeated so many whole times each way, which squeezes what is in it."""
        if self.coordinates is None:
            self.coordinates = self.pick(
                "0.r 1.r zero one", self.add("gradient", []), self.add("gradient", [], end_x=0, end_y=1), name="coordinates"
            )
        return self.add("lookup", [a, self.coordinates], scale_x=across, scale_y=down)

    def hollows(self, height: str, radius: float, strength: float, floor: float = 0.0) -> str:
        """White, and darker where `height` lies under what is round it."""
        return self.levels(self.minus(self.blur(height, radius), height), 0, 1 / strength, 1, floor)

    def halved(self, a: str) -> str:
        """`a` at half the side, for what the eye does not miss at full size."""
        return self.add("reduce", [a])

    def output(self, name: str, node: str, space: str) -> None:
        self.outputs.append({"name": name, "node": node, "space": space, "format": "rgba8"})

    def surface(self, name: str, roughness: str, occlusion: str, height: str) -> str:
        """The packed map of a material, at half size: roughness, occlusion and height in red, green and blue."""
        return self.halved(self.pick("0.r 1.r 2.r one", roughness, occlusion, height, name=name))

    def places(self) -> dict[str, list[float]]:
        """Every node one column before the first node that reads it, so the graph reads from left to right."""
        back: dict[str, int] = {}
        order = list(self.nodes)
        for name in reversed(order):
            column = back.setdefault(name, 0)
            for source in self.nodes[name]["inputs"]:
                back[source] = max(back.get(source, 0), column + 1)
        columns: dict[int, int] = {}
        last = max(back.values())
        places = {}
        for name in order:
            row = columns.get(back[name], 0)
            columns[back[name]] = row + 1
            places[name] = [(last - back[name]) * 220, row * 150]
        return places

    def unused(self) -> set[str]:
        read = {output["node"] for output in self.outputs}
        for node in self.nodes.values():
            read.update(node["inputs"])
        return set(self.nodes) - read

    def write(self, path: Path) -> None:
        assert not self.unused(), f"{path.name}: nothing reads {self.unused()}"
        places = self.places()
        compact = {"separators": (",", ":")}
        rows = [
            json.dumps({"id": name, "kind": node["kind"], "inputs": node["inputs"], "position": places[name],
                        "properties": node["properties"]}, **compact)
            for name, node in self.nodes.items()
        ]
        text = '{"version":3,"precision":"wide","nodes":[\n' + ",\n".join(rows) + '\n],"outputs":[\n'
        text += ",\n".join(json.dumps(output, **compact) for output in self.outputs)
        path.write_text(text + '\n],"parameters":[],"bindings":[]}\n', encoding="utf-8")
