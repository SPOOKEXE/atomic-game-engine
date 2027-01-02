--!strict
-- Water that needs no lake to be in.
--
--   block  a `WaterVolume`: a cube of water on posts, with crates that float in it and a stone
--          that went down. A wall runs through it, and a mound of ground reaches into it
--   ball   water painted into the air with `Terrain:FillWaterBall`, and a bite taken out of it
--   pool   a hole dug in the ground and painted full, with a rock left standing in it
--
-- A crate drops on the block and into the pool every few seconds. The client script has the views.

-- The view it opens with, by its name in the client script.
local VIEW = (script:GetAttribute("View") or "All") :: string

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")
local StarterPlayer = game:GetService("StarterPlayer")

Lighting.ClockTime = 14.5
Lighting.Brightness = 2.4
Lighting.Ambient = Color3.fromRGB(58, 62, 70)
Lighting.OutdoorAmbient = Color3.fromRGB(110, 122, 138)
local sky = Instance.new("SkyboxCompute")
sky.Seed = 4
sky.Parent = Lighting
local air = Instance.new("AtmosphereProcedural")
air.Shader = Enum.AtmosphereProceduralShader.Earth
air.Color = Color3.fromRGB(160, 182, 210)
air.Decay = Color3.fromRGB(96, 112, 138)
air.Samples = 16
air.Parent = Lighting

local holder = StarterPlayer:FindFirstChild("StarterPlayerScripts")
local shot = holder and holder:FindFirstChild("DemoCamera")
if shot then
	(script :: any).DemoViews.Parent = shot
	shot:SetAttribute("Name", "Water Shapes Camera")
	shot:SetAttribute("View", VIEW)
	shot:SetAttribute("FieldOfView", 60)
end

-- --- the ground --------------------------------------------------------------

local ground = workspace.Terrain
ground.Generator = "Flat"
ground.Smooth = true
ground.Horizon = 1500
ground.Enabled = true
local function Layer(index: number, name: string, material: string, tile: number, color: Color3)
	local layer = Instance.new("TerrainLayer")
	layer.Name = name
	layer.Index = index
	layer.MaterialId = `demoassets/shared/image/ground/{material}.amat`
	layer.TileSize = tile
	layer.Color = color
	layer.Parent = ground
end
Layer(0, "Sand", "sand", 2.6, Color3.new(1, 1, 1))

local BLOCK = Vector3.new(-14, 3.4, 0)
local BLOCK_SIZE = Vector3.new(11, 5, 8)
local BALL = Vector3.new(2, 7, -4)
local POOL = Vector3.new(17, 0, 1)

-- The mound under the block goes through its bottom: the net of light lies on what is in the water.
assert(ground:FillBall(Vector3.new(-17, -1.6, -1), 4), "the mound was refused")
assert(ground:DigBall(POOL + Vector3.new(0, 2, 0), 7), "the pool was refused")
assert(ground:DigBall(POOL + Vector3.new(4, 1.4, -3), 5), "the pool was refused")
assert(ground:FillBall(POOL + Vector3.new(2, -4, -2), 3.2), "the rock was refused")

-- --- the water ---------------------------------------------------------------

local block = Instance.new("WaterVolume")
block.Name = "Block"
block.Position = BLOCK
block.Size = BLOCK_SIZE
block.Turbidity = 0.04
block.Parent = workspace

-- Up to half a metre under the rim. The ground cuts the shore.
assert(ground:FillWaterBlock(POOL + Vector3.new(1, -3.5, -1), Vector3.new(20, 6, 18)), "the pool stayed dry")
assert(ground:FillWaterBall(BALL, 3.6), "no ball of water")
assert(ground:DrainBall(BALL + Vector3.new(2.6, 2.4, 1.6), 1.8), "no bite")

-- --- what stands and floats in it ----------------------------------------------

local WOOD = Color3.fromRGB(150, 104, 60)
local STONE = Color3.fromRGB(120, 118, 114)

local function Make(name: string, size: Vector3, at: CFrame, colour: Color3, density: number?): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.CFrame = at
	part.Color = colour
	part.Anchored = density == nil
	if density ~= nil then
		part.CustomPhysicalProperties = true
		part.Density = density
	end
	part.Parent = workspace
	return part
end

for _, corner in { Vector3.new(-1, 0, -1), Vector3.new(1, 0, -1), Vector3.new(-1, 0, 1), Vector3.new(1, 0, 1) } do
	local foot = BLOCK + corner * (BLOCK_SIZE / 2 - Vector3.new(0.3, 0, 0.3))
	local top = BLOCK.Y - BLOCK_SIZE.Y / 2
	Make("Foot", Vector3.new(0.4, top, 0.4), CFrame.new(foot.X, top / 2, foot.Z), STONE)
end
Make("Wall", Vector3.new(0.4, 7, 5), CFrame.new(BLOCK + Vector3.new(3, 0.1, -4)), Color3.fromRGB(196, 72, 50))
for index = 1, 5 do
	local at = BLOCK + Vector3.new(-4 + index * 1.4, 3 + index * 0.5, (index % 3) - 1)
	Make(`Crate{index}`, Vector3.one * (0.6 + index * 0.08), CFrame.new(at) * CFrame.Angles(0.4, index, 0.2), WOOD, 350 + index * 40)
end
for index = 1, 3 do
	local at = POOL + Vector3.new(index * 1.6 - 3, 1.5, 2)
	Make(`Raft{index}`, Vector3.new(1.4, 0.35, 0.8), CFrame.new(at) * CFrame.Angles(0, index * 0.8, 0), WOOD, 420)
end
Make("Pillar", Vector3.new(0.7, 16, 0.7), CFrame.new(BALL + Vector3.new(0, -2, 0)), STONE)

-- --- the clock ---------------------------------------------------------------

local SECONDS = 6
local MOST = 8
local clock, nextAt = 0, 2
local dropped: { Part } = {}
RunService.Heartbeat:Connect(function(step: number)
	clock += step
	if clock < nextAt then return end
	nextAt = clock + SECONDS
	if #dropped >= MOST then
		(table.remove(dropped, 1) :: Part):Destroy()
	end
	local overBlock = #dropped % 2 == 0
	local at = (if overBlock then BLOCK + Vector3.new(-1, 6, 1) else POOL + Vector3.new(0, 6, 1))
	local stone = #dropped % 4 == 2
	table.insert(dropped, Make(
		if stone then "Stone" else "Dropped",
		Vector3.one * 0.8,
		CFrame.new(at) * CFrame.Angles(0.5, clock, 0.3),
		if stone then STONE else WOOD,
		if stone then 2500 else 420
	))
end)
