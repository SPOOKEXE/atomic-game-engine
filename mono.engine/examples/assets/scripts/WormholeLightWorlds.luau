--!strict
-- Light through a doorway between two worlds: WormholeLight.luau with the far
-- room in another world.
--
-- Both rooms are dim and grey: the sun is off and only a low ambient lights
-- them. The near room has an amber lamp in front of its doorway; the far room
-- has none. Lights do not cross a throat, and here not a world either; what
-- reaches the far room is the near mouth's light coming back out of the far
-- mouth, so the far floor is warmer and brighter around its doorway than in
-- the corner beyond its reach. The near view sees that glow through the
-- doorway; the far world's renderer draws the far room, and the near world
-- lights it.
--
-- Two servers, one script, worlds that share one coordinate frame:
--
--     server --world wormhole.near --script WormholeLightWorlds.luau
--     server --world wormhole.far --script WormholeLightWorlds.luau
--
-- or both in one client: `client --worlds 2 --view-spacing 0 --script WormholeLightWorlds.luau`.
-- The client half (`client/DemoCameras/WormholeLightWorlds.client.luau`)
-- cycles the view through the doorway and the near room on E.

local Lighting = game:GetService("Lighting")
Lighting.Brightness = 0
Lighting.Ambient = Color3.new(0.12, 0.12, 0.12)
Lighting.OutdoorAmbient = Color3.new(0.12, 0.12, 0.12)

local THIS_WORLD = game.JobId
local IS_FAR = THIS_WORLD == "wormhole.far" or THIS_WORLD == "client.world.1"
local OTHER = if THIS_WORLD == "wormhole.near"
	then "wormhole.far"
	elseif THIS_WORLD == "wormhole.far" then "wormhole.near"
	elseif IS_FAR then "client.world"
	else "client.world.1"

local FAR = Vector3.new(120, 0, 0)
local ROOM = 24
local HEIGHT = 8
local GREY = Color3.fromRGB(170, 170, 175)
-- Five wide and seven high, as in WormholeLight.luau.
local DOOR = Vector3.new(2.5, 3.5, 0.05)
local ORIGIN = if IS_FAR then FAR else Vector3.zero
local HERE = ORIGIN + Vector3.new(0, DOOR.Y, 0)
local THERE = (if IS_FAR then Vector3.zero else FAR) + Vector3.new(0, DOOR.Y, 0)

local function block(name: string, size: Vector3, at: Vector3, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.Position = at
	part.Color = colour
	part.Anchored = true
	part.Parent = workspace
	return part
end

-- This world's closed room on a floor whose top is at y = 0.
block("Floor", Vector3.new(ROOM, 1, ROOM), ORIGIN + Vector3.new(0, -0.5, 0), GREY)
block("Ceiling", Vector3.new(ROOM, 1, ROOM), ORIGIN + Vector3.new(0, HEIGHT + 0.5, 0), GREY)
for _, side in {-1, 1} do
	block("Side", Vector3.new(1, HEIGHT, ROOM), ORIGIN + Vector3.new(side * (ROOM / 2 + 0.5), HEIGHT / 2, 0), GREY)
	block("End", Vector3.new(ROOM, HEIGHT, 1), ORIGIN + Vector3.new(0, HEIGHT / 2, side * (ROOM / 2 + 0.5)), GREY)
end

-- This world's real mouth names the stand-in and the other world. Both face
-- +Z, so the near room's +Z half looks into the far room's -Z half.
local standIn = Instance.new("Wormhole")
standIn.Name = "FarMouth"
standIn.CFrame = CFrame.new(THERE)
standIn.Parent = workspace

local mouth = Instance.new("Wormhole")
mouth.Name = "Mouth"
mouth.CFrame = CFrame.new(HERE)
mouth.Shape = Enum.WormholeShape.Box
mouth.Size = DOOR
mouth.Depth = 0.001
mouth.Softness = 0.001
mouth.DestinationWorld = OTHER
mouth.Destination = standIn
mouth.Parent = workspace

-- The lamp, in the near room in front of its mouth on the side the eye looks
-- through from.
if not IS_FAR then
	local fitting = block("Lamp", Vector3.new(1, 0.4, 1), ORIGIN + Vector3.new(0, HEIGHT - 1, 3), Color3.fromRGB(255, 220, 160))
	fitting.CanCollide = false
	local bulb = Instance.new("PointLight")
	bulb.Name = "Bulb"
	bulb.Color = Color3.fromRGB(255, 176, 96)
	bulb.Brightness = 250
	bulb.Range = 16
	bulb.Parent = fitting
end

print(`wormhole light worlds: this is '{THIS_WORLD}', the doorway leads to '{OTHER}'`)
