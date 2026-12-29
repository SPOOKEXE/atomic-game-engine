# Material graphs

A material graph is a surface shader written as nodes. It compiles to the same `Surface` function a
`ShaderScript` holds, so it goes through the one shader compiler and every material feature works
with it. Use it when you want a shader without GLSL.

## Make a graph

1. In Studio, open **Material Graph** from the top bar.
2. Create a graph, or select a `MaterialGraph` instance.
3. Press **Add node** and choose a step. Drag from a pin to connect it.
4. Add an output, such as `Albedo`, and connect a value to it.

The preview draws the graph on a ball while you edit. If a node is wrong, the message is on that node
and the last good shader stays, both in the preview and in the world. The list beside the canvas
holds the same messages; click one to go to its node.

The canvas edits the text in the instance's `Source` property. You can write that text yourself, in a
script or in the property, and the canvas shows it:

```
parameter float amount = 0.4
parameter vec3 edge = 1, 0.45, 0.1
keyword GLOW
base default
node field = noise uv 9
node rim = smoothstep amount (add amount 0.07) field
output Albedo = mix edge base.Albedo rim
output@GLOW Emissive = mul edge (oneminus rim)
discard step amount field
```

| Statement | Meaning |
|---|---|
| `parameter TYPE name = value` | A value each material sets for itself. |
| `texture name` | A picture each material sets for itself. |
| `keyword NAME` | A switch a material turns on. A graph has at most four. |
| `base default` | Start from the material's own maps and colour, as a graph without this line does. Read them as `base.Albedo`. |
| `base none` | Start from the part's plain colour, without reading the maps. |
| `node name = operation operands` | One step. An operand is a node, a parameter, an input, a number or a step in brackets. |
| `output Field = value` | What the surface becomes. |
| `output@KEYWORD Field = value` | The same, only in materials that turn the keyword on. |
| `discard value` | Cut the pixel away where the value is below one half. |
| `function TYPE Name TYPE argument ...` to `return value` | A function of this graph. |

Types are `float`, `vec2`, `vec3` and `vec4`. A `float` fits where a vector is needed. Take parts of a
vector with a dot, as in `position.xz`. The inputs are `uv`, `meshuv`, `normal`, `position`, `view`,
`time`, `tint` and `attribute0` to `attribute3`. `#` starts a comment. The comment `#@ x y` at the end
of a statement is its place on the canvas.

The outputs, which are also the fields of `base`, are `Albedo`, `Normal`, `Roughness`, `Metalness`,
`Occlusion`, `Specular`, `Emissive`, `Alpha`, `Height`, `User`, `Scattering`, `Sparkle` and `Custom0`
to `Custom3`. [LIGHT_SCATTERING.md](LIGHT_SCATTERING.md) says what `Scattering` and `Sparkle` do.

| Operations | What they do |
|---|---|
| `add a b`, `sub a b`, `mul a b`, `div a b`, `mod x by` | Arithmetic. |
| `min a b`, `max a b`, `clamp x low high`, `saturate x`, `oneminus x`, `abs x` | Limits. `saturate` keeps 0 to 1, and `oneminus` is `1 - x`. |
| `floor x`, `fract x`, `sqrt x`, `pow x power`, `exp x`, `sin x`, `cos x` | One number at a time. |
| `mix a b t`, `step edge x`, `smoothstep low high x` | Blends and edges. |
| `vec2`, `vec3`, `vec4` | A vector from its parts: `vec3 uv 1`. |
| `dot a b`, `length x`, `distance a b` | A number from vectors. |
| `cross a b`, `normalize x`, `reflect view normal` | Directions. |
| `sample texture uv` | A `vec4` from a texture. All zero when the material sets none. |
| `noise at scale` | A smooth pattern from 0 to 1. |
| `normalmap map` | A world normal from a normal map's `vec3`, for `output Normal`. |
| `call Function arguments ...` | A function; see below. |

`noise uv 9` follows the mesh's texture coordinates. The pattern breaks where those start again: down
one line of a ball, and at each edge of a box. `noise position 6` fills the world instead and has no
seams, with the scale in cells for each unit. It stays in place when the object moves, so use `uv` for
an object that travels.

## Use one graph for many materials

Set `Material.Shader` to the graph's name. Each `Material` that does so is an instance of the graph:

```lua
local material = Instance.new("Material")
material.Shader = "Dissolve"
material.Keywords = "GLOW"
material:SetMaterialParameter("amount", 0.6)
material:SetMaterialParameter("edge", Vector3.new(0.4, 0.8, 1))
material.Parent = part
```

Parameters and textures are data, so a new material or a changed value never builds a shader. Only
keywords select another one. Write a comma between two keywords: `"GLOW, FROST"`.

## Know how many shaders you build

A graph with four keywords has sixteen possible shaders. The engine builds only the keyword sets that
a material in the world uses. The panel shows both numbers, for example `2 of 2 shaders built`, and
lists the materials that wear the graph. **New instance** adds a material of it.

## Reuse functions

A `function` sees only its arguments. Call it with `call`:

```
function float Band float x float at float width
return sub (step at x) (step (add at width) x)
node rim = call Band field amount 0.07
```

Another graph calls it by module: `call float Dissolve.Band field amount 0.07`. A `ShaderModule`
written in GLSL is called the same way.

## Bake and publish

A client compiles a shader the first time it needs one. **Bake** compiles the shaders in use on your
machine into one asset, and `BakedShader` on the graph names it. **Bake and publish** writes the asset
to your local content store and publishes the store. While content is memory-only, which is the
default, **Bake** alone keeps the asset in the editor and writes no file.

A client that has the bake does not compile. The bake is matched to the exact text of each shader, so
an old bake never draws the wrong picture: changed shaders are compiled as before until you bake again.

## Limits

One graph holds up to 512 nodes, 64 functions of up to 8 arguments, 4 keywords, 2 textures, and
parameters of 16 numbers together. A `vec4` starts on a multiple of four numbers, and no parameter
crosses one, so order can matter.

One bake holds up to 256 programs. All bakes of a world together hold up to 1024 programs and 64 MiB.

The `Materials` demo has a graph named `Dissolve` that two materials wear.
