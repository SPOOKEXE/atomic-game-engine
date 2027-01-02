--!strict
-- Light that goes into things and comes out elsewhere: a beach under a low sun whose sand
-- glitters, a row of materials that let light through, clouds with glowing edges, and small
-- clouds lit from inside by lamps that drift through them. And the same shore on a winter's
-- night: it snows, and an aurora hangs over the sea.
--
--   sand      `Sparkle`: single grains flash as you move, and none does in the shade
--   snow      `Sparkle` and `Scattering` in one material, drawn by an Image Composer graph
--   samples   sand, snow, wax, glitter whose `ScatterMap` is a graph too, and a leaf so thin
--             that the bars behind it show through as shadows
--   gold      a full PBR set from one graph: its flakes take the colour of the metal, lean with
--             its normal map and are gone where its `ScatterMap` shows tarnish
--   clouds    `CloudCompute.Scattering`: thin edges glow toward the light, thick middles go dark
--   lamps     `Volume.Scattering`: a lamp lights the whole small cloud and not only a spot
--   aurora    `AuroraEffect`: curtains of light far behind the clouds
--   wash      `WaterAppearance.ShoreShine`: sand mirrors the sun until it is dry after a wave
--   slabs     `SurfaceWetness`: water that shines, is wiped and dries, and oil that shines while
--             it is fresh and is dark and dull when old. `LightScattering.client.luau` pours it
--   shallows  `WaterAppearance.Caustics`: waves throw a net of sunlight on the bed, seen from
--             above and from under water. L takes a picture of lines for the net, then
--             lines under the sea's own waves
--   tank      air, coloured glass, water, clear glass and air again: the sun goes through all
--             five, and each takes its share of the light on the sand
--   mouth     a `Wormhole` on the bed of the sea, with the samples on the beach behind it
--
-- Keys 1 to 9, T and M go to a view, F flies along the beach. X turns all scattering off and on, to
-- compare. N changes between the evening and the night of the aurora, L what light the waves
-- throw on the bed.
-- `docs/engine/LIGHT_SCATTERING.md` is the guide.
--
-- Run it: `client --script LightScattering.luau`. Without a keyboard, choose with
-- `--flag demo.attributes=View=Lamps,Sky=Aurora,Scattering=false,WaterLight=Lines`.

local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local StarterPlayer = game:GetService("StarterPlayer")

local function Chosen(name: string, otherwise: any): any
	local value = script:GetAttribute(name)
	return if value == nil then otherwise else value
end

-- At the equator the afternoon sun stands over +X, which is out at sea.
Lighting.GeographicLatitude = 0

local sky = Instance.new("SkyboxCompute")
sky.Name = "Sky"
sky.SunSize = 0.0006
sky.Parent = Lighting

local air = Instance.new("AtmosphereProcedural")
air.Name = "Air"
air.Haze = 0.6
air.Parent = Lighting

local bloom = Instance.new("BloomEffect")
bloom.Name = "Bloom"
bloom.Intensity = 0.35
bloom.Parent = Lighting

-- Broken cumulus: gaps for the sun to come through, and bodies thick enough to go dark.
local weather = Instance.new("WeatherCompute")
weather.Name = "Sea Weather"
weather.Seed = 11
weather.LayerName = "light-scattering"
weather.Mode = Enum.WeatherMode.Procedural
weather.CellSizeMetres = 32
weather.BaseHeightMetres = 900
weather.ThicknessMetres = 700
weather.ExtentMetres = Vector3.new(2048, 1024, 2048)
weather.Domain = Enum.WeatherDomain.Horizon
weather.HorizonDistanceMetres = 12000
weather.TickRate = 20
weather.VapourMixingRatio = 0.016
weather.CondensateScale = 0.004
weather.Coverage = 0.36
weather.FogStrength = 0
weather.PrecipitationRate = 0
weather.WindMetresPerSecond = Vector3.zero
weather.Parent = Lighting

local clouds = Instance.new("CloudCompute")
clouds.Name = "Glowing Clouds"
clouds.Source = weather
clouds.Shader = Enum.CloudComputeShader.Cumulus
clouds.Cover = 0.55
clouds.Density = 1
clouds.WindSpeed = 3
clouds.Steps = 32
clouds.Scattering = 1
clouds.Parent = Lighting

