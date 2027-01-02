--!strict
-- The land the storm demos stand on: rolling farm country with a flat strip for the town, fields and
-- a road, and what grows on it. The ground is `Workspace.Terrain`, smooth, from the `Hills` recipe.
--
-- North is -Z. The road runs along X through the origin, and the town's ground is at height 0.

local Country = {}

-- Half the length and half the depth of the level ground the town stands on.
Country.HALF = Vector3.new(380, 0, 190)
-- Half the width of the road, with its gravel.
Country.ROAD = 11
Country.HORIZON = 4000
-- The height of the snow line on a day without snow.
Country.NO_SNOW = 1e5
-- How far from the edge of the town the hills begin to sink towards it, in metres.
local CALM = 112
-- The middle of the pond, at the height of its water.
Country.POND = Vector3.new(-30, -0.9, 148)
-- The fields, by their corners.
Country.Fields = {
	{ Crop = "Wheat", From = Vector3.new(246, 0, 30), To = Vector3.new(366, 0, 176) },
	{ Crop = "Corn", From = Vector3.new(-366, 0, -176), To = Vector3.new(-250, 0, -30) },
}

local ground: Terrain = (workspace :: any).Terrain
local layers: { [string]: TerrainLayer } = {}

-- The height of the ground under a place, 0 where there is none.
function Country.Height(x: number, z: number): number
	local at = ground:FindGround(Vector3.new(x, 600, z), Vector3.new(0, -1200, 0))
	return if at ~= nil then at.Y else 0
end

local function terrainLayer(index: number, name: string, material: string, tile: number, colour: Color3, rules: { [string]: any })
	local layer = Instance.new("TerrainLayer")
	layer.Name = name
	layer.Index = index
	if material ~= "" then
		layer.MaterialId = `demoassets/shared/image/ground/{material}.amat`
		layer.TileSize = tile
	end
	layer.Color = colour
	for property, value in rules do
		(layer :: any)[property] = value
	end
	layer.Parent = ground
	layers[name] = layer
end

function Country.Land()
	ground.Smooth = true
	ground.Generator = "Hills"
	-- Of 400 tried, a seed whose hills are lowest around the town.
	ground.Seed = 279
	ground.VerticalExtent = 80
	ground.VoxelSize = 2
	ground.Horizon = Country.HORIZON
	ground.Enabled = true
	-- The hills run out towards the town first, under round brushes along its edge and along the road.
	local function calm(x: number, z: number, radius: number)
		assert(ground:FlattenBall(Vector3.new(x, 0, z), radius, 1), "the ground refused to be calmed")
	end
	for side = -1, 1, 2 do
		for x = -Country.HALF.X, Country.HALF.X, 76 do
			calm(x, side * Country.HALF.Z, CALM)
		end
		for z = -Country.HALF.Z + 76, Country.HALF.Z - 76, 76 do
			calm(side * Country.HALF.X, z, CALM)
		end
		for x = Country.HALF.X + 90, 1000, 60 do
			calm(side * x, 0, 70)
		end
	end
	-- Then level ground, in boxes a brush may have. They overlap, so no seam stays between them.
	local function level(x: number, z: number, wide: number, deep: number)
		local dug = ground:DigBlock(Vector3.new(x, 40, z), Vector3.new(wide, 80, deep))
		local filled = ground:FillBlock(Vector3.new(x, -30, z), Vector3.new(wide, 60, deep))
		assert(filled and dug, "the ground refused to be levelled")
	end
	for x = -Country.HALF.X + 64, Country.HALF.X - 64, 126 do
		for z = -Country.HALF.Z + 64, Country.HALF.Z - 63, 126 do
			level(x, z, 130, 130)
		end
	end
	for side = -1, 1, 2 do
		for x = Country.HALF.X + 40, 1000, 126 do
			level(side * x, 0, 130, 34)
		end
	end
	-- A shallow bowl, 5 metres at its deepest.
	ground:DigBall(Country.POND + Vector3.new(0, 95, 0), 100, 4)
	terrainLayer(0, "Grass", "meadow", 5.2, Color3.new(0.6, 0.64, 0.5), {})
	terrainLayer(1, "Gravel", "pebbles", 4, Color3.new(0.55, 0.52, 0.47), { Grows = false })
	terrainLayer(2, "Soil", "woodland", 4.5, Color3.new(0.62, 0.55, 0.45), { Grows = false })
	-- Woods past the last tree that is a plant.
	terrainLayer(3, "Far wood", "meadow", 48, Color3.new(0.34, 0.4, 0.28), {
		From = 1300, CrownSize = 16, MinimumHeight = 14, HeightBlend = 10,
	})
	terrainLayer(4, "Snow", "", 1, Color3.new(0.8, 0.84, 0.9), { MinimumHeight = Country.NO_SNOW, HeightBlend = 60 })
	-- A slab as high as the ground changes only what it is made of.
	local function cover(from: Vector3, to: Vector3, layer: number)
		assert(ground:FillBlock((from + to) / 2 - Vector3.new(0, 3, 0), to - from + Vector3.new(0, 6, 0), layer), "the ground refused a cover")
	end
	for x = -1000, 900, 100 do
		cover(Vector3.new(x, 0, -14), Vector3.new(x + 100, 0, 14), 1)
	end
	for _, field in Country.Fields do
		cover(field.From, field.To, 2)
	end

	local pond = Instance.new("WaterBody")
	pond.Name = "Pond"
	pond.Shape = Enum.WaterShape.Ellipse
	pond.Position = Country.POND
	pond.Size = Vector3.new(76, 7, 76)
	-- The wind of the weather draws the ripples on it, and rain the rings.
	pond.WaveModel = Enum.WaterWaveModel.Calm
	pond.Color = Color3.fromRGB(30, 48, 42)
	pond.Turbidity = 0.7
	pond.ShoreFoamDepth = 0
	pond.Parent = workspace
end

-- Where a player starts: on the road, with the town ahead.
function Country.Start(at: CFrame)
	local start = Instance.new("SpawnLocation")
	start.Name = "Start"
	start.Anchored = true
	start.CanCollide = false
	start.Transparency = 1
	start.Size = Vector3.new(4, 0.2, 4)
	start.CFrame = at
	start.Parent = workspace
end

Country.Layers = layers
return Country
