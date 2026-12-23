--!strict
-- A lamp yard at night, lit so that one shared subgraph has something to show.
--
-- `RenderGraphStation.pipeline` is a set: a frame named `main`, and the subgraph
-- `station.halo` that it uses twice. `near-halo` is small and tight round each lamp.
-- `far-halo` is wide, and its hue is turned, so every lamp also throws a faint ring of
-- another colour. Both are the same six passes with other parameters: open the set in
-- Studio, change `station.halo`, and both change together.
--
-- The frame is made of named layers. The halos say `at "post" start`, so they get the
-- finished world and hand it on to the image passes without a wire of their own.
--
-- Run it:
--
--     client --script RenderGraphStation.luau --render-pipeline RenderGraphStation.pipeline

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

Lighting.ClockTime = 22
Lighting.Brightness = 0.6
Lighting.Ambient = Color3.fromRGB(16, 18, 26)
Lighting.OutdoorAmbient = Color3.fromRGB(20, 24, 36)

local function block(name: string, size: Vector3, position: Vector3, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.Position = position
	part.Color = colour
	part.Anchored = true
	part.Parent = workspace
	return part
end

local STONE = Color3.fromRGB(92, 94, 102)
local IRON = Color3.fromRGB(38, 40, 46)

block("Yard", Vector3.new(60, 1, 48), Vector3.new(0, -0.5, 0), Color3.fromRGB(58, 60, 68))
block("BackWall", Vector3.new(60, 12, 1), Vector3.new(0, 6, -18), STONE)
for index = -2, 2 do
	block(`Pier{index}`, Vector3.new(1.6, 13, 1.8), Vector3.new(index * 12, 6.5, -17.4), Color3.fromRGB(74, 76, 84))
end

-- Five lamps, each its own colour, so the turned hue of the far halo reads.
local COLOURS = {
	Color3.fromRGB(255, 92, 60),
	Color3.fromRGB(255, 176, 70),
	Color3.fromRGB(110, 255, 140),
	Color3.fromRGB(80, 170, 255),
	Color3.fromRGB(190, 110, 255),
}
local lamps: { Part } = {}
for index, colour in COLOURS do
	local x = (index - 3) * 7
	local z = -6 + math.abs(index - 3) * 2.4
	block(`Post{index}`, Vector3.new(0.4, 4.4, 0.4), Vector3.new(x, 2.2, z), IRON)
	block(`Foot{index}`, Vector3.new(1.6, 0.4, 1.6), Vector3.new(x, 0.2, z), IRON)
	local lamp = block(`Lamp{index}`, Vector3.new(1.3, 1.3, 1.3), Vector3.new(x, 5, z), colour)
	lamp.Shape = Enum.PartType.Ball
	lamp.CastShadow = false
	lamp.EmissiveTint = colour
	lamp.EmissiveStrength = 3
	local light = Instance.new("PointLight")
	light.Color = colour
	light.Range = 16
	light.Brightness = 3
	light.Parent = lamp
	table.insert(lamps, lamp)
end

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "StarterPlayerScripts is missing")
local demoCamera = starterPlayerScripts:FindFirstChild("DemoCamera")
assert(demoCamera ~= nil, "DemoCamera is missing")
demoCamera:SetAttribute("Name", "RenderGraphStationCamera")
demoCamera:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, 7, 20), Vector3.new(0, 4, -6)))
demoCamera:SetAttribute("FarPlaneZ", 400)
demoCamera:SetAttribute("FieldOfView", 58)

-- The lamps breathe one after another, so the halos grow and fade with them.
local elapsed = 0
RunService.Heartbeat:Connect(function(deltaTime: number)
	elapsed += math.clamp(deltaTime, 0, 0.1)
	for index, lamp in lamps do
		lamp.EmissiveStrength = 3 + math.sin(elapsed * 1.2 + index * 1.1)
	end
end)