-- Flakes fall where the weather lets them. This is their look and their ways down: from 14 m over
-- the eye to a little under it, each a bit faster or slower and a bit aside.
local flakes = Instance.new("GpuParticleField")
flakes.Name = "Snowfall"
flakes.Source = weather
flakes.Bounds = Vector3.new(24, 26, 24)
flakes:SetLayer(1, Color3.new(0.9, 0.96, 1), 0.85, 0.036, Vector3.zero)
local WAYS, WAY_BYTES = 8192, 32
local ways = buffer.create(WAYS * WAY_BYTES)
local chance = Random.new(7)
for way = 0, WAYS - 1 do
	local fall = chance:NextNumber(0.7, 1.5)
	local numbers = {
		chance:NextNumber(-24, 24), -10, chance:NextNumber(-24, 24), 18 / fall,
		chance:NextNumber(-0.35, 0.35), -fall, chance:NextNumber(-0.35, 0.35),
	}
	for index, number in numbers do
		buffer.writef32(ways, way * WAY_BYTES + (index - 1) * 4, number)
	end
	buffer.writeu32(ways, way * WAY_BYTES + 28, 1)
end
assert(flakes:SetSpawnSamples(ways), "the ways of the flakes were refused")
flakes.Parent = workspace

-- --- the aurora ------------------------------------------------------------------

local stars = Instance.new("StarsEffect")
stars.Name = "Stars"
stars.Density = 0.18
stars.Size = 1
stars.Brightness = 1.2
stars.Enabled = false
stars.Parent = Lighting

local aurora = Instance.new("AuroraEffect")
aurora.Name = "Aurora"
aurora.Brightness = 1.6
aurora.Seed = 13
aurora.Cover = 0.75
aurora.Enabled = false
aurora.Parent = Lighting

-- --- the beach -----------------------------------------------------------------

local VOXEL, SIDE = 0.5, 128
local CORNER = Vector3.new(-SIDE / 2, -12, -SIDE / 2)

-- Metres over the sea: a flat beach toward +X, and dunes behind it.
local function GroundAt(x: number, z: number): number
	local inland = 14 + math.noise(z * 0.03, 1.7) * 6 - x
	local beach = if inland > 0 then math.min(inland / 16, 1.6) else inland / 9
	local dune = math.max(inland - 26, 0) * 0.16 * (0.8 + math.noise(x * 0.05, z * 0.05, 3.2))
	return beach + math.min(dune, 5) + math.noise(x * 0.16, z * 0.16, 9.4) * 0.12
end

local ground = workspace.Terrain
ground.VoxelSize = VOXEL
ground.Smooth = true
local columns = SIDE / VOXEL + 1
local heights = buffer.create(columns * columns * 4)
for row = 0, columns - 1 do
	for column = 0, columns - 1 do
		local height = GroundAt(CORNER.X + column * VOXEL, CORNER.Z + row * VOXEL)
		buffer.writef32(heights, (row * columns + column) * 4, height - CORNER.Y)
	end
end
assert(ground:FillHeights(CORNER, VOXEL, columns, heights), "the beach was refused")

-- The sand's own material says how much it glitters.
local layer = Instance.new("TerrainLayer")
layer.Name = "Sand"
layer.Index = 0
layer.MaterialId = "demoassets/shared/image/ground/sand.amat"
layer.TileSize = 2.6
layer.Color = Color3.new(1.15, 1.12, 1.1)
layer.Parent = ground

local sea = Instance.new("WaterBody")
sea.Name = "Sea"
sea.Shape = Enum.WaterShape.Ocean
sea.Size = Vector3.new(128, 12, 128)
sea.WaveModel = Enum.WaterWaveModel.Swell
sea.WaveHeight = 0.6
sea.WaveLength = 34
sea.WaveDirection = 180
sea.WaveSpread = 20
-- The waves run up the beach and leave it wet.
sea.ShoreWaves = true
sea.CellSize = 0.5
sea.ShoreShine = 1
sea.ShoreDryTime = 40
sea.Parent = workspace

