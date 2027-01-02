# The sky of a planet

A world with a `TerrainPlanet` has the sky of its nearest planet. It is blue by day, red where
the sun is low, black where the air ends, and from space it is a thin blue edge round the ball.
There is nothing to switch on: the planet's `Position`, `Radius` and `HasAir` say the rest.

| What you want | Set |
|---|---|
| Air like the Earth's | Nothing. `HasAir` is on in a new `TerrainPlanet`. |
| A moon: a black sky by day, hard shadows, stars at noon | `HasAir = false` |
| Thicker or thinner air | `Atmosphere.Density` |
| Haze that glows round a low sun | `Atmosphere.Haze`, `Atmosphere.Glare` |
| Another planet's air | `AtmosphereProcedural.Shader`: `Thin`, `Mars`, `Alien` |
| Stars | A `StarsEffect` under `Lighting` |
| Clouds, fronts and storms all round it, with their rain and snow | A `CloudCompute` under `Lighting` |
| A picture of space behind it all | A `SkyboxTextures`, or a `SkyboxCompute` with `Shader = Nebula` |

```luau
local planet = Instance.new("TerrainPlanet")
planet.Position = Vector3.new(0, -300000, 0)
planet.Radius = 300000
planet.HasAir = true
planet.Parent = workspace.Terrain

local air = Instance.new("AtmosphereProcedural")
air.Shader = Enum.AtmosphereProceduralShader.Earth
air.Samples = 12
air.Parent = game:GetService("Lighting")
```

`Lighting` still turns the sun. As the planet is round, the same sun stands high over one side,
low over another, and shines on nothing at the far one.

## The numbers of the air

The air comes from the first `Atmosphere` and the first `AtmosphereProcedural` under `Lighting`.
Without them it is the Earth's.

| Property | Round a planet |
|---|---|
| `Atmosphere.Density` | How much air there is. The usual 0.395 is the Earth's. |
| `Atmosphere.Haze` | More haze: at 1 twice as much, at 10 eleven times. |
| `Atmosphere.Glare` | How closely the glow keeps to the sun. |
| `Atmosphere.Color`, `Decay` | What the air scatters, and what it takes away. |
| `AtmosphereProcedural.Rayleigh`, `Mie` | How much gas, and how much haze. |
| `PlanetRadius`, `AtmosphereHeight` | The planet whose air this is. See below. |
| `Samples` | Steps along each ray, 1 to 64. More are smoother at the line between day and night. |
| `Atmosphere.Offset` | Nothing. |

The Earth's air reaches up 100 km. On a planet of 300 km radius that would be a third of the
ball. So the air of a body smaller than `PlanetRadius` is lower by the root of the two radii, and
as much denser: the sky over a head on the ground stays the same, and from space the edge is thin.
With the usual `PlanetRadius`, air ends 21.7 km over a planet of 300 km radius. Set `PlanetRadius` to the
planet's own radius for air of full height.

`AtmosphereProcedural.ProceduralEnabled = false` takes the air away as `HasAir = false` does.

## Clouds round the planet

A `CloudCompute` under `Lighting` gives a planet with air its weather, all round it and at once:

```luau
local clouds = Instance.new("CloudCompute")
clouds.Cover = 0.36
clouds.WindSpeed = 12
clouds.ShadowStrength = 1
clouds.Parent = game:GetService("Lighting")
```

It follows the climate. Wet belts are clouded, deserts mostly clear, and clouds gather before mountains.
Storms turn along the middle latitudes, one way in the north and the other in the south, and tropical ones have
an eye. Each lives for some hours. All of it comes from the planet's `Seed`, the cloud's `Seed` and the server's
clock, so every player sees the same clouds at the same time.

It is one weather for every distance: what is a white speck from space is the cloud one flies through and that
darkens the ground below.

