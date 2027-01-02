# Fog and haze

A `FogEffect` under `Lighting` hides what is far away behind one colour. It does so in
one of two ways.

| What you want | Set | How much of the colour shows |
|---|---|---|
| Fog that ends the view | `Start`, `End` | None at `Start`, all of it at `End`, a straight line between |
| Air, over kilometres | `Start`, `HazeDistance` | 63 percent `HazeDistance` metres past `Start`, 86 at twice that, 95 at three times, never all |

With a `HazeDistance` above 0, `End` plays no part. At 0, which is what a new
`FogEffect` has, the fog is the straight line.

```luau
local haze = Instance.new("FogEffect")
haze.Color = Color3.fromRGB(203, 211, 217)
haze.Start = 0
haze.HazeDistance = 42000
haze.Parent = game:GetService("Lighting")
```

Haze is what sets one ridge off from the next. A line that has to reach a hundred
kilometres does nearly nothing over the first ten.

To choose the number, decide how far one can see and divide by four. At that distance a
dark ridge keeps 2 percent of its contrast to the sky, which the
[WMO's guide](https://old.wmo.int/extranet/pages/prog/www/IMOP/publications/CIMO-Guide/Prelim_2018_ed/8_I_9_en_MR_tc.pdf)
gives as Koschmieder's threshold of the eye. The cleanest air there can be is about 76000, a view of
[296 km](https://en.wikipedia.org/wiki/Visibility).

Take the colour the sky has at the horizon, or far land stands before it as a flat band.
The fog does not colour the sky.

Everything a view draws has the same share at the same distance: parts and their own
shaders, see-through things, plants, smooth ground, water, particles and traced light. A
mirror, a doorway and a wormhole count the way to the glass as well. What a surface
reflects has none of its own.

## In a shader

An authored surface gets its fog by itself. In the engine's own shaders the share is
`FogShare` in `fog.glsl`, and no other file may write the line again. A pass gets both
numbers in the first half of its `Fog`, from `FogRangeOf` in C++. Haze travels as a
number below zero in place of the end, so no pass needs another field.