-- --- the samples ---------------------------------------------------------------

local samples = Instance.new("Folder")
samples.Name = "Samples"
samples.Parent = workspace

local function Block(name: string, size: Vector3, at: CFrame, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.CFrame = at
	part.Color = colour
	part.Parent = samples
	return part
end

type Sample = {
	Name: string,
	Color: Color3,
	MaterialId: string?,
	Scattering: number?,
	Sparkle: number?,
	Grains: number?,
}
local BALLS: { Sample } = {
	{ Name = "Gold", Color = Color3.new(1, 1, 1), MaterialId = "demoassets/LightScattering/image/gold.amat" },
	{ Name = "Sand", Color = Color3.new(1, 1, 1), MaterialId = "demoassets/shared/image/ground/sand.amat" },
	{ Name = "Snow", Color = Color3.fromRGB(236, 241, 250), Scattering = 0.6, Sparkle = 0.8, Grains = 700 },
	{ Name = "Wax", Color = Color3.fromRGB(226, 158, 92), Scattering = 1 },
	{
		Name = "Glitter",
		Color = Color3.new(1, 1, 1),
		MaterialId = "demoassets/LightScattering/image/glitter.amat",
	},
}
for index, sample in BALLS do
	local z = -15.8 - index * 2.2
	local foot = Vector3.new(-6, GroundAt(-6, z), z)
	Block("Plinth", Vector3.new(1.1, 1.6, 1.1), CFrame.new(foot + Vector3.new(0, 0.6, 0)), Color3.fromRGB(92, 88, 84))
	local ball = Block(sample.Name, Vector3.one * 1.3, CFrame.new(foot + Vector3.new(0, 2.05, 0)), sample.Color)
	ball.Shape = Enum.PartType.Ball
	local material = Instance.new("Material")
	if sample.MaterialId ~= nil then
		material.MaterialId = sample.MaterialId
	end
	if sample.Scattering ~= nil then
		material.Scattering = sample.Scattering
	end
	if sample.Sparkle ~= nil then
		material.Sparkle = sample.Sparkle
	end
	if sample.Grains ~= nil then
		material.SparkleGrains = sample.Grains
	end
	material.Parent = ball
end

-- The sun stands behind the row, so small lamps on the near side light what flashes. A grain
-- shows one lamp from one place only: many lamps are many flashes.
for index = 0, 7 do
	local at = Vector3.new(-9 - (index % 3) * 0.8, 0, -17.5 - index * 1.8)
	local bulb = Block(
		"Bulb",
		Vector3.one * 0.07,
		CFrame.new(at + Vector3.new(0, GroundAt(at.X, at.Z) + 3.6 + (index % 2) * 0.7, 0)),
		Color3.fromRGB(255, 236, 204)
	)
	bulb.Shape = Enum.PartType.Ball
	bulb.Material = Enum.Material.Neon
	bulb.CanCollide = false
	bulb.CastShadow = false
	local glow = Instance.new("PointLight")
	glow.Color = bulb.Color
	glow.Brightness = 1.1
	glow.Range = 9
	glow.Shadows = false
	glow.Parent = bulb
end

-- A leaf a few centimetres thick, with three bars between it and the sun.
local leafZ = -18 - 5 * 2.2 - 0.6
local leafFoot = Vector3.new(-6, GroundAt(-6, leafZ), leafZ)
local leaf = Block("Leaf", Vector3.new(0.03, 2, 2), CFrame.new(leafFoot + Vector3.new(0, 1.5, 0)), Color3.fromRGB(104, 158, 52))
local leafMaterial = Instance.new("Material")
leafMaterial.Scattering = 1
leafMaterial.Parent = leaf
for bar = -1, 1 do
	Block(
		"Bar",
		Vector3.new(0.14, 2.6, 0.14),
		CFrame.new(leafFoot + Vector3.new(0.7, 1.2, bar * 0.6)),
		Color3.fromRGB(60, 56, 52)
	)
end

-- Three slabs under a fluid. The wet picture lies over the map of a mesh, where a box has one
-- square for all its faces, so each is a plane on a plinth. They lean toward the sun, for one
-- who stands over them to see it in them. The oil is the same on both.
type Slab = { Name: string, Oil: boolean }
local SLABS: { Slab } = {
	{ Name = "Water", Oil = false },
	{ Name = "Fresh Oil", Oil = true },
	{ Name = "Old Oil", Oil = true },
}
for index, wet in SLABS do
	local z = 4 + index * 2.1
	local top = CFrame.new(-6, GroundAt(-6, z) + 0.9, z) * CFrame.Angles(0, 0, math.rad(-14))
	Block("Slab Plinth", Vector3.new(2, 1.6, 2), top * CFrame.new(0, -0.82, 0), Color3.fromRGB(92, 88, 84))
	local slab = Instance.new("MeshPart")
	slab.Name = wet.Name
	slab.MeshId = "engine.Plane"
	slab.Anchored = true
	slab.CanCollide = false
	slab.Size = Vector3.new(2, 1, 2)
	slab.CFrame = top
	slab.Parent = samples
	local stone = Instance.new("Material")
	stone.MaterialId = "demoassets/shared/image/ground/cliff.amat"
	stone.Parent = slab
	local fluid = Instance.new("SurfaceWetness")
	fluid.Name = "Fluid"
	if wet.Oil then
		fluid.Color = Color3.fromRGB(168, 116, 48)
		fluid.AgedColor = Color3.fromRGB(46, 36, 28)
		fluid.AgedGloss = 0.25
		fluid.AgeTime = 20
		fluid.Porosity = 0
		fluid.DryTime = 86400
	else
		fluid.DryTime = 45
	end
	fluid.Parent = slab
end

-- --- the tank and the mouths -----------------------------------------------------

-- Panes are plain glass but for three toward the sun. The sand on the bottom is that of the
-- beach, whose grains do not flash under water.
local INNER, PANE = Vector3.new(1.3, 1.3, 3), 0.05
local tankFoot = Vector3.new(-6, GroundAt(-6, -40), -40)
local bed = tankFoot + Vector3.new(0, 0.4, 0)
Block(
	"Tank Plinth",
	Vector3.new(INNER.X + 0.3, 1.6, INNER.Z + 0.3),
	CFrame.new(bed - Vector3.new(0, 0.8, 0)),
	Color3.fromRGB(92, 88, 84)
)
local bottom = Block("Tank Sand", Vector3.new(INNER.X, 0.16, INNER.Z), CFrame.new(bed + Vector3.new(0, 0.08, 0)), Color3.new(1, 1, 1))
local tankSand = Instance.new("Material")
tankSand.MaterialId = "demoassets/shared/image/ground/sand.amat"
tankSand.Parent = bottom
for index, stone in { Vector3.new(0.2, 0.2, -0.9), Vector3.new(-0.15, 0.16, -0.55), Vector3.new(0.1, 0.22, 0.8) } do
	local pebble = Block(`Pebble {index}`, Vector3.one * (0.42 - index * 0.06), CFrame.new(bed + stone), Color3.fromRGB(112, 104, 96))
	pebble.Shape = Enum.PartType.Ball
end

-- Without a map of it glass is frosted.
local smooth = Instance.new("EditableImage")
smooth.Name = "Smooth"
smooth.Parent = ReplicatedStorage
local black = buffer.create(4 * 4 * 4)
buffer.fill(black, 0, 0)
assert(smooth:Resize(4, 4) and smooth:FromBuffer(black), "the smooth map was refused")

local function Pane(name: string, size: Vector3, at: Vector3, colour: Color3)
	local pane = Block(name, size, CFrame.new(bed + at + Vector3.new(0, INNER.Y / 2, 0)), colour)
	local glass = Instance.new("Material")
	glass.TransmissionFactor = 1
	glass.IndexOfRefraction = 1.5
	glass.Thickness = PANE
	glass.RoughnessMap = smooth.ContentId
	glass.Parent = pane
end
local CLEAR = Color3.new(1, 1, 1)
local side = (INNER.X + PANE) / 2
Pane("Front Pane", Vector3.new(PANE, INNER.Y, INNER.Z), Vector3.new(-side, 0, 0), CLEAR)
for _, z in { -1, 1 } do
	local across = Vector3.new(INNER.X + PANE * 2, INNER.Y, PANE)
	Pane("Side Pane", across, Vector3.new(0, 0, z * (INNER.Z + PANE) / 2), CLEAR)
end
for index, colour in { Color3.fromRGB(235, 70, 48), Color3.fromRGB(240, 190, 60), Color3.fromRGB(60, 130, 235) } do
	local wide = INNER.Z / 3
	Pane("Coloured Pane", Vector3.new(PANE, INNER.Y, wide - 0.01), Vector3.new(side, 0, (index - 2) * wide), colour)
end

local water = Instance.new("WaterVolume")
water.Name = "Tank Water"
water.Size = Vector3.new(INNER.X, INNER.Y - 0.31, INNER.Z)
water.Position = bed + Vector3.new(0, 0.16 + water.Size.Y / 2, 0)
water.Parent = workspace

-- One mouth stands in the sea, the other on the beach. Who looks into either sees what is
-- behind the other: the samples from under water, and the sea from dry sand. A ring of stones
-- stands over its edge.
local RADIUS, STONES = 0.95, 22
local function Mouth(name: string, at: Vector3, toward: Vector3): Wormhole
	local mouth = Instance.new("Wormhole")
	mouth.Name = name
	mouth.Shape = Enum.WormholeShape.Disc
	mouth.Size = Vector3.new(RADIUS, RADIUS, 0.05)
	mouth.Depth = 0.001
	mouth.Softness = 0.001
	mouth.CFrame = CFrame.lookAt(at, at + toward)
	mouth.Parent = workspace
	for stone = 1, STONES do
		local thick = chance:NextNumber(0.2, 0.3)
		Block(
			"Ring Stone",
			Vector3.new(thick, 0.31, chance:NextNumber(0.26, 0.36)),
			mouth.CFrame * CFrame.Angles(0, 0, stone / STONES * math.pi * 2) * CFrame.new(RADIUS - 0.05 + thick / 2, 0, 0),
			Color3.fromRGB(104, 98, 90)
		)
	end
	return mouth
end
local inSea = Mouth("Mouth in the Sea", Vector3.new(41, GroundAt(41, -14) + 1.15, -14), Vector3.xAxis)
local onBeach = Vector3.new(-11, GroundAt(-11, -31) + 1.5, -31)
inSea.Destination = Mouth("Mouth on the Beach", onBeach, Vector3.new(5, 0, 8))

-- --- the small clouds ------------------------------------------------------------

local small = Instance.new("Folder")
small.Name = "Small clouds"
small.Parent = workspace

-- Each cloud is a wide body and a head that leans out of it. The noise eats into both.
type Cloud = { At: Vector3, Size: number, Seed: number, Color: Color3 }
local CLOUDS: { Cloud } = {
	{ At = Vector3.new(-3, 4.6, 21), Size = 1, Seed = 5, Color = Color3.fromRGB(255, 122, 48) },
	{ At = Vector3.new(1, 6.4, 31), Size = 1.35, Seed = 8, Color = Color3.fromRGB(84, 150, 255) },
	{ At = Vector3.new(-4, 4.8, 41), Size = 1.1, Seed = 13, Color = Color3.fromRGB(255, 70, 150) },
}
local PUFFS = {
	{ At = Vector3.zero, Bounds = Vector3.new(3.2, 1.7, 4.2) },
	{ At = Vector3.new(0.3, 1.5, 0.9), Bounds = Vector3.new(2.3, 1.7, 2.4) },
}
local lamps: { Part } = {}
for index, cloud in CLOUDS do
	for puff, part in PUFFS do
		local volume = Instance.new("FogVolume")
		volume.Name = `Cloud {index} Puff {puff}`
		volume.Position = cloud.At + part.At * cloud.Size
		volume.Bounds = part.Bounds * cloud.Size
		volume.Shape = Enum.VolumeShape.Ellipsoid
		volume.Color = Color3.fromRGB(214, 220, 232)
		volume.Density = 2.2
		volume.Extinction = 0.9
		volume.Falloff = 0.8
		volume.NoiseScale = 1.5
		volume.NoiseStrength = 1
		volume.Steps = 40
		volume.ShadowSteps = 8
		volume.Seed = cloud.Seed + puff
		volume.Scattering = 1
		volume.Parent = small
	end

	local lamp = Instance.new("Part")
	lamp.Name = `Lamp {index}`
	lamp.Anchored = true
	lamp.CanCollide = false
	lamp.CastShadow = false
	lamp.Shape = Enum.PartType.Ball
	lamp.Size = Vector3.one * 0.18
	lamp.Position = cloud.At
	lamp.Color = cloud.Color
	lamp.Material = Enum.Material.Neon
	local light = Instance.new("PointLight")
	light.Color = cloud.Color
	light.Brightness = 6
	light.Range = 14
	light.Shadows = false
	light.Parent = lamp
	lamp.Parent = small
	lamps[index] = lamp
end

-- Each lamp drifts about inside its cloud.
RunService.Heartbeat:Connect(function()
	local seconds = time()
	for index, cloud in CLOUDS do
		local t = seconds * 0.4 + index * 2.1
		local off = Vector3.new(math.sin(t), math.sin(t * 1.7) * 0.6, math.cos(t * 0.8))
		lamps[index].Position = cloud.At + PUFFS[1].Bounds * cloud.Size * 0.6 * off
	end
end)

-- --- to compare --------------------------------------------------------------------

-- What a file says about scattering a property cannot take away, so each has a dull twin.
local DULL: { [string]: string } = {
	["demoassets/shared/image/ground/sand.amat"] = "demoassets/shared/image/ground/sand_dull.amat",
	["demoassets/LightScattering/image/snow.amat"] = "demoassets/LightScattering/image/snow_dull.amat",
	["demoassets/LightScattering/image/gold.amat"] = "demoassets/LightScattering/image/gold_dull.amat",
	["demoassets/LightScattering/image/glitter.amat"] = "demoassets/LightScattering/image/glitter_dull.amat",
}

type Kept = { Where: any, Property: string, Value: any, Without: any }
local kept: { Kept } = {}
for _, place in { workspace :: Instance, Lighting :: Instance } do
	for _, what in place:GetDescendants() do
		local properties = if what:IsA("Material") then { "Scattering", "Sparkle" }
			elseif what:IsA("FogVolume") or what:IsA("CloudCompute") then { "Scattering" }
			else {}
		for _, property in properties do
			table.insert(kept, { Where = what, Property = property, Value = (what :: any)[property], Without = 0 })
		end
		local dull = if what:IsA("Material") then DULL[(what :: any).MaterialId] else nil
		if dull ~= nil then
			table.insert(kept, { Where = what, Property = "MaterialId", Value = (what :: any).MaterialId, Without = dull })
		end
	end
end

local scattering = Chosen("Scattering", true)

type Look = {
	Time: number,
	Dome: Enum.SkyboxComputeShader,
	Air: Enum.AtmosphereProceduralShader,
	Thick: number,
	Brightness: number,
	Ambient: Color3,
	Outdoor: Color3,
	Clouds: Color3,
	Cover: number,
	-- How wide a cloud is, in cells of the weather.
	Wide: number,
	Celsius: number,
	Vapour: number,
	-- Millimetres of water in an hour, and the ground it leaves.
	Snow: number,
	Ground: string,
	Tint: Color3,
	Aurora: boolean,
}
local SKIES: { [string]: Look } = {
	Evening = {
		Time = 17.1,
		Dome = Enum.SkyboxComputeShader.Gradient,
		Air = Enum.AtmosphereProceduralShader.Earth,
		Thick = 0.22,
		Brightness = 2.6,
		Ambient = Color3.fromRGB(46, 50, 62),
		Outdoor = Color3.fromRGB(104, 116, 140),
		Clouds = Color3.fromRGB(246, 240, 236),
		Cover = 0.36,
		Wide = 16,
		Celsius = 15,
		Vapour = 0.016,
		Snow = 0,
		Ground = "demoassets/shared/image/ground/sand.amat",
		Tint = Color3.new(1.15, 1.12, 1.1),
		Aurora = false,
	},
	-- The hour is that of the moon, which stands behind the clouds as the sun does by day. The
	-- open sky lends the green of the aurora.
	Aurora = {
		Time = 16.7,
		Dome = Enum.SkyboxComputeShader.Night,
		Air = Enum.AtmosphereProceduralShader.Thin,
		Thick = 0.05,
		Brightness = 0.55,
		Ambient = Color3.fromRGB(4, 7, 10),
		Outdoor = Color3.fromRGB(6, 18, 17),
		Clouds = Color3.fromRGB(168, 210, 200),
		Cover = 0.3,
		Wide = 30,
		Celsius = -8,
		Vapour = 0.0032,
		Snow = 60,
		Ground = "demoassets/LightScattering/image/snow.amat",
		Tint = Color3.new(1, 1, 1),
		Aurora = true,
	},
}
local ORDER = { "Evening", "Aurora" }
local current = table.find(ORDER, Chosen("Sky", "Evening")) or 1
local function Show()
	for _, entry in kept do
		entry.Where[entry.Property] = if scattering then entry.Value else entry.Without
	end
	local look = SKIES[ORDER[current]]
	sky.Shader, air.Shader, air.Density = look.Dome, look.Air, look.Thick
	Lighting.ClockTime, Lighting.Brightness = look.Time, look.Brightness
	Lighting.Ambient, Lighting.OutdoorAmbient = look.Ambient, look.Outdoor
	clouds.Color = look.Clouds
	weather.Coverage, weather.FeatureCells, weather.PrecipitationRate = look.Cover, look.Wide, look.Snow
	weather.BaseTemperatureCelsius, weather.VapourMixingRatio = look.Celsius, look.Vapour
	layer.MaterialId, layer.Color = if scattering then look.Ground else DULL[look.Ground], look.Tint
	stars.Enabled, aurora.Enabled = look.Aurora, look.Aurora
end
Show()

-- What light the waves throw on the bed: the engine's net, a picture drawn by an Image Composer
-- graph that runs with the waves, or lines under the crests of the waves themselves.
local LIGHTS = { "Net", "Picture", "Lines" }
local light = table.find(LIGHTS, Chosen("WaterLight", "Net")) or 1
local function Shine()
	local name = LIGHTS[light]
	sea.CausticsMap = if name == "Picture" then "demoassets/LightScattering/image/wave_light.atex" else ""
	sea.CausticsLines = if name == "Lines" then 1 else 0
end
Shine()

local compare = Instance.new("RemoteEvent")
compare.Name = "LightScatteringCompare"
compare.Parent = ReplicatedStorage
compare.OnServerEvent:Connect(function(_sender: Player?, key: any)
	if key == "X" then
		scattering = not scattering
		print(`Scattering {if scattering then "on" else "off"}`)
	elseif key == "N" then
		current = current % #ORDER + 1
		print(`The sky of {ORDER[current]}`)
	elseif key == "L" then
		light = light % #LIGHTS + 1
		print(`Light under the waves: {LIGHTS[light]}`)
		Shine()
		return
	else
		return
	end
	Show()
end)

-- --- where one starts ------------------------------------------------------------

local start = Instance.new("SpawnLocation")
start.Name = "On the beach"
start.Size = Vector3.new(4, 0.4, 4)
start.CFrame = CFrame.lookAt(Vector3.new(-16, GroundAt(-16, 0) + 0.2, 0), Vector3.new(20, 1, 0))
start.Transparency = 1
start.CanCollide = false
start.CastShadow = false
start.Anchored = true
start.Parent = workspace

local starterPlayerScripts = StarterPlayer:FindFirstChild("StarterPlayerScripts")
local eye = starterPlayerScripts and starterPlayerScripts:FindFirstChild("DemoCamera")
if eye then
	(script :: any).DemoViews.Parent = eye
	eye:SetAttribute("Name", "Beach Camera")
	eye:SetAttribute("View", Chosen("View", "Beach"))
	eye:SetAttribute("FieldOfView", 60)
end
