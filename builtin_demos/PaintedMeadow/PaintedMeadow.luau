--!strict
-- A hill meadow painted by hand: one red mask says where plants may grow, and the
-- climate of each spot says which.
--
-- `Workspace.PaintedMeadow` is the hill. The script paints the mask `Vegetation`
-- on it in wide strokes, erases a winding path and an outcrop, and puts one
-- `VegetationLayer` over it. The far side of the hill stays unpainted and bare.
-- Nothing says "flowers here": the hill is warm and dry on its sunny
-- side and cool and damp in the dip behind it, so grass turns from straw to
-- green to moss on the way across, and flowers gather in patches between.
--
-- Try it while it runs:
--
--   * Click the ground to paint, or hold Shift and click to erase. Only the ground
--     under the brush grows again.
--   * Walk through it, or watch who does: grass and flowers bend away and rise
--     again behind. `BendStrength` on `Workspace.Meadow` says how far.
--   * Set `ShowMask` on the hill to see the paint in red.
--   * Change `Temperature`, `Season` or `Density` on `Workspace.Meadow`.
--
-- Run it: `client --script PaintedMeadow.luau`

local masks = game:GetService("MaskService")
local vegetation = game:GetService("VegetationService")
local Lighting = game:GetService("Lighting")

local MASK = "Vegetation"
local SIDE = 120
local CELLS = 120
local UP = Vector3.new(0, 1, 0)
-- Grass and a little bare soil from above, and the metres one tile of it covers.
local MATERIAL = "demoassets/shared/image/ground/meadow.amat"
local TILE = 3.4
local LEAN = 0.4

Lighting.ClockTime = 15.5
Lighting.GeographicLatitude = 48
-- The sun stands well over the light of the sky, or no shade of a plant could be seen.
Lighting.Brightness = 3.6
Lighting.OutdoorAmbient = Color3.fromRGB(84, 98, 124)
-- Light off the ground, for what faces down.
Lighting.Ambient = Color3.fromRGB(42, 46, 40)
-- What the maps of the sun are too coarse for: the foot of a blade, a leaf over a leaf.
Lighting.ContactShadowLength = 0.5
Lighting.MicroShadows = 1

local haze = Instance.new("FogEffect")
haze.Name = "Meadow Haze"
haze.Enabled = true
haze.Color = Color3.fromRGB(186, 204, 222)
haze.Start = 60
haze.End = 420
haze.Parent = Lighting

local sky = Instance.new("SkyboxCompute")
sky.Name = "Meadow Sky"
sky.Shader = Enum.SkyboxComputeShader.Gradient
sky.SunSize = 0.04
sky.Parent = Lighting

local air = Instance.new("AtmosphereProcedural")
air.Name = "Meadow Air"
air.Density = 0.2
air.Haze = 0.7
air.Samples = 12
air.Parent = Lighting

-- --- the hill ----------------------------------------------------------------

local function Height(x: number, z: number): number
	local crown = 15 * math.exp(-((x + 8) ^ 2 + (z + 12) ^ 2) / 1100)
	local shoulder = 6 * math.exp(-((x - 34) ^ 2 + (z + 30) ^ 2) / 500)
	local dip = -3.5 * math.exp(-((x - 26) ^ 2 + (z - 18) ^ 2) / 260)
	return crown + shoulder + dip + 0.7 * math.noise(x * 0.06, 3.5, z * 0.06)
end

local function NormalAt(x: number, z: number): Vector3
	local reach = 0.2
	return Vector3.new(
		Height(x - reach, z) - Height(x + reach, z),
		2 * reach,
		Height(x, z - reach) - Height(x, z + reach)
	).Unit
end

local mesh = Instance.new("EditableMesh")
mesh.Name = "HillMesh"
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
	end
end
for _, place in places do
	table.insert(ids, mesh:AddVertex(place, NormalAt(place.X, place.Z), Vector2.new(place.X / TILE, place.Z / TILE)))
