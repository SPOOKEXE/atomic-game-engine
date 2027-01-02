# Gravity and which way is up

In a flat world everything falls along -Y by `workspace.Gravity`, and up is +Y. Two things
change that:

| What you want | Use |
|---|---|
| A small round world, or a whole planet | A `TerrainPlanet` under `workspace.Terrain`. Everything falls to its middle. |
| One part, vehicle or character that falls its own way | A `GravityController` under it |

Characters, the default camera, cloth, ropes, soft bodies, rain and resting parts all follow the
up of their place. No script has to turn them.

## A gravity controller

A `GravityController` pulls the part, model or character it is under, and all that is welded to
it. Nothing else feels it.

```luau
local controller = Instance.new("GravityController")
controller.Direction = Vector3.new(1, 0, 0) -- the way down, of any length
controller.Strength = 20 -- metres per second squared
controller.Parent = character
```

| Property | What it does |
|---|---|
| `Direction` | The way down in the world. Only its way counts. Zero is the world's own way down. |
| `Target` | A part to fall towards, wherever it goes. It goes before `Direction`. |
| `Strength` | Metres per second squared, at most 1000. Zero floats, and up stays what `Direction` says. |
| `Enabled` | Off gives the thing back to the world. |

- Set it on the server. It is saved, and every client gets it. The player's own machine predicts
  with it, so walking on a wall answers at once.
- A character turns its feet to the new way at most 7 radians a second, so from floor to ceiling
  takes less than a second. The default camera turns as fast.
- With two controllers above one part, the nearest one has it.
- A part that sleeps wakes when its pull changes by more than a hundredth.
- An anchored part does not fall, so a controller does not reach it.

A walk up any wall the character meets:

```luau
local RunService = game:GetService("RunService")
local humanoid = assert(character:WaitForChild("Humanoid", 10)) :: Humanoid

RunService.Heartbeat:Connect(function()
	local root = humanoid.RootPart :: BasePart?
	if not root then
		return
	end
	local params = RaycastParams.new()
	params.FilterDescendantsInstances = { character }
	local wall = workspace:Raycast(root.Position, root.CFrame.LookVector * 2, params)
	if wall then
		controller.Direction = -wall.Normal
	end
end)
```

## On a round world

A `TerrainPlanet` pulls to its `Position` with its `Gravity` at its `Radius`, less with the
square of the distance, and with nothing at the very middle. Several planets pull together, and
up is away from the nearest one. While a world has one, `workspace.Gravity` is not used.

A planet is ground only with `workspace.Terrain.Smooth` on. To build a ball from parts, make a
`Part` with the shape `Ball` and put a `TerrainPlanet` of the same radius in its middle. The
least `Radius` is 250 m. Give the world a `SpawnLocation`, or characters start over its origin.

```luau
local planet = Instance.new("TerrainPlanet")
planet.Position = Vector3.new(0, -500, 0)
planet.Radius = 500
planet.Parent = workspace.Terrain

local camp = planet:PointAt(35, 120, 2) -- latitude, longitude, metres up
local up = workspace:GetUpAt(camp)
```

A character appears standing along the up of its place, however its `SpawnLocation` lies.

`Workspace.FallenPartsDestroyHeight` counts from the zero height of the nearest planet, so -500
takes out what is half a kilometre deep in the ground, on any side.

## Ask, do not assume

`Vector3.yAxis` is not up on a planet. Ask instead:

| You want | Call |
|---|---|
| Up at a place | `workspace:GetUpAt(position)` |
| The pull at a place | `workspace:GetGravityAt(position)` |
| What pulls one part, its controller included | `part:GetGravity()`, `part:GetGravityUp()` |
| Which way a character stands now | `humanoid.RootPart.CFrame.UpVector` |
| Height over a planet's zero | `planet:GetAltitudeAt(position)` |
| Warmth and moisture | `planet:GetClimateAt(position)` |
| Which biomes, and how much of each | `planet:GetBiomeAt(position)` |
| Whether it rains or snows there | `planet:GetWeatherAt(position)` |

A character controller module needs no change. Its `ctx` is told all directions and velocities
with +Y as the character's own up, and `ctx.Upright` turns one of them to the world. See the
head of `PlayerModule.CharacterController`.

## Far from the middle of the world

A position is exact to a quarter of a millimetre up to 4 km from the world's origin and gets
coarse beyond. With a planet in the world the origin goes along by itself, once players are
2,048 m from it. A camera that flies more than 4 km away from the only player takes the origin
with it. Positions a script keeps are then moved: add the `shift` of
`WorldStreamingService.OriginMoved` to them.

- Weather, a `GpuBodyField`, a wormhole to another world and a model far outside the world keep
  the origin where it is. The log then has one warning that names what does.
- On a server the origin goes with the players' characters. A client that flies a free camera
  far from everybody sees coarse positions there.
- One origin serves everybody. Players on two sides of a planet share it, and those farther than
  4 km from it walk on coarse ground.

## What it does not do yet

- Water lies level along +Y, on a planet as well.
- A box that lies on a `Part` of the shape `Ball` touches it at one place, so it rocks and does
  not fall asleep. Smooth ground and flat parts have no such trouble.
- A rope, a cloth or a chain of bones with a `Gravity` of its own has it turned to the up of its
  place. Its strength stays what you set.
