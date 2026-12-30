--!strict
-- A house lit by the sun through one window and one door, and by a glowing panel in the back room.
--
-- What light the walls hand on is baked into a box of light probes: the red wall tints the floor
-- beside it, the green one the back room, and the living room gets darker away from the day. The
-- ball that rolls in from the garden is lit by the same probes as the walls it passes.
--
-- The picture `assets/light/house.atex` was baked in Studio from what this script builds. Whoever
-- moves a wall bakes it again: run the script in an edited world, press `Bake light` on `Probes`.
-- The client script has the views, the ball and the panel that puts baked and traced light side by side.

-- The view it opens with, by its name in the client script.
local VIEW = (script:GetAttribute("View") or "Room") :: string

local Lighting = game:GetService("Lighting")
local StarterPlayer = game:GetService("StarterPlayer")

Lighting.ClockTime = 10
Lighting.GeographicLatitude = 52
Lighting.Brightness = 3.5
Lighting.Ambient = Color3.fromRGB(70, 78, 92)
Lighting.OutdoorAmbient = Color3.fromRGB(110, 126, 150)
Lighting.BouncedLight = Enum.BouncedLightQuality.Half
local sky = Instance.new("SkyboxCompute")
sky.Seed = 9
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
	local shared = script :: any
	shared.DemoViews.Parent = shot
	shared.DemoPanel.Parent = shot
	shot:SetAttribute("Name", "Bounced Light Camera")
	shot:SetAttribute("View", VIEW)
	shot:SetAttribute("Light", script:GetAttribute("Light"))
	shot:SetAttribute("FieldOfView", 70)
	shot:SetAttribute("FarPlaneZ", 160)
end

local WHITE = Color3.fromRGB(226, 222, 212)
local RED = Color3.fromRGB(190, 44, 34)
local GREEN = Color3.fromRGB(52, 140, 62)
local WOOD = Color3.fromRGB(158, 116, 74)
local GRASS = Color3.fromRGB(92, 122, 56)
local CLOTH = Color3.fromRGB(196, 190, 180)

local house = Instance.new("Model")
house.Name = "House"
house.Parent = workspace

-- A box from one corner to the other, in metres.
local function Box(name: string, low: Vector3, high: Vector3, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = high - low
	part.Position = (low + high) / 2
	part.Color = colour
	part.Anchored = true
	part.Parent = house
	return part
end

-- The rooms are 12 by 8 metres and 3 high. The living room is at -X, the back room at +X and the
-- garden at +Z, where the sun is.
local THICK = 0.4
local TOP = 3

-- Walls and roof have two leaves. The map the sun shades by holds the far side of each body, and what
-- lies within a hand of it is lit: one leaf would let a line of sun in where it meets the next wall.
local function Leaves(name: string, low: Vector3, high: Vector3, colour: Color3, across: Vector3)
	local half = (high - low) * across / 2
	Box(name, low, high - half, colour)
	Box(name, low + half, high, colour)
end

Box("Garden", Vector3.new(-40, -0.5, -40), Vector3.new(40, -0.1, 40), GRASS)
Box("Floor", Vector3.new(-6.4, -0.4, -4.4), Vector3.new(6.4, 0, 4.4), WOOD)
Leaves("Roof", Vector3.new(-6.8, TOP, -4.8), Vector3.new(6.8, TOP + 0.4, 4.8), WHITE, Vector3.yAxis)
Leaves("Red wall", Vector3.new(-6 - THICK, 0, -4.4), Vector3.new(-6, TOP, 4.4), RED, Vector3.xAxis)
Leaves("Green wall", Vector3.new(6, 0, -4.4), Vector3.new(6 + THICK, TOP, 4.4), GREEN, Vector3.xAxis)
Leaves("Back wall", Vector3.new(-6, 0, -4 - THICK), Vector3.new(6, TOP, -4), WHITE, Vector3.zAxis)

-- The wall to the garden, round a window and a door.
Leaves("Front left", Vector3.new(-6, 0, 4), Vector3.new(-5, TOP, 4 + THICK), WHITE, Vector3.zAxis)
Leaves("Under the window", Vector3.new(-5, 0, 4), Vector3.new(-1.4, 0.6, 4 + THICK), WHITE, Vector3.zAxis)
Leaves("Over the window", Vector3.new(-5, 2.6, 4), Vector3.new(-1.4, TOP, 4 + THICK), WHITE, Vector3.zAxis)
Leaves("Between", Vector3.new(-1.4, 0, 4), Vector3.new(-0.4, TOP, 4 + THICK), WHITE, Vector3.zAxis)
Leaves("Over the door", Vector3.new(-0.4, 2.3, 4), Vector3.new(0.9, TOP, 4 + THICK), WHITE, Vector3.zAxis)
Leaves("Front right", Vector3.new(0.9, 0, 4), Vector3.new(6, TOP, 4 + THICK), WHITE, Vector3.zAxis)

-- The wall between the rooms, with a way through at the back.
Leaves("Between rooms", Vector3.new(1.6, 0, -1.4), Vector3.new(1.6 + THICK, TOP, 4), WHITE, Vector3.xAxis)
Leaves("Over the way", Vector3.new(1.6, 2.3, -2.8), Vector3.new(1.6 + THICK, TOP, -1.4), WHITE, Vector3.xAxis)
Leaves("Corner", Vector3.new(1.6, 0, -4), Vector3.new(1.6 + THICK, TOP, -2.8), WHITE, Vector3.xAxis)

Box("Seat", Vector3.new(-5.7, 0, -2.4), Vector3.new(-4.7, 0.42, 0.6), CLOTH)
Box("Back of the seat", Vector3.new(-5.95, 0, -2.4), Vector3.new(-5.7, 0.9, 0.6), CLOTH)
Box("Table", Vector3.new(-3.4, 0.36, -1.6), Vector3.new(-2.2, 0.42, 0), WOOD)
Box("Table foot", Vector3.new(-2.95, 0, -0.95), Vector3.new(-2.65, 0.36, -0.65), WOOD)
Box("Shelf", Vector3.new(-1.6, 0, -4), Vector3.new(0.4, 1.8, -3.6), WHITE)
Box("Bed", Vector3.new(3.4, 0, 1.6), Vector3.new(5.4, 0.5, 3.9), CLOTH)
Box("Chest", Vector3.new(5.2, 0, -3.6), Vector3.new(5.9, 1, -2.2), WOOD)

-- It glows and is no lamp, so only the baked light and the light off the picture carry it further.
local glow = Box("Glow", Vector3.new(3.2, TOP - 0.06, -1), Vector3.new(4.8, TOP, 1), Color3.fromRGB(255, 214, 168))
glow.EmissiveStrength = 5

local probes = Instance.new("LightProbeVolume")
probes.Name = "Probes"
probes.Position = Vector3.new(0, 1.5, 0)
probes.Size = Vector3.new(12, 3, 8)
probes.Spacing = 1
probes.Baked = "demoassets/BouncedLight/light/house.atex"
probes.Parent = workspace

-- The volume is the server's, so a player's panel asks here.
local show = Instance.new("RemoteEvent")
show.Name = "ShowProbes"
show.OnServerEvent:Connect(function(_, on: any)
	if type(on) == "boolean" then probes.Enabled = on end
end)
show.Parent = game:GetService("ReplicatedStorage")
