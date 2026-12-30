--!strict
-- One layer that knows every built-in species, on ground where the temperature
-- noise runs from freezing to desert: spruce and heather in one place, oak and
-- meadow in the next, acacia and cactus beyond. No border is drawn anywhere.
--
-- The painted square stops short of the ground's edge, so the bare frame shows
-- where the paint ends.
--
-- The script prints where the coldest, the mildest and the hottest spots are and
-- what grows most there.
--
-- Run it: `client --script VegetationClimates.luau`

local masks = game:GetService("MaskService")
local vegetation = game:GetService("VegetationService")
local Lighting = game:GetService("Lighting")

local MASK = "Vegetation"
local SIDE = 280
local PAINTED = 240
local CELLS = 100
local UP = Vector3.new(0, 1, 0)
-- Trodden ground, and the metres one tile of it covers.
local MATERIAL = "demoassets/shared/image/ground/meadow.amat"
local TILE = 3.4
local LEAN = 0.4

Lighting.ClockTime = 10.5
Lighting.GeographicLatitude = 40
-- The sun stands well over the light of the sky, or no shade of a plant could be seen.
Lighting.Brightness = 2.5
Lighting.OutdoorAmbient = Color3.fromRGB(84, 98, 124)
-- Light off the ground, for what faces down.
Lighting.Ambient = Color3.fromRGB(42, 46, 40)
-- What the maps of the sun are too coarse for: the foot of a blade, a leaf over a leaf.
Lighting.ContactShadowLength = 0.5
Lighting.MicroShadows = 1

local sky = Instance.new("SkyboxCompute")
sky.Name = "Climate Sky"
sky.Shader = Enum.SkyboxComputeShader.Gradient
sky.SunSize = 0.04
sky.Parent = Lighting

local air = Instance.new("AtmosphereProcedural")
air.Name = "Climate Air"
air.Density = 0.2
air.Haze = 0.7
air.Samples = 12
air.Parent = Lighting

local function Height(x: number, z: number): number
	return 5 * math.noise(x * 0.014, 2.5, z * 0.014) + 1.1 * math.noise(x * 0.05, 9.5, z * 0.05)
end

local function NormalAt(x: number, z: number): Vector3
	local reach = 0.4
	return Vector3.new(
		Height(x - reach, z) - Height(x + reach, z),
		2 * reach,
		Height(x, z - reach) - Height(x, z + reach)
	).Unit
end

local mesh = Instance.new("EditableMesh")
mesh.Name = "GroundMesh"
mesh.Parent = workspace

local ids: { number } = {}
local places: { Vector3 } = {}
local low: number, high: number = math.huge, -math.huge
for row = 0, CELLS do
	for column = 0, CELLS do
		local x, z = (column / CELLS - 0.5) * SIDE, (row / CELLS - 0.5) * SIDE
		local place = Vector3.new(x, Height(x, z), z)
		low = math.min(low, place.Y)
		high = math.max(high, place.Y)
		table.insert(places, place)
		table.insert(ids, mesh:AddVertex(place, NormalAt(x, z), Vector2.new(x / TILE, z / TILE)))
	end
end
for row = 0, CELLS - 1 do
	for column = 1, CELLS do
		local at = row * (CELLS + 1) + column
		local below = at + CELLS + 1
		mesh:AddTriangle(ids[at], ids[below], ids[at + 1])
		mesh:AddTriangle(ids[at + 1], ids[below], ids[below + 1])
	end
end

local ground = Instance.new("MeshPart")
ground.Name = "Ground"
ground.Anchored = true
ground.Size = Vector3.new(SIDE, high - low, SIDE)
ground.Position = Vector3.new(0, (low + high) / 2, 0)
ground.MeshId = mesh.ContentId
ground.Parent = workspace

local floor = Instance.new("Material")
floor.MaterialId = MATERIAL
floor.Parent = ground

-- Everything, then a frame of strokes that takes the edge back.
masks:Fill(ground, MASK, 1)
local WIDTH = (SIDE - PAINTED) / 2
for _, across in { true, false } do
	for _, side in { -1, 1 } do
		local edge = side * (SIDE - WIDTH) / 2
		local stroke: { Vector3 } = {}
		for step = 0, 70 do
			local along = (step / 70 - 0.5) * SIDE
			local x, z = if across then along else edge, if across then edge else along
			table.insert(stroke, Vector3.new(x, Height(x, z), z))
		end
		masks:PaintStroke(ground, stroke, WIDTH / 2 + 1, 1, MASK, { Erase = true, Hardness = 0.95 })
	end
