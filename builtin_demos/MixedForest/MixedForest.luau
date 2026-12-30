--!strict
-- A mixed wood on a ridge: oak, beech and birch on the warm low ground, pine and
-- spruce where it is cold, fern and moss in the shade under them.
--
-- One mask, `Forest`, covers the ridge except for a glade and the track that
-- leads to it. One `VegetationLayer` names the species of both woods, and the
-- climate sorts them: it cools by the height of the ridge, so the wood changes
-- over the slope without anybody drawing a border.
--
-- Walk up to a tree and it stops you: trunks are solid near a player. Click a
-- tree to fell it. The click is read in MixedForest.client.luau,
-- and the server does the felling with `VegetationService:Harvest`.
--
-- Run it: `client --script MixedForest.luau`

local masks = game:GetService("MaskService")
local vegetation = game:GetService("VegetationService")
local Lighting = game:GetService("Lighting")

local MASK = "Forest"
local SIDE = 260
local CELLS = 130
local UP = Vector3.new(0, 1, 0)
-- The floor of a wood, and the metres one tile of it covers.
local MATERIAL = "demoassets/shared/image/ground/woodland.amat"
local TILE = 3.2
local LEAN = 0.4

Lighting.ClockTime = 9.2
Lighting.GeographicLatitude = 50
-- The sun stands well over the light of the sky, or no shade of a plant could be seen.
Lighting.Brightness = 3.2
Lighting.OutdoorAmbient = Color3.fromRGB(84, 98, 124)
-- Light off the ground, for what faces down.
Lighting.Ambient = Color3.fromRGB(42, 46, 40)
-- What the maps of the sun are too coarse for: the foot of a blade, a leaf over a leaf.
Lighting.ContactShadowLength = 0.5
Lighting.MicroShadows = 1

local mist = Instance.new("FogEffect")
mist.Name = "Morning Mist"
mist.Enabled = true
mist.Color = Color3.fromRGB(176, 194, 204)
mist.Start = 40
mist.End = 340
mist.Parent = Lighting

local sky = Instance.new("SkyboxCompute")
sky.Name = "Forest Sky"
sky.Shader = Enum.SkyboxComputeShader.Gradient
sky.SunSize = 0.04
sky.Parent = Lighting

local air = Instance.new("AtmosphereProcedural")
air.Name = "Forest Air"
air.Density = 0.2
air.Haze = 0.7
air.Samples = 12
air.Parent = Lighting

-- --- the ridge ---------------------------------------------------------------

local GLADE = Vector3.new(0, 0, 42)

local function Height(x: number, z: number): number
	local ridge = 34 * math.exp(-((z + 74 + 14 * math.sin(x * 0.02)) ^ 2) / 2600)
	local rolling = 5 * math.noise(x * 0.018, 7.5, z * 0.018) + 1.2 * math.noise(x * 0.07, 1.5, z * 0.07)
	return ridge + rolling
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
mesh.Name = "RidgeMesh"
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
ground.Name = "Ridge"
ground.Anchored = true
ground.Size = Vector3.new(SIDE, high - low, SIDE)
ground.Position = Vector3.new(0, (low + high) / 2, 0)
ground.MeshId = mesh.ContentId
-- People stand on the slope and not on the box round it.
ground.CollisionShape = Enum.ShapeKind.Mesh
ground.CollisionGeometry = mesh.ContentId
ground.Parent = workspace

local floor = Instance.new("Material")
floor.MaterialId = MATERIAL
floor.Parent = ground

-- --- the paint ---------------------------------------------------------------

masks:SetMaskColor(MASK, Color3.fromRGB(60, 150, 70))
masks:Fill(ground, MASK, 1)
masks:Erase(ground, Vector3.new(GLADE.X, Height(GLADE.X, GLADE.Z), GLADE.Z), 13, 0.92, MASK, { Hardness = 0.6 })

local track: { Vector3 } = {}
for step = 0, 60 do
	local z = GLADE.Z + (SIDE / 2 - GLADE.Z) * step / 60
	local x = GLADE.X + 5 * math.sin((z - GLADE.Z) * 0.09)
	table.insert(track, Vector3.new(x, Height(x, z), z))
end
masks:PaintStroke(ground, track, 2.4, 1, MASK, { Erase = true, Hardness = 0.5 })

-- --- what grows --------------------------------------------------------------

local species: { string } = {}
local seen: { [string]: boolean } = {}
local biomes = vegetation:GetBiomes()
for _, biome in { "Temperate Forest", "Boreal Forest" } do
	for _, name in biomes[biome] do
		if not seen[name] then
			seen[name] = true
			table.insert(species, name)
		end
	end
