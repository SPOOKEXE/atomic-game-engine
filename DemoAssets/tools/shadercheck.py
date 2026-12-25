#!/usr/bin/env python3
"""Compiles the ice palace's shaders without the engine or a graphics card, wrapped the way ShaderAssembly.cpp does it.

It reads the surfaces of IceThroneKit/Shaders.luau and the two passes of IceThroneRooms/Air.luau. Needs glslc.

usage: python3 DemoAssets/tools/shadercheck.py [Name...]
"""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ENGINE = Path(__file__).resolve().parents[2] / "mono.engine"
SHADERS = ENGINE / "resources/shaders"
LIBRARIES = ENGINE / "examples/assets/scripts/libraries"
HEAD = "#version 450\n#extension GL_GOOGLE_cpp_style_line_directive : require\n"
SIZES = {"float": 1, "vec2": 2, "vec3": 3, "vec4": 4}
# A surface has four rows of values and two pictures of its own after the engine's eleven.
VALUES, FIRST_PICTURE, PICTURES = 16, 11, 2
LAMPS = 14


def engine(name):
    return (SHADERS / name).read_text()


def values(source):
    """Declares what a shader's pragmas ask for, and answers how many floats and pictures that takes."""
    lines, at, pictures = [], 0, 0
    for what, rest in re.findall(r"#pragma (parameter|texture) (.*)", source):
        rest = rest.split("//")[0].strip()
        if what == "texture":
            lines.append(f"layout(set = 2, binding = {FIRST_PICTURE + pictures}) uniform sampler2D {rest};")
            pictures += 1
            continue
        kind, rest = rest.split(None, 1)
        name, default = (part.strip() for part in rest.split("="))
        size = SIZES[kind]
        # A value never lies across two rows.
        if at % 4 + size > 4:
            at += 4 - at % 4
        given = f"lighting.Parameter{at // 4}.{'xyzw'[at % 4:at % 4 + size]}"
        lines.append(f"{kind} {name} = (int(lighting.ParameterState.x + 0.5) >> {at} & 1) != 0 ? {given} : {kind}({default});")
        at += size
    return "\n".join(lines) + "\n", at, pictures


def compile_errors(text):
    with tempfile.NamedTemporaryFile("w", suffix=".frag") as file:
        file.write(text)
        file.flush()
        done = subprocess.run(["glslc", "-I", SHADERS, "-o", "/dev/null", file.name], capture_output=True, text=True)
    return done.stderr if done.returncode else ""


def painted():
    """The lamps the looks paint themselves, with stand-ins for the numbers Luau puts in."""
    text = (LIBRARIES / "IceThroneRooms/Lights.luau").read_text()
    return re.sub(r"\$[A-Z_]+", "1.0", re.search(r"local PAINTED = \[\[\n(.*?)\]\]", text, re.S)[1])


def surfaces():
    """Each surface shader, with its pixel stage for the forward and for the deferred path."""
    text = (LIBRARIES / "IceThroneKit/Shaders.luau").read_text()
    sources = dict(re.findall(r"Shaders\.(\w+) = \[\[\n(.*?)\]\]", text, re.S))
    common = painted() + sources.pop("Common").replace('#include "engine/look"', '#line 1 "look"\n' + engine("engine-look.glsl") + '\n#line 3 "common"')
    for name, source in sources.items():
        declared, floats, pictures = values(source)
        pixel = re.sub(r"void Vertex\(.*?\n", "\n", source.replace('#include "IceThroneCommon"', common + f'\n#line 2 "{name}"'))
        texts = [
            HEAD + "#extension GL_GOOGLE_include_directive : require\n#define AUTHORED_SURFACE\n#define MAX_LIGHTS 16\n" + mode
            + engine("surface-shading.glsl") + '\n#line 1 "brdf"\n' + engine("engine-brdf.glsl")
            + '\n#line 1 "surface"\n' + engine("engine-surface.glsl") + "\n" + declared + f'#line 1 "{name}"\n' + pixel
            + '\n#line 1 "main"\n' + engine("engine-surface-main.glsl")
            for mode in ("", "#define SURFACE_GBUFFER\n")
        ]
        full = floats > VALUES or pictures > PICTURES
        yield name, texts, f"asks for {floats} floats and {pictures} pictures" if full else ""


def passes():
    """The two passes of the air. The numbers Luau writes in front of the first one are stand-ins here."""
    text = (LIBRARIES / "IceThroneRooms/Air.luau").read_text()

    def part(name):
        return re.search(rf"local {name} = \[\[\n(.*?)\]\]", text, re.S)[1]

    def row(kind, name, value):
        return f"const {kind} {name}[{LAMPS}] = {kind}[{LAMPS}]({', '.join([value] * LAMPS)});\n"

    numbers = "".join(f"const float {name} = 1.0;\n" for name in re.findall(r'number\("(\w+)"', text))
    numbers += f"const vec3 MOON = vec3(0.8, 0.5, 0.3);\nconst int LAMPS = {LAMPS};\n"
    numbers += row("vec4", "LAMP_AT", "vec4(1.0)") + row("vec3", "LAMP_COLOUR", "vec3(1.0)")
    numbers += row("vec4", "LAMP_WAY", "vec4(0.0, -1.0, 0.0, 0.5)")
    main = """
void main() {
	PassInput i;
	i.UV = inUv; i.Texel = lighting.Target.zw; i.Depth = Depth(inUv); i.PixelsPerUnit = 1.0; i.Time = lighting.View.x;
	outColour = Pass(i);
}
"""
    for name, source in (("March", part("EYE") + numbers + painted() + part("MARCH")), ("Grade", "const float EXPOSURE = 1.0;\n" + part("GRADE"))):
        declared, _, _ = values(source)
        yield name, [HEAD + engine("engine-pass.glsl") + declared + f'#line 1 "{name}"\n' + source + main], ""


wanted, bad = sys.argv[1:], False
for name, texts, trouble in [*surfaces(), *passes()]:
    if wanted and name not in wanted:
        continue
    trouble = trouble or next(filter(None, map(compile_errors, texts)), "")
    bad = bad or trouble != ""
    print(name, trouble[:2000] or "compiles")
sys.exit(bad)
