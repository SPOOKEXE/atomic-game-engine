--!strict
-- A green island about 120 kilometres across, seen from the ground at your feet to the
-- horizon more than a hundred kilometres off.
--
-- The ground is `Workspace.Terrain` with `Smooth` on and the `Island` recipe: a
-- field that is made as it is looked at, so nothing of it is stored here. Layers
-- cover it by slope and height, a `VegetationLayer` grows on it, and an `Ocean`
-- lies round it. `RiverCatchment` digs beds from the mountains to the sea, and one
-- `WaterBody` with the shape `Terrain` fills them all.
--
-- Keys 1 to 9 step through fixed views, from the edge of a pond to 5 kilometres up, and F
-- flies the same way over the land every time: something to judge a picture by, and to
-- find out what a frame spends its time on.
--
-- `OriginDistance` moves the world's zero after whoever looks. Without it, places twenty
-- kilometres out are coarse numbers: a step there is two millimetres.
--
-- Run it: `client --script Island.luau --stats`
-- The layers are plain colours until their materials are in the content store.
-- `docs/engine/SMOOTH_TERRAIN.md` says how to get them.

local Lighting = game:GetService("Lighting")

local HORIZON = 160000
-- Metres from the eye to the last shrubs, and to the last trees drawn one by one: there a
-- crown is under two pixels wide.
local WOOD_REACH = 400
local TREE_REACH = 4000
-- What is shown first: the name of a view, or "Flight". The views are in
-- `client/DemoCameras/Island.client.luau`.
local VIEW = "Pond"

Lighting.ClockTime = 10
Lighting.GeographicLatitude = 21
Lighting.Brightness = 2
Lighting.OutdoorAmbient = Color3.fromRGB(128, 142, 160)
Lighting.Ambient = Color3.fromRGB(70, 78, 70)

-- The air between here and the mountains, in the colour the sky has at the horizon.
local haze = Instance.new("FogEffect")
haze.Name = "Sea Haze"
haze.Color = Color3.fromRGB(203, 211, 217)
haze.Start = 0
haze.HazeDistance = 42000
haze.Enabled = true
haze.Parent = Lighting

local sky = Instance.new("SkyboxCompute")
sky.Name = "Island Sky"
sky.Shader = Enum.SkyboxComputeShader.Gradient
sky.Parent = Lighting

local air = Instance.new("AtmosphereProcedural")
air.Name = "Sea Air"
air.Density = 0.25
air.Haze = 0.8
air.Parent = Lighting

game:GetService("WorldStreamingService").OriginDistance = 1024

-- --- the ground --------------------------------------------------------------

local ground = workspace.Terrain
ground.Generator = "Island"
ground.Seed = 7
ground.VerticalExtent = 2400
ground.Horizon = HORIZON
-- A stream for every two square kilometres that drain to one place: rivers and creeks from
-- the mountains to the sea, with falls where they are steep and ponds in the hollows.
ground.RiverCatchment = 2
ground.Smooth = true
ground.Enabled = true

local function Layer(index: number, name: string, material: string, tile: number, color: Color3, rules: { [string]: any })
	local layer = Instance.new("TerrainLayer")
	layer.Name = name
	layer.Index = index
	layer.MaterialId = `materials/polyhaven/{material}.amat`
	layer.TileSize = tile
	layer.Color = color
	for property, value in rules do
		(layer :: any)[property] = value
	end
	layer.Parent = ground
end

-- Later layers lie over earlier ones.
Layer(0, "Grass", "leafy_grass", 2, Color3.new(0.17, 0.32, 0.18), {})
-- Too steep to stay a meadow, and wet enough to be green all the same.
Layer(1, "Wood floor", "forest_ground_04", 3.2, Color3.new(0.42, 0.74, 0.36), { MinimumSlope = 24, SlopeBlend = 8 })
Layer(2, "Sand", "coast_sand_01", 15, Color3.new(1, 1, 1), { MaximumHeight = 3, HeightBlend = 2 })
-- The beds of the rivers and the stones along them.
Layer(3, "River stones", "river_small_rocks", 2.9, Color3.new(1, 1, 1), { NearWater = 1.2 })
Layer(4, "Rock", "aerial_rocks_02", 30, Color3.new(0.46, 0.62, 0.95), { MinimumSlope = 42, SlopeBlend = 9 })
-- The wood where no single tree is drawn any more: the tops of its crowns, from the
-- distance at which the plants thin out to the horizon. It keeps to the slopes and
-- heights the trees below bear: whole to 23 degrees and 1230 metres, gone at 35 degrees
-- and 2000 metres. Two layers, for it ends sharply at the beach and slowly at the top.
local function Canopy(index: number, name: string, lowest: number, highest: number, blend: number)
	Layer(index, name, "leafy_grass", 48, Color3.new(0.12, 0.27, 0.13), {
		From = TREE_REACH * 0.6,
		CrownSize = 7,
		MaximumSlope = 23,
		SlopeBlend = 12,
		MinimumHeight = lowest,
		MaximumHeight = highest,
		HeightBlend = blend,
	})
end
Canopy(5, "Low canopy", 2, 1100, 1)
Canopy(6, "High canopy", 900, 1230, 770)

-- --- the sea and the rivers --------------------------------------------------

local sea = Instance.new("WaterBody")
sea.Name = "Sea"
sea.Shape = Enum.WaterShape.Ocean
sea.Position = Vector3.new(0, 0, 0)
sea.Size = Vector3.new(1, 600, 1)
sea.Density = 1025
sea.Parent = workspace