| Property | Round a planet |
|---|---|
| `Cover` | How much of the sky is clouded. Deserts get less, wet belts more. At 0.36 a good part of the land is in view from space. |
| `Density` | How little light comes through. |
| `Color`, `Scattering`, `Detail` | As over flat land. |
| `Height`, `Thickness` | Base and depth of fair weather clouds, each times 5 km. Storms tower to 12 km. |
| `CellSize` | Width of a single cloud, times 12 km. |
| `Shader` | `Storm` stands taller, `Stratus` lower. `Voxel` is made of blocks, which show from near. |
| `WindDirection`, `WindSpeed` | The wind turns the whole weather round the planet: X is east, Y is south, at longitude zero. |
| `Seed` | Another weather on the same planet. |
| `Steps` | Six to each: more are smoother in and about thick clouds, and dearer. |
| `ShadowStrength`, `ShadowsEnabled` | Shadows on land, sea, lakes, all that stands there and the air under the clouds. They lie on the side away from the sun, and are the longer the lower it stands. At 1 no sun comes through a thick cloud, and what is left is the light of the sky. |
| `ShadowDistanceMetres` | How far the sharpest shadows reach. Coarser ones go round the whole planet. |

On a small planet, where the air is lower, all heights and widths above shrink with it: over one of 300 km radius
the highest tops are at 7.6 km and not at 12.

### Rain and snow

Thick, tall clouds and storms drop rain, and snow where it is colder than about 1 degree. Belts of fronts and the
storms of the tropics are wet, fair weather clouds drop nothing, and deserts get next to none. At `Cover = 0.36` it
falls on about one place in seventeen at any moment.

There is nothing to switch on. Under such a cloud drops or flakes fall about the eye along the way down there,
with splashes, and authored surfaces that ask `engine/rain` or have a `SurfaceWetness` get wet. From further off the rain hangs
under its cloud as a grey veil. Out from under the cloud it ends within seconds.

| Property of the `CloudCompute` | Round a planet |
|---|---|
| `RainEnabled` | Off, and the same clouds drop nothing. |
| `RainStrength` | How hard it falls, 0 to 4. At 1 the wettest cloud drops 60 mm an hour. It wets no other places. |

`planet:GetWeatherAt(position)` says what stands over a place and what falls there. It gives the same numbers in a server
script, which has no picture, and in every client:

```luau
local weather = planet:GetWeatherAt(character:GetPivot().Position)
if weather and weather.LiquidMillimetresPerHour > 5 then
	print("take a coat")
end
```

| Field | What it says |
|---|---|
| `Cloud` | 0 for a clear sky over the place, 1 for a closed one. |
| `LiquidMillimetresPerHour` | Rain there now. |
| `SnowMillimetresPerHour` | Snow there now, as millimetres of water. It is a fifth of what would fall as rain. |

It is nil while the planet's `Map` is on its way. A place high in or over the clouds gets less, or nothing. It does not
ask for a roof: `workspace:GetRainExposure(position)` does. The engine makes no sound of rain by itself. The Planet demo gives it
that of the `StormKit`, and its key R goes to rain, snow, the rim of a shower and a storm 2 km off.

## What the sky lights

- **The sun** on any surface, plant, particle and ray is reddened by the air it came through, and
  goes out where the planet stands before it. That makes the line of dusk on the ground.
- **`OutdoorAmbient`** is what the sky gives at noon on the Earth. Elsewhere surfaces get their
  share of it: less and bluer at dusk, none by night, none without air.
  A wall gets half of it, and half of the light that the lit ground about it gives back; what looks down gets the
  ground's alone. A flat world has no such ground: there only what faces up gets any.
- **`Ambient`** is the same everywhere, by night and in space as well. Keep it near black on a planet, or the
  night side glows.
- **Reflections** without a mirror follow the eye: its height, and the sun over its own horizon.
- **Distance**: the air lies before all that is drawn, in mirrors, doorways and through glass too. A `FogEffect`
  comes on top of it.

Moonlight and starlight do not exist. Light the night yourself.

**Stars** are out where the sky is dark. By day the air hides them, and high over a sunlit land they stay faint,
until the planet is small enough to leave the eye in the dark. `StarsEffect.Size` is a radius in pixels of
the screen: 0.7 is a point, and the usual 1.5 a small disc.