end

-- One species may be in several biomes.
local grown: { string } = {}
for _, biome in { "Boreal Forest", "Desert", "Meadow", "Savanna", "Temperate Forest", "Tropical Shore", "Wetland" } do
	for _, species in vegetation:GetBiomes()[biome] do
		if not table.find(grown, species) then
			table.insert(grown, species)
		end
	end
end

local layer = Instance.new("VegetationLayer")
layer.Name = "Every Climate"
layer.Mask = MASK
layer.Species = table.concat(grown, ", ")
layer.Seed = 3
layer.Temperature = 11
layer.TemperatureVariation = 30
layer.Moisture = 0.5
layer.MoistureVariation = 0.35
layer.ClimateScale = 150
layer.ViewDistance = 300
-- The trees alone, so the wood is still there for a camera that flies far off the square.
layer.FarDistance = 1500
layer.GroundDistance = 64
-- How much a crown shades its own leaves and what grows under it.
layer.CrownShade = 0.45
layer.Parent = workspace

local EARTH = Color3.fromRGB(112, 92, 68)
-- The ground has a picture of its own, so a vertex says only which way its colour leans: as
-- bright as the brightest of the three, and part of the way to that hue.
local function Tint(color: Color3): Color3
	local most = math.max(color.R, color.G, color.B, 0.01)
	return Color3.new(1, 1, 1):Lerp(Color3.new(color.R / most, color.G / most, color.B / most), LEAN)
end
local weights = masks:SamplePoints(ground, MASK, places, UP)
for index, id in ids do
	local place = places[index]
	local grown = vegetation:GetGroundColor(layer, place, NormalAt(place.X, place.Z)):Lerp(EARTH, 0.4)
	mesh:SetVertexColor(id, Tint(EARTH:Lerp(grown, buffer.readf32(weights, (index - 1) * 4))))
end

local MARGIN = PAINTED / 2 - 20
type Spot = { Name: string, Wanted: number, Place: Vector3, Temperature: number }
local spots: { Spot } = {
	{ Name = "coldest", Wanted = -100, Place = UP, Temperature = math.huge },
	{ Name = "mildest", Wanted = 14, Place = UP, Temperature = math.huge },
	{ Name = "hottest", Wanted = 100, Place = UP, Temperature = math.huge },
}
for _, place in places do
	if math.abs(place.X) < MARGIN and math.abs(place.Z) < MARGIN then
		local climate = vegetation:SampleClimate(layer, place, UP)
		for _, spot in spots do
			if math.abs(climate.Temperature - spot.Wanted) < math.abs(spot.Temperature - spot.Wanted) then
				spot.Place, spot.Temperature = place, climate.Temperature
			end
		end
	end
end
for _, spot in spots do
	local counts: { [string]: number } = {}
	for _, plant in vegetation:GetPlantsNear(spot.Place, 18, layer) do
		counts[plant.Species] = (counts[plant.Species] or 0) + 1
	end
	local names: { string } = {}
	for name in counts do
		table.insert(names, name)
	end
	table.sort(names, function(left, right)
		return if counts[left] == counts[right] then left < right else counts[left] > counts[right]
	end)
	print(
		string.format(
			"%s: %.1f C at (%d, %d): %s",
			spot.Name,
			spot.Temperature,
			spot.Place.X,
			spot.Place.Z,
			table.concat(names, ", ", 1, math.min(#names, 6))
		)
	)
end

-- A player stands in the middle with their camera behind them, so nothing as tall as they are grows there.
for behind = 0, 14, 3.5 do
	for _, plant in vegetation:GetPlantsNear(Vector3.new(0, Height(0, behind), behind), 5, layer, { Ground = false }) do
		if plant.Height > 1 then
			vegetation:Clear(plant.Position, 0.3, layer)
		end
	end
end

-- The view before there is a character to follow.
local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
local shot = starterPlayerScripts and starterPlayerScripts:FindFirstChild("DemoCamera")
if shot then
	shot:SetAttribute("Name", "VegetationClimates Camera")
	shot:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, 62, 168), Vector3.new(0, 0, 10)))
	shot:SetAttribute("FieldOfView", 60)
	shot:SetAttribute("FarPlaneZ", 2000)
end
