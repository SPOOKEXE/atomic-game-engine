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
-- The layers wear the materials of `builtin_demos/shared/assets/image/ground`, which the build bakes, so nothing
-- has to be downloaded first.

local Lighting = game:GetService("Lighting")

local HORIZON = 160000
-- Metres from the eye to the last shrubs, and to the last trees drawn one by one: there a
-- crown is under two pixels wide.
local WOOD_REACH = 400
local TREE_REACH = 4000
-- And to the last grass.
local GRASS_REACH = 56
-- What is shown first: the name of a view, or "Flight". The views are in
-- `Island.client.luau`.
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
haze.HazeDistance = 110000
haze.Enabled = true
haze.Parent = Lighting

local sky = Instance.new("SkyboxCompute")
sky.Name = "Island Sky"
sky.Shader = Enum.SkyboxComputeShader.Gradient
-- Three degrees from the middle to its faint edge. The usual 0.025 is thirteen.
sky.SunSize = 0.0012
sky.Parent = Lighting

local air = Instance.new("AtmosphereProcedural")
air.Name = "Sea Air"
air.Density = 0.25
air.Haze = 0.8
air.Parent = Lighting

-- A fair day. The sky with its clouds is made once and kept, for as long as they stand
-- still. With a `WindSpeed` above 0 it is made anew every frame.
local clouds = Instance.new("CloudCompute")
clouds.Name = "Fair Weather"
clouds.Shader = Enum.CloudComputeShader.Cumulus
clouds.Color = Color3.fromRGB(250, 251, 255)
clouds.Cover = 0.47
clouds.Density = 0.9
clouds.CellSize = 2
clouds.Detail = 1
clouds.Thickness = 0.05
clouds.Steps = 4
clouds.WindSpeed = 0
clouds.Seed = 7
clouds.Parent = Lighting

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
	layer.MaterialId = `demoassets/shared/image/ground/{material}.amat`
	layer.TileSize = tile
	layer.Color = color
	for property, value in rules do
		(layer :: any)[property] = value
	end
	layer.Parent = ground
end