**Colours** of ground are linear light. `Color3.fromRGB(92, 86, 80)` as a `TerrainLayer.Color` looks nearly white,
from space most of all. Raise each part to the power 2.2 first.

## What it costs

At 2560x1440 on an RTX 4090 the sky and the air before all that is drawn take 0.55 ms at the most with
12 `Samples`, near the ground, and 0.23 ms from 2,316 km. With 24 it is 1.05 ms. The sky of a flat world takes
0.06 ms, and that of a moon 0.1 ms.

Clouds round the planet add 0.35 to 0.6 ms there, from space down to the ground, and 0.23 ms in a frame that
works out their shadows anew. Their shadows in the air take 0.14 ms on the ground and 0.01 ms from 240 km up. The dearest place is in the middle of them. `Steps` and `Density` change that most.

Rain round the eye adds 0.15 ms to that, a storm in the distance 0.05 ms and a sky without rain 0.01 ms. On the
processor it is a hundredth of a millisecond a frame. `RainEnabled` off takes all of it away.

## What it does not do yet

- One planet has its air at a time, the nearest. Another in the same sky is a ball without.
- A `WeatherCompute` stays a flat box of weather in one place, and while there is one the world's origin does not
  follow the eye. A `CloudCompute` with it as its `Source` draws that box and no weather round the planet.
- The ground of a planet gets neither wet nor white under its clouds. Snow lies where the climate puts it. No wind drives
  the rain, and there is no hail and no lightning.
- Clouds round a planet are not in a view with parallel rays, nor in the light that comes from all
  round, nor in traced light, and water in a mirror or a doorway gets no shadow from them. The air before water, glass and particles is not shaded.
- Glass over a planet's sea tints the light on the water only while no clouds shade it.
- A `WaterBody` that you place lies level along +Y. The sea and the lakes of a planet are round. Water in a
  mirror has no air before it.
- The exposure does not change by itself. Space at noon is as bright as the ground.
- A world without a `TerrainPlanet` has the sky it always had, and does not read `PlanetRadius`,
  `AtmosphereHeight` and `Samples`.

## In a shader

An authored surface gets sun, skylight and air by itself. A shader of the engine that takes up,
height or sunlight asks these, and all of them give the flat answer in a flat world:

| You want | Call | In |
|---|---|---|
| Up at a place | `PlaceUp(world)` | `engine-place.glsl` |
| Metres over the planet's zero | `PlaceAltitude(world)` | `engine-place.glsl` |
| A direction as if up were +Y | `PlaceFacing(way, world)` | `engine-place.glsl` |
| What is left of the sun | `SunThroughAir(world)` | `engine-air.glsl` |
| The share of the sky's light | `SkyOverPlace(world)` | `engine-air.glsl` |
| What a surface gets of the sky and the ground about it | `LightAround(normal, world, outdoor, sun)` | `engine-air.glsl` |
| The air from one place to another | `AirTo(up, altitude, along, altitudeThere, upThere, steps)` | `engine-air.glsl` |
| The air on an endless way | `AirMarch(up, altitude, way, AIR_ENDLESS, steps)` | `engine-air.glsl` |
| Light through the air to the eye | `ThroughAir(lit, world)` | `engine-air.glsl` |
| The same without the pass's data | `UpBeside`, `AltitudeBeside`, `BallAlong` | `engine-round.glsl` |

Never take `world.y` for a height or `normal.y` for a slope. Never write
`length(world - middle) - radius`: on a big planet that is wrong by half a metre.

The data is made once for each eye by `PlaceRowsOf` in `render/src/sky/AirModel.cpp`, so a mirror
and a doorway have their own. A pass gets it with the uniforms of its lights.

The model is that of Sébastien Hillaire,
[A Scalable and Production Ready Sky and Atmosphere Rendering Technique](https://sebh.github.io/publications/egsr2020.pdf),
2020: gas, haze and ozone, one scattering followed along the ray, and all later ones from a table.
Where the paper looks up how much sunlight is left, a formula stands here, so any shader can ask
without another picture bound.