end

local layer = Instance.new("VegetationLayer")
layer.Name = "Forest"
layer.Mask = MASK
layer.Species = table.concat(species, ", ")
layer.Seed = 5
layer.Temperature = 12
layer.TemperatureVariation = 3
layer.LapseRate = 24
layer.Moisture = 0.6
layer.ClimateScale = 160
layer.ViewDistance = 260
layer.GroundDistance = 48
-- How much a crown shades its own leaves and what grows under it.
layer.CrownShade = 0.45
layer.Parent = workspace

local EARTH = Color3.fromRGB(78, 62, 46)
-- The ground has a picture of its own, so a vertex says only which way its colour leans: as
-- bright as the brightest of the three, and part of the way to that hue.
local function Tint(color: Color3): Color3
	local most = math.max(color.R, color.G, color.B, 0.01)
	return Color3.new(1, 1, 1):Lerp(Color3.new(color.R / most, color.G / most, color.B / most), LEAN)
end
local weights = masks:SamplePoints(ground, MASK, places, UP)
for index, id in ids do
	local place = places[index]
	local grown = vegetation:GetGroundColor(layer, place, NormalAt(place.X, place.Z)):Lerp(EARTH, 0.55)
	mesh:SetVertexColor(id, Tint(EARTH:Lerp(grown, buffer.readf32(weights, (index - 1) * 4))))
end

-- Fells the tree a player clicked. The player sends the line of sight, and what it
-- meets is decided here.
local fell = Instance.new("RemoteEvent")
fell.Name = "FellTree"
fell.Parent = game:GetService("ReplicatedStorage")
fell.OnServerEvent:Connect(function(sender: Player?, origin: any, direction: any)
	if typeof(origin) ~= "Vector3" or typeof(direction) ~= "Vector3" or direction.Magnitude < 0.001 then
		return
	end
	-- The line starts at the camera, behind the player's own body.
	local through = RaycastParams.new()
	through.FilterDescendantsInstances = if sender ~= nil and sender.Character ~= nil then { sender.Character } else {}
	local hit = workspace:Raycast(origin, direction.Unit * 120, through)
	if hit == nil then
		return
	end
	for _, tree in vegetation:Harvest(hit.Position, 3, layer, { Ground = false, MaxPlants = 1 }) do
		print(string.format("felled a %s, %.1f m tall", tree.Species, tree.Height))
	end
end)

vegetation.LayerGrown:Connect(function(event)
	if event.Layer ~= (layer :: Instance) then
		return
	end
	local stats = vegetation:GetStats(layer)
	print(
		string.format(
			"forest: %d trees and shrubs from %d individuals, %d trunks, %d ground plants, %.1f MB",
			stats.Trees,
			stats.Individuals,
			stats.Trunks,
			stats.GroundPlants,
			(stats.MeshBytes + stats.PlantBytes) / 1048576
		)
	)
end)

-- The view before there is a character to follow.
local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
local shot = starterPlayerScripts and starterPlayerScripts:FindFirstChild("DemoCamera")
if shot then
	shot:SetAttribute("Name", "MixedForest Camera")
	shot:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(3, Height(3, 53) + 2.2, 53), Vector3.new(-3, 9, 0)))
	shot:SetAttribute("FieldOfView", 58)
end

-- --- the player --------------------------------------------------------------

local start = Instance.new("SpawnLocation")
start.Name = "Glade"
start.Anchored = true
start.CanCollide = false
start.Transparency = 1
start.Size = Vector3.new(4, 0.2, 4)
start.CFrame = CFrame.new(0, Height(0, 46) + 0.1, 46)
start.Parent = workspace

-- The player's camera hangs behind them, so nothing as tall as they are grows there.
for behind = 0, 14, 3.5 do
	local over = Vector3.new(0, Height(0, 46 + behind), 46 + behind)
	for _, plant in vegetation:GetPlantsNear(over, 5, layer, { Ground = false }) do
		if plant.Height > 1 then
			vegetation:Clear(plant.Position, 0.3, layer)
		end
	end
end

-- A client on its own has no server to give its player somebody to walk. The slope is
-- solid once its mesh has been read, a tick after it was made.
local alone = game:GetService("Players").LocalPlayer :: Player?
if game:GetService("RunService"):IsServer() and alone ~= nil then
	task.delay(0.5, function()
		if alone.Character == nil then
			alone:LoadCharacter()
		end
	end)
end