-- Later layers lie over earlier ones.
-- Real grass stops at `GRASS_REACH`. From there on the ground itself is drawn a few times more, each
-- time higher and with fewer tufts, so no meadow goes bald.
Layer(0, "Grass", "meadow", 3.4, Color3.new(0.66, 0.68, 0.66), {
	TurfHeight = 0.55,
	TurfFrom = GRASS_REACH * 0.8,
	TurfSize = 0.35,
	TurfColor = Color3.new(0.8, 0.92, 0.75),
})
-- Too steep to stay a meadow, and wet enough to be green all the same.
Layer(1, "Wood floor", "woodland", 3.2, Color3.new(0.55, 0.82, 0.58), { MinimumSlope = 24, SlopeBlend = 8 })
Layer(2, "Sand", "beach", 9, Color3.new(0.87, 0.87, 0.90), { MaximumHeight = 3, HeightBlend = 2 })
-- The beds of the rivers and the stones along them.
Layer(3, "River stones", "stones", 2.9, Color3.new(1, 1, 1), { NearWater = 1.2 })
Layer(4, "Rock", "crag", 30, Color3.new(0.56, 0.59, 0.62), { MinimumSlope = 42, SlopeBlend = 9 })
-- The wood where a tree is a pixel or two and no longer closes over the next: the tops of its
-- crowns, under the trees that are still drawn and on to the horizon. It keeps to the slopes and
-- heights the trees below bear: whole to 23 degrees and 1230 metres, gone at 35 degrees
-- and 2000 metres. Two layers, for it ends sharply at the beach and slowly at the top.
local function Canopy(index: number, name: string, lowest: number, highest: number, blend: number)
	Layer(index, name, "meadow", 48, Color3.new(0.53, 0.59, 0.52), {
		From = TREE_REACH * 0.2,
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
-- The box its shore is looked for in, which goes along with whoever looks: a coast of
-- hundreds of kilometres has surf wherever somebody stands on it.
sea.Size = Vector3.new(512, 600, 512)
sea.CellSize = 512 / 384
sea.ShoreWaves = true
sea.ShoreFollowsViewer = true
sea.Density = 1025
-- An ocean swell that comes round the island from every side, most of it onto the coast of
-- the view "Coast".
sea.WaveModel = Enum.WaterWaveModel.Swell
sea.WaveHeight = 1.3
sea.WaveLength = 75
sea.WaveDirection = 130
sea.WaveSpread = 150
sea.WaveCount = 16
-- Under full white, or the sun burns out the dents and folds in it.
sea.FoamColor = Color3.fromRGB(206, 215, 219)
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
-- The beeches stand in clumps some seventy metres wide whose crowns touch, with open
-- meadow between them. Palms keep to the first metres over the water, or they would fill
-- every clearing.
local vegetation = game:GetService("VegetationService")
vegetation:SetRecipe("Beech", {
	Size = { Height = 18, Spread = 5.2, SizeVariation = 0.36 },
	Stem = { Lean = 8, Crook = 0.34 },
	Leaves = { LeafColor = "#27381a", LeafAccent = "#46562a", AutumnColor = "#4e5a2a", Translucency = 0.85 },
	Niche = { Temperature = { 8, 13, 28, 36 }, Moisture = { 0.2, 0.35, 1, 1 }, WaterDistance = { 1.8, 3.6, 10000, 10000 }, Slope = { 0, 0, 24, 35 } },
	Placement = { Spacing = 3.4, Abundance = 1.8, GroundTint = 0.2, PatchSize = 70, PatchStrength = 0.93 },
})
-- Its young ones stand where a gap or the edge of the wood gives them light, branched to
-- the ground, so one does not look in between bare trunks from the meadow.
vegetation:SetRecipe("Young Beech", {
	Form = "Tree",
	Stratum = "Understory",
	Size = { Height = 5.5, Spread = 1.7, SizeVariation = 0.5 },
	Stem = { StemRadius = 0.05, RootFlare = 0.2, BareStem = 0.06, Lean = 12, Crook = 0.4, BarkColor = "#847e74", BarkAccent = "#625e56" },
	Branches = { BranchCount = 26, BranchAngleLow = 78, BranchAngleHigh = 34, TwigCount = 4 },
	Leaves = { LeafCount = 2200, LeafLength = 0.25, LeafWidth = 0.6, LeafColor = "#2e3f1c", LeafAccent = "#4c5c2c", AutumnColor = "#56602c", Translucency = 0.85 },
	Niche = { Temperature = { 8, 13, 28, 36 }, Moisture = { 0.2, 0.35, 1, 1 }, WaterDistance = { 1.8, 3.6, 10000, 10000 }, Slope = { 0, 0, 28, 38 }, Light = { 0.08, 0.3, 0.9, 1 } },
	Placement = { Abundance = 0.6, Spacing = 2.4, PatchSize = 11, PatchStrength = 0.7, Shade = 0.45, GroundTint = 0.2, Collision = 0 },
	Wind = { Flexibility = 0.45 },
})
-- What falls from them lies under them: twigs, and leaves in drifts.
vegetation:SetRecipe("Dead Twigs", {
	Form = "Log",
	Stratum = "Ground",
	Size = { Height = 1.1, Spread = 0.3, SizeVariation = 0.6 },
	Stem = { StemRadius = 0.016, Crook = 1, BarkColor = "#6a5c4c", BarkAccent = "#463c32" },
	Branches = { BranchCount = 5 },
	Leaves = { LeafColor = "#5a4e3e", LeafAccent = "#5a4e3e", Evergreen = 1 },
	Flowers = { CenterColor = "#8a7458" },
	Niche = { Temperature = { 0, 8, 28, 36 }, Moisture = { 0, 0, 1, 1 }, Slope = { 0, 0, 24, 34 }, Light = { 0, 0, 0.3, 0.65 } },
	Placement = { Abundance = 0.7, Spacing = 0.9, PatchSize = 5, PatchStrength = 0.8, SlopeAlign = 1, Sink = 0 },
	Wind = { Flexibility = 0 },
})
vegetation:SetRecipe("Leaf Litter", {
	Form = "Grass",
	Stratum = "Ground",
	Leaf = "Lobed",
	Size = { Height = 0.045, Spread = 0.55, SizeVariation = 0.5 },
	Blades = { BladeCount = 18, BladeWidth = 0.055 },
	Leaves = { LeafColor = "#66502f", LeafAccent = "#94794a", AutumnColor = "#66502f", Evergreen = 1, Translucency = 0.1 },
	Niche = { Temperature = { 0, 8, 28, 36 }, Moisture = { 0, 0, 1, 1 }, Slope = { 0, 0, 28, 38 }, Light = { 0, 0, 0.35, 0.75 } },
	Placement = { Abundance = 2.6, Spacing = 0.2, PatchSize = 3, PatchStrength = 0.8, SlopeAlign = 1, Sink = 0 },
	Wind = { Flexibility = 0 },
})
-- Low round leaves in the green of the grass they stand in.
vegetation:SetRecipe("Coltsfoot", {
	Leaves = { LeafColor = "#3c4a24", LeafAccent = "#4e5c2f" },
})
-- And moss between it, where the shade keeps the ground damp.
vegetation:SetRecipe("Moss", {
	Size = { Height = 0.03, Spread = 0.15, SizeVariation = 0.7 },
	-- Hardly greener than the ground it lies on, so a cushion has no outline.
	Leaves = { LeafColor = "#333b1c", LeafAccent = "#404824", AutumnColor = "#3f401f" },
	Niche = { Temperature = { 0, 8, 28, 36 }, Moisture = { 0.3, 0.45, 1, 1 }, Light = { 0, 0, 0.5, 0.9 } },
	Placement = { Abundance = 3.5, Spacing = 0.12, PatchSize = 1.6, PatchStrength = 0.95 },
})
vegetation:SetRecipe("Palm", {
	Leaves = { LeafColor = "#2f401f", LeafAccent = "#4d5a30", AutumnColor = "#6a6838" },
	Niche = { WaterDistance = { 0.2, 1, 12, 40 }, Slope = { 0, 0, 22, 33 } },
})
vegetation:SetRecipe("Hazel", {
	Leaves = { LeafColor = "#324322", LeafAccent = "#525f32", AutumnColor = "#4f5a2c" },
	Niche = { Temperature = { 8, 13, 28, 36 }, WaterDistance = { 1, 2.4, 10000, 10000 } },
	Placement = { Abundance = 0.95 },
})
-- Reeds in stands with open bank between them, not a hedge along every creek.
vegetation:SetRecipe("Bulrush", {
	Size = { Height = 1.5 },
	Leaves = { LeafColor = "#40592a", LeafAccent = "#6b7a3a" },
	Flowers = { PetalColor = "#4a3020", PetalAccent = "#5c3e2a" },
	Placement = { Abundance = 2.5, PatchSize = 14, PatchStrength = 1 },
})
vegetation:SetRecipe("Short Grass", {
	Leaves = { LeafColor = "#414822", LeafAccent = "#535a2e", AutumnColor = "#6a683a" },
	-- Thin in deep shade, but there: no floor of the wood is bare, nor a meadow that lost its trees.
	Niche = { Temperature = { 0, 8, 28, 36 }, Light = { -0.2, 0.12, 1, 1 } },
})

-- Ferns of the meadow stand where the view has lost its trees: no brighter than the grass.
vegetation:SetRecipe("Fern", {
	Leaves = { LeafColor = "#3b4a20", LeafAccent = "#566030", AutumnColor = "#5f6034", LeafLength = 0.6 },
	Placement = { GroundTint = 0.4 },
})
vegetation:SetRecipe("Daisy", {
	Niche = { Temperature = { 0, 8, 28, 36 } },
	Placement = { Abundance = 3.5, PatchSize = 2.5, PatchStrength = 1 },
})

local wood = Instance.new("VegetationLayer")
wood.Name = "Island wood"
wood.Species = "Beech, Palm, Hazel, Fern, Short Grass, Meadow Grass, Coltsfoot, Daisy, Buttercup, Bulrush, Young Beech, Fallen Log, Dead Twigs, Leaf Litter, Moss"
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
wood.GroundDistance = GRASS_REACH
-- Leaves shade the leaves behind them, so a crown is dark inside.
wood.CrownShade = 1
wood.LushColor = Color3.fromRGB(61, 71, 36)
wood.MossColor = Color3.fromRGB(50, 64, 34)
wood.DryColor = Color3.fromRGB(84, 86, 44)
wood.ColdColor = Color3.fromRGB(78, 100, 62)
wood.Parent = workspace

-- --- open views -------------------------------------------------------------

-- No tree stands between a place one looks from and the fall one looks at, and the meadow
-- is one. What is small stays.
local OPEN: { { From: Vector3, To: Vector3, Wide: number } } = {
	{ From = Vector3.new(9765, 0, -17170), To = Vector3.new(9803, 0, -17217), Wide = 26 },
	{ From = Vector3.new(3266, 0, -18566), To = Vector3.new(3294, 0, -18423), Wide = 9 },
	{ From = Vector3.new(3312, 0, -18452), To = Vector3.new(3296, 0, -18423), Wide = 9 },
	{ From = Vector3.new(3322, 0, -18470), To = Vector3.new(3296, 0, -18423), Wide = 9 },
}
for _, open in OPEN do
	local way = open.To - open.From
	for along = 0, way.Magnitude + open.Wide, open.Wide do
		local over = open.From + way.Unit * math.min(along, way.Magnitude) + Vector3.new(0, 4000, 0)
		local place = ground:FindGround(over, Vector3.new(0, -8000, 0))
		if place then
			for _, plant in vegetation:GetPlantsNear(place, open.Wide, wood, { Ground = false }) do
				if plant.Height > 2 then
					vegetation:Clear(plant.Position, 0.3, wood)
				end
			end
		end
	end
end

-- --- the view before there is a character to follow --------------------------

-- Whoever goes on foot starts beside the pond, a short walk from its fall.
local beside = ground:FindGround(Vector3.new(3262, 4000, -18572), Vector3.new(0, -8000, 0))
if beside then
	local start = Instance.new("SpawnLocation")
	start.Name = "Beside the pond"
	start.Size = Vector3.new(4, 0.4, 4)
	start.CFrame = CFrame.lookAt(beside, Vector3.new(3294, beside.Y, -18423))
	start.Transparency = 1
	start.CanCollide = false
	start.CastShadow = false
	start.Anchored = true
	start.Parent = workspace
	-- The bank climbs behind a player, so their camera hangs low over it: no grass there.
	for behind = 0, 14, 3.5 do
		local over = start.Position - start.CFrame.LookVector * behind + Vector3.new(0, 400, 0)
		local place = ground:FindGround(over, Vector3.new(0, -800, 0))
		if place then
			vegetation:Clear(place, 3.5, wood)
		end
	end
end

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
local shot = starterPlayerScripts and starterPlayerScripts:FindFirstChild("DemoCamera")
if shot then
	(script :: any).DemoViews.Parent = shot
	shot:SetAttribute("Name", "Island Camera")
	shot:SetAttribute("View", VIEW)
	shot:SetAttribute("FieldOfView", 70)
	shot:SetAttribute("FarPlaneZ", HORIZON * 1.3)
end

-- --- stones on the banks ---------------------------------------------------

-- Last, because each mesh is made while the script sleeps, and the camera does not wait.
-- A stone as water leaves it: a ball of triangles, pushed in and out by a few waves that
-- have no place in common, and flat underneath.
local function StoneMesh(seed: number): EditableMesh
	local ROWS, COLUMNS = 14, 22
	local draw = Random.new(seed)
	local waves: { { Way: Vector3, Start: number, High: number } } = {}
	for wave = 1, 7 do
		table.insert(waves, {
			Way = draw:NextUnitVector3() * (1.2 + wave * 0.75),
			Start = draw:NextNumber(0, math.pi * 2),
			High = 0.2 / wave ^ 0.8,
		})
	end
	local function at(row: number, column: number): Vector3
		local down, round = math.pi * row / ROWS, 2 * math.pi * column / COLUMNS
		local way = Vector3.new(math.sin(down) * math.cos(round), math.cos(down), math.sin(down) * math.sin(round))
		local out = 1
		for _, wave in waves do
			out += math.sin(way:Dot(wave.Way) * 1.6 + wave.Start) * wave.High
		end
		return way * out * 0.5
	end
	local vertices, indices = {}, {}
	for row = 0, ROWS do
		for column = 0, COLUMNS do
			local place = at(row, column)
			local step = 0.35
			local across = at(row, column + step) - at(row, column - step)
			local along = at(math.min(row + step, ROWS), column) - at(math.max(row - step, 0), column)
			local normal = across:Cross(along)
			table.insert(vertices, {
				Position = place,
				Normal = if normal.Magnitude > 1e-6 then normal.Unit else place.Unit,
				UV = Vector2.new(column / COLUMNS * 2, row / ROWS),
			})
		end
	end
	for row = 0, ROWS - 1 do
		for column = 0, COLUMNS - 1 do
			local a = row * (COLUMNS + 1) + column
			local b, c, d = a + 1, a + COLUMNS + 1, a + COLUMNS + 2
			for _, corner in { a, b, c, b, d, c } do
				table.insert(indices, corner)
			end
		end
	end
	local mesh = Instance.new("EditableMesh")
	mesh.Name = "Stone " .. seed
	mesh.Parent = game:GetService("ReplicatedStorage")
	assert(mesh:SetGeometry(vertices, indices), "a stone was refused")
	return mesh
end

-- A few big stones where the water of a view meets its bank, half in the ground. The
-- small ones are the ground's own.
local stones = { StoneMesh(1), StoneMesh(2), StoneMesh(3) }
local BANKS = {
	{ Place = Vector3.new(3284, 0, -18490), Reach = 60, Stones = 40 },
	{ Place = Vector3.new(9835, 0, -17100), Reach = 45, Stones = 24 },
}
local cast = Random.new(5)
for _, bank in BANKS do
	local laid, tries = 0, 0
	while laid < bank.Stones and tries < 1500 do
		tries += 1
		local angle, away = cast:NextNumber(0, math.pi * 2), bank.Reach * math.sqrt(cast:NextNumber())
		local over = bank.Place + Vector3.new(math.cos(angle) * away, 4000, math.sin(angle) * away)
		local place = ground:FindGround(over, Vector3.new(0, -8000, 0))
		local wet = if place then vegetation:SampleClimate(wood, place).WaterDistance else 1000
		if place == nil or wet < -0.5 or wet > 0.8 then
			continue
		end
		laid += 1
		-- Up to a man's height and more: what is lower than the reeds nobody sees.
		local size = 1 + 2.6 * cast:NextNumber() ^ 2
		local stone = Instance.new("MeshPart")
		stone.Name = "Stone"
		stone.Anchored = true
		stone.Size = Vector3.new(size * cast:NextNumber(1, 1.5), size * cast:NextNumber(0.6, 0.9), size)
		stone.CFrame = CFrame.new(place + Vector3.new(0, size * 0.18, 0))
			* CFrame.Angles(cast:NextNumber(-0.2, 0.2), cast:NextNumber(0, math.pi * 2), cast:NextNumber(-0.2, 0.2))
		stone.MeshId = stones[cast:NextInteger(1, #stones)].ContentId
		stone.Color = Color3.fromRGB(240, 238, 226):Lerp(Color3.fromRGB(180, 190, 164), cast:NextNumber())
		local material = Instance.new("Material")
		material.MaterialId = "demoassets/shared/image/ground/ledge.amat"
		material.Parent = stone
		stone.Parent = workspace
	end
end
