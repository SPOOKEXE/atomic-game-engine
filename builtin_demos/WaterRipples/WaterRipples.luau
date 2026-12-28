--!strict
-- What the wind does to small ripples: four basins side by side under a low sun,
-- alike but for the wind over each.
--
--   still   no wind. The water is a mirror of the posts and the sky
--   breeze  5 m/s. Gusts run over it as darker patches, and the sun breaks up
--   gale    14 m/s. Rough all over, the sun a wide path
--   river   no wind, but a current, whose ripples it carries along
--
-- Run with `client --script examples/WaterRipples/WaterRipples.luau`. `VIEW` picks the
-- camera: "all", or a basin's name for a close look along its water.

local VIEW = "all"

local Lighting = game:GetService("Lighting")

-- At the equator the afternoon sun stands over +X, along the basins.
Lighting.GeographicLatitude = 0
Lighting.ClockTime = 16.6
Lighting.Brightness = 2.4
Lighting.Ambient = Color3.fromRGB(52, 56, 66)
Lighting.OutdoorAmbient = Color3.fromRGB(116, 124, 140)

local sky = Instance.new("SkyboxCompute")
sky.Name = "Evening Sky"
sky.Seed = 4
sky.Parent = Lighting
local atmosphere = Instance.new("AtmosphereProcedural")
atmosphere.Name = "Evening Air"
atmosphere.Shader = Enum.AtmosphereProceduralShader.Earth
atmosphere.Color = Color3.fromRGB(156, 170, 196)
atmosphere.Decay = Color3.fromRGB(110, 100, 112)
atmosphere.Samples = 16
atmosphere.Parent = Lighting

local WIDTH, LENGTH, GAP = 40, 220, 4

-- Metres a second over the basin, and the current in it, both along its length.
type Basin = { Name: string, Wind: number, Current: number }
local BASINS: { Basin } = {
	{ Name = "still", Wind = 0, Current = 0 },
	{ Name = "breeze", Wind = 5, Current = 0 },
	{ Name = "gale", Wind = 14, Current = 0 },
	{ Name = "river", Wind = 0, Current = 1.6 },
}

local function MiddleOf(index: number): number
	return (index - (#BASINS + 1) / 2) * (WIDTH + GAP)
end

-- The sun stands over the far end, so its path runs down each basin to the camera.
local AWAY = Vector3.new(1, 0, 0)
local SIDE = Vector3.new(-AWAY.Z, 0, AWAY.X)
local function At(across: number, along: number, height: number): Vector3
	return SIDE * across + AWAY * along + Vector3.new(0, height, 0)
end
local TURN = CFrame.lookAt(Vector3.zero, AWAY)

local views: { [string]: CFrame } = {
	all = CFrame.lookAt(At(0, -LENGTH / 2 - 58, 26), At(0, 10, 0)),
}
for index, basin in BASINS do
	local middle = MiddleOf(index)
	views[basin.Name] = CFrame.lookAt(At(middle, -LENGTH / 2 + 3, 1.7), At(middle, 0, -6))
end

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "RipplesCamera")
eye:SetAttribute("FieldOfView", 55)
eye:SetAttribute("CFrame", views[VIEW] or views.all)

local function Block(name: string, size: Vector3, at: Vector3, colour: Color3)
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.CFrame = TURN + at
	part.Color = colour
	part.Parent = workspace
end

local STONE = Color3.fromRGB(122, 116, 106)
Block("Bed", Vector3.new(#BASINS * (WIDTH + GAP) + 60, 1, LENGTH + 60), Vector3.new(0, -4.5, 0), Color3.fromRGB(96, 90, 72))
for index = 1, #BASINS + 1 do
	Block("Quay", Vector3.new(GAP, 5, LENGTH + 2 * GAP), At(MiddleOf(index) - (WIDTH + GAP) / 2, 0, -1.7), STONE)
end
for _, along in { -1, 1 } do
	Block(
		"End",
		Vector3.new(#BASINS * (WIDTH + GAP) + GAP, 5, GAP),
		At(0, along * (LENGTH + GAP) / 2, -1.7),
		STONE
	)
end

for index, basin in BASINS do
	local middle = MiddleOf(index)
	local water = Instance.new("WaterBody")
	water.Name = basin.Name
	water.Shape = Enum.WaterShape.Rectangle
	water.CFrame = TURN + At(middle, 0, 0)
	water.Size = Vector3.new(WIDTH, 4, LENGTH)
	-- Only a wind sea has a wind of its own. A pool has no room for waves of 80 m
	-- and longer, so all there is to see is the ripples.
	water.WaveModel = Enum.WaterWaveModel.WindSea
	water.WaveLength = 2000
	water.Fetch = 0.01
	water.WindSpeed = basin.Wind
	water.WaveDirection = math.deg(math.atan2(AWAY.Z, AWAY.X))
	water.Flow = AWAY * -basin.Current
	water.Parent = workspace
	for step = 1, 6 do
		Block(
			"Post",
			Vector3.new(0.5, 6, 0.5),
			At(middle + (if step % 2 == 0 then 9 else -9), step * 26 - LENGTH / 2, -1),
			Color3.fromRGB(196, 96, 48)
		)
	end
end