end
for row = 0, CELLS - 1 do
	for column = 1, CELLS do
		local at = row * (CELLS + 1) + column
		local below = at + CELLS + 1
		mesh:AddTriangle(ids[at], ids[below], ids[at + 1])
		mesh:AddTriangle(ids[at + 1], ids[below], ids[below + 1])
	end
end

-- The mesh is fitted to the part's size with its middle on the part, drawn and
-- solid alike, so a part of the mesh's own size in the middle of it leaves every
-- vertex where it was made.
local hill = Instance.new("MeshPart")
hill.Name = "PaintedMeadow"
hill.Anchored = true
hill.Size = Vector3.new(SIDE, high - low, SIDE)
hill.Position = Vector3.new(0, (low + high) / 2, 0)
hill.MeshId = mesh.ContentId
-- People and the brush meet the slope and not the box round it.
hill.CollisionShape = Enum.ShapeKind.Mesh
hill.CollisionGeometry = mesh.ContentId
hill.Parent = workspace

local floor = Instance.new("Material")
floor.MaterialId = MATERIAL
floor.Parent = hill

-- --- the paint ---------------------------------------------------------------

masks:SetMaskColor(MASK, Color3.new(1, 0, 0))

-- Overlapping strokes along the hill, as a person would lay them, with an edge
-- that wanders because each stroke ends somewhere else.
for lane = 0, 11 do
	local x = -SIDE / 2 + lane * 7
	local stroke: { Vector3 } = {}
	local reach = 0.5 - 0.04 * (1 + math.sin(lane * 1.9))
	for step = 0, 40 do
		local z = SIDE * reach * (1 - step / 20)
		local sway = x + 1.6 * math.sin(z * 0.11 + lane)
		table.insert(stroke, Vector3.new(sway, Height(sway, z), z))
	end
	masks:PaintStroke(hill, stroke, 5.5, 1, MASK, { Hardness = 0.7 })
end

local path: { Vector3 } = {}
for step = 0, 90 do
	local z = SIDE * (0.5 - step / 90)
	local x = 11 * math.sin(z * 0.075) + 15 + 5 * math.sin(z * 0.19)
	table.insert(path, Vector3.new(x, Height(x, z), z))
end
masks:PaintStroke(hill, path, 1.7, 1, MASK, { Erase = true, Hardness = 0.55 })
masks:Erase(hill, Vector3.new(-12, Height(-12, 14), 14), 4, 1, MASK, { Hardness = 0.5 })

-- --- what grows --------------------------------------------------------------

local layer = Instance.new("VegetationLayer")
layer.Name = "Meadow"
layer.Mask = MASK
layer.Biome = "Meadow"
layer.Seed = 11
layer.Temperature = 15
layer.TemperatureVariation = 9
layer.Moisture = 0.56
layer.MoistureVariation = 0.32
layer.ClimateScale = 70
layer.ViewDistance = 150
layer.GroundDistance = 72
-- How much a crown shades its own leaves and what grows under it.
layer.CrownShade = 0.45
layer.Parent = workspace

-- The ground takes the colour its plants have, and earth where nobody painted.
local EARTH = Color3.fromRGB(104, 84, 62)
local RED = masks:GetMaskColor(MASK)

-- The ground has a picture of its own, so a vertex says only which way its colour leans: as
-- bright as the brightest of the three, and part of the way to that hue.
local function Tint(color: Color3): Color3
	local most = math.max(color.R, color.G, color.B, 0.01)
	return Color3.new(1, 1, 1):Lerp(Color3.new(color.R / most, color.G / most, color.B / most), LEAN)
end

local function Colour()
	local weights = masks:SamplePoints(hill, MASK, places, UP)
	local shown = hill:GetAttribute("ShowMask") == true
	for index, id in ids do
		local place = places[index]
		local weight = buffer.readf32(weights, (index - 1) * 4)
		local grown = vegetation:GetGroundColor(layer, place, NormalAt(place.X, place.Z)):Lerp(EARTH, 0.35)
		mesh:SetVertexColor(id, if shown then EARTH:Lerp(RED, weight) else Tint(EARTH:Lerp(grown, weight)))
	end