-- One body for every river, creek and pond that `RiverCatchment` made. They lie in the
-- beds the ground has for them, so there is nothing else to place.
local fresh = Instance.new("WaterBody")
fresh.Name = "Rivers"
fresh.Shape = Enum.WaterShape.Terrain
fresh.WaveModel = Enum.WaterWaveModel.Swell
fresh.WaveHeight = 0.03
fresh.WaveLength = 2
fresh.ShoreFade = 1
fresh.Turbidity = 0.08
-- Creeks are a hand or two deep: with the usual third of a metre they would be all foam.
fresh.ShoreFoamDepth = 0.04
fresh.Parent = workspace

-- --- what grows --------------------------------------------------------------

-- The engine's beech is a tree of cool woods and turns yellow at 21 degrees, as one that
-- does badly does. These bear the warmth and are the deep green of a wet island, darker
-- than the grass. They lean to the colour of the ground, which is dry in one place and
-- wet in the next, so no two stands are the same green. Neither stands on beach sand,
-- which is for palms: they want some metres of height over the sea. Nor do trees hold on
-- to rock that is too steep for a wood floor.
local vegetation = game:GetService("VegetationService")
vegetation:SetRecipe("Beech", {
	Size = { Height = 18, Spread = 5.2 },
	Leaves = { LeafColor = "#27381a", LeafAccent = "#3b4e25", AutumnColor = "#4e5a2a" },
	Niche = { Temperature = { 8, 13, 28, 36 }, Moisture = { 0.2, 0.35, 1, 1 }, WaterDistance = { 1.8, 3.6, 10000, 10000 }, Slope = { 0, 0, 24, 35 } },
	Placement = { Spacing = 5.5, GroundTint = 0.2 },
})
vegetation:SetRecipe("Palm", {
	Leaves = { LeafColor = "#26481c", LeafAccent = "#465e28", AutumnColor = "#6a6836" },
	Niche = { Slope = { 0, 0, 22, 33 } },
})
vegetation:SetRecipe("Hazel", {
	Leaves = { LeafColor = "#284c1f", LeafAccent = "#43632b", AutumnColor = "#4c6026" },
	Niche = { Temperature = { 8, 13, 28, 36 }, WaterDistance = { 1, 2.4, 10000, 10000 } },
})
-- Reeds in stands with open bank between them, not a hedge along every creek.
vegetation:SetRecipe("Bulrush", {
	Size = { Height = 1.5 },
	Leaves = { LeafColor = "#40592a", LeafAccent = "#6b7a3a" },
	Flowers = { PetalColor = "#4a3020", PetalAccent = "#5c3e2a" },
	Placement = { Abundance = 2.5, PatchSize = 14, PatchStrength = 1 },
})
vegetation:SetRecipe("Short Grass", {
	Leaves = { LeafColor = "#42602a", LeafAccent = "#5a7834", AutumnColor = "#707440" },
	Niche = { Temperature = { 0, 8, 28, 36 } },
})

local wood = Instance.new("VegetationLayer")
wood.Name = "Island wood"
wood.Species = "Beech, Palm, Hazel, Fern, Short Grass, Buttercup, Bulrush"
wood.Seed = 11
wood.Temperature = 21
wood.TemperatureVariation = 4
-- Degrees lost for each 100 metres climbed. The usual 6.5 suits a small world, where a
-- hill has to pass for a mountain; these mountains are as high as they look.
wood.LapseRate = 0.65
wood.Moisture = 0.65
wood.WaterLevel = 1
wood.ViewDistance = WOOD_REACH
wood.FarDistance = TREE_REACH
wood.Density = 1.6
wood.GroundDistance = 56
-- Leaves shade the leaves behind them, so a crown is dark inside.
wood.CrownShade = 1
wood.LushColor = Color3.fromRGB(56, 92, 38)
wood.MossColor = Color3.fromRGB(44, 82, 38)
wood.DryColor = Color3.fromRGB(92, 104, 44)
wood.ColdColor = Color3.fromRGB(78, 100, 62)
wood.Parent = workspace

-- --- the view before there is a character to follow --------------------------

-- Whoever goes on foot starts beside the pond, a short walk from its fall.
local bank = ground:FindGround(Vector3.new(3262, 4000, -18572), Vector3.new(0, -8000, 0))
if bank then
	local start = Instance.new("SpawnLocation")
	start.Name = "Beside the pond"
	start.Size = Vector3.new(4, 0.4, 4)
	start.CFrame = CFrame.lookAt(bank, Vector3.new(3294, bank.Y, -18423))
	start.Transparency = 1
	start.CanCollide = false
	start.CastShadow = false
	start.Anchored = true
	start.Parent = workspace
end

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
local shot = starterPlayerScripts and starterPlayerScripts:FindFirstChild("DemoCamera")
if shot then
	shot:SetAttribute("Name", "Island Camera")
	shot:SetAttribute("View", VIEW)
	shot:SetAttribute("FieldOfView", 70)
	-- Temporary, until the depth image is finest far off instead of near the eye: with the
	-- usual 0.1 metres, light and fog on the far mountains come out in steps.
	shot:SetAttribute("NearPlaneZ", 0.5)
	shot:SetAttribute("FarPlaneZ", HORIZON * 1.3)
end
