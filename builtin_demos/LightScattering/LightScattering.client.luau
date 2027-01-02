--!strict
-- The views of LightScattering.luau, and the keys that compare: X turns all scattering off and
-- on, N changes between evening and aurora, L the light on the bed of the sea. The world is the
-- server's, so it hears of them.
-- What is wet is a picture of this machine's own, so the slabs are splashed and wiped from here.
local DemoViews = require((script :: any).DemoViews)

local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

-- The height of an eye is over the ground or the sea, that of an aim over the sea.
local VIEWS = {
	{ Name = "Beach", Eye = Vector3.new(-3, 1.1, -4), Aim = Vector3.new(12, 2.6, 1) },
	{ Name = "Samples", Eye = Vector3.new(-13.5, 1.9, -24), Aim = Vector3.new(-6, 2.6, -24) },
	{ Name = "Clouds", Eye = Vector3.new(-10, 1.7, 4), Aim = Vector3.new(40, 21, -4) },
	{ Name = "Lamps", Eye = Vector3.new(-26, 3, 31), Aim = Vector3.new(-3, 5.4, 31) },
	{ Name = "Grains", Eye = Vector3.new(4, 0.45, -8), Aim = Vector3.new(6, 0.5, -7.6) },
	{ Name = "Wash", Eye = Vector3.new(6, 1.7, -4), Aim = Vector3.new(16, -0.2, 1) },
	{ Name = "Slabs", Eye = Vector3.new(-9.8, 3.5, 7.4), Aim = Vector3.new(-6, 1.9, 8) },
	{ Name = "Shallows", Eye = Vector3.new(20, 3.4, -4), Aim = Vector3.new(26, -1.6, -1) },
	{ Name = "Under", Eye = Vector3.new(36, -1.2, -4), Aim = Vector3.new(29, -2.2, 0) },
	{ Name = "Tank", Key = Enum.KeyCode.T, Eye = Vector3.new(-11.6, 2.1, -42), Aim = Vector3.new(-6, 1.5, -40) },
	{ Name = "Mouth", Key = Enum.KeyCode.M, Eye = Vector3.new(37, -1.3, -14.6), Aim = Vector3.new(41, -1.6, -14) },
}
local FLIGHT = {
	Vector3.new(-10, 3, -50),
	Vector3.new(-14, 2.4, -34),
	Vector3.new(-12, 2, -16),
	Vector3.new(-6, 1.4, 0),
	Vector3.new(-12, 2.4, 14),
	Vector3.new(-18, 3.4, 30),
	Vector3.new(-16, 4, 50),
}
DemoViews.Show(script, VIEWS, FLIGHT, 4)

local compare = ReplicatedStorage:WaitForChild("LightScatteringCompare", 30) :: RemoteEvent
local KEYS = { Enum.KeyCode.X, Enum.KeyCode.N, Enum.KeyCode.L }
UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if not processed and table.find(KEYS, input.KeyCode) ~= nil then
		compare:FireServer(input.KeyCode.Name)
	end
end)

-- Seconds from one splash of water to the next, when a cloth goes over it, and how often fresh
-- oil comes to the slab that stays fresh. The old one gets its oil once.
local WATER_EVERY, WIPE_AFTER, OIL_EVERY = 40, 6, 6
local samples = workspace:WaitForChild("Samples", 30) :: Folder
local slabs: { [string]: { Fluid: SurfaceWetness, Top: CFrame } } = {}
for _, name in { "Water", "Fresh Oil", "Old Oil" } do
	local slab = samples:WaitForChild(name, 30) :: MeshPart
	slabs[name] = { Fluid = slab:WaitForChild("Fluid", 30) :: SurfaceWetness, Top = slab.CFrame }
end
local function Pour(name: string)
	local slab = slabs[name]
	-- Three puddles that run into each other.
	for puddle = -1, 1 do
		slab.Fluid:Splash(slab.Top:PointToWorldSpace(Vector3.new((puddle % 2) * 0.3, 0, puddle * 0.45)), 0.75)
	end
end

Pour("Old Oil")
local began, splashed, oiled = os.clock(), -1, -1
RunService.Heartbeat:Connect(function()
	local seconds = os.clock() - began
	local splash, oil = seconds // WATER_EVERY, seconds // OIL_EVERY
	if splash ~= splashed then
		splashed = splash
		Pour("Water")
	end
	if oil ~= oiled then
		oiled = oil
		Pour("Fresh Oil")
	end
	-- The cloth goes straight over the slab in a second.
	local along = seconds % WATER_EVERY - WIPE_AFTER
	if along >= 0 and along <= 1 then
		local water = slabs.Water
		water.Fluid:Wipe(water.Top:PointToWorldSpace(Vector3.new(along * 2 - 1, 0, 0.35)), 0.3)
	end
end)