end
hill:SetAttribute("ShowMask", false)
hill:GetAttributeChangedSignal("ShowMask"):Connect(Colour)
Colour()

for index = 1, 5 do
	local rock = Instance.new("Part")
	rock.Name = "Rock"
	rock.Shape = Enum.PartType.Ball
	rock.Anchored = true
	local turn, size = index * 2.4, 1.1 + (index % 3) * 0.7
	local x, z = -12 + math.cos(turn) * index * 0.5, 14 + math.sin(turn) * index * 0.5
	rock.Size = UP * size * 0.8 + Vector3.new(size * 1.3, 0, size)
	rock.CFrame = CFrame.new(x, Height(x, z) + size * 0.15, z) * CFrame.Angles(index, turn, index * 0.7)
	rock.Color = Color3.fromRGB(126, 122, 116)
	rock.Parent = workspace
end

-- Somebody out for a walk, in a ring over the near slope.
local RING = Vector3.new(8, 0, 26)
local REACH = 7
-- The slope is solid once its mesh has been read, a tick after it was made.
task.delay(0.5, function()
	local start = RING + Vector3.new(REACH, 0, 0)
	local walker = game:GetService("CharacterService"):CreateCharacter({
		Name = "Walker",
		CFrame = CFrame.new(start + UP * (Height(start.X, start.Z) + 0.3)),
	})
	local humanoid = walker and walker:FindFirstChildOfClass("Humanoid") :: Humanoid?
	local root = humanoid and humanoid.RootPart :: BasePart?
	if humanoid == nil or root == nil then
		return
	end
	humanoid.WalkSpeed = 4
	game:GetService("RunService").Heartbeat:Connect(function()
		local out = root.Position - RING
		local radius = Vector3.new(out.X, 0, out.Z)
		local along = radius.Unit:Cross(UP)
		humanoid:Move((along + radius.Unit * (REACH - radius.Magnitude) * 0.5).Unit)
	end)
end)

-- Paints where a player clicked. The click is read in
-- PaintedMeadow.client.luau, which sends the line of sight.
local brush = Instance.new("RemoteEvent")
brush.Name = "PaintMeadow"
brush.Parent = game:GetService("ReplicatedStorage")
brush.OnServerEvent:Connect(function(sender: Player?, origin: any, direction: any, erase: any)
	if typeof(origin) ~= "Vector3" or typeof(direction) ~= "Vector3" or direction.Magnitude < 0.001 then
		return
	end
	-- The line starts at the camera, behind the player's own body.
	local through = RaycastParams.new()
	through.FilterDescendantsInstances = if sender ~= nil and sender.Character ~= nil then { sender.Character } else {}
	local hit = workspace:Raycast(origin, direction.Unit * 200, through)
	if hit == nil or hit.Instance ~= (hill :: Instance) then
		return
	end
	masks:Paint(hill, hit.Position, 4, 1, MASK, { Erase = erase == true, Hardness = 0.6 })
	Colour()
end)

vegetation.LayerGrown:Connect(function(event)
	if event.Layer ~= (layer :: Instance) then
		return
	end
	local stats = vegetation:GetStats(layer)
	print(
		string.format(
			"meadow: %d ground plants, %d triangles, %.1f MB",
			stats.GroundPlants,
			stats.Triangles,
			(stats.MeshBytes + stats.PlantBytes) / 1048576
		)
	)
end)

-- The view before there is a character to follow.
local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
local shot = starterPlayerScripts and starterPlayerScripts:FindFirstChild("DemoCamera")
if shot then
	shot:SetAttribute("Name", "PaintedMeadow Camera")
	shot:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(26, 7.5, 47), Vector3.new(-4, 9, -10)))
	shot:SetAttribute("FieldOfView", 58)
end

-- --- the player --------------------------------------------------------------

local pad = Instance.new("SpawnLocation")
pad.Name = "MeadowEdge"
pad.Anchored = true
pad.CanCollide = false
pad.Transparency = 1
pad.Size = Vector3.new(4, 0.2, 4)
pad.CFrame = CFrame.new(20, Height(20, 38) + 0.1, 38)
pad.Parent = workspace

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
