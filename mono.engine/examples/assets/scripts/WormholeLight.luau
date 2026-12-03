--!strict
-- Light through a doorway: a dark room lit only by what a wormhole lets in.
--
-- The near room is dim and grey: the sun is off and only a low ambient lights
-- it. A square doorway with a 1 mm throat leads into a far room 120 studs away
-- where an amber lamp hangs in front of the far mouth. Lights do not cross a
-- throat; what reaches the near room is the mouth's ambient term, the far
-- cube's lowest mips falling off as a sphere light around the doorway, which
-- brightens and tints what the near room's own light shows. So the near floor
-- is warmer and brighter around the doorway than in the corner beyond its
-- reach, in the same still.
--
-- The client half (`client/DemoCameras/WormholeLight.client.luau`) cycles the
-- near room, the far room and a view through the doorway on E.
--
--     client --script WormholeLight.luau

local Lighting = game:GetService("Lighting")
Lighting.Brightness = 0
Lighting.Ambient = Color3.new(0.12, 0.12, 0.12)
Lighting.OutdoorAmbient = Color3.new(0.12, 0.12, 0.12)

local FAR = Vector3.new(120, 0, 0)
local ROOM = 24
local HEIGHT = 8
local GREY = Color3.fromRGB(170, 170, 175)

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

-- A closed room on a floor whose top is at y = 0, where the doorway opening
-- starts.
local function room(name: string, origin: Vector3)
	block(name .. "Floor", Vector3.new(ROOM, 1, ROOM), origin + Vector3.new(0, -0.5, 0), GREY)
	block(name .. "Ceiling", Vector3.new(ROOM, 1, ROOM), origin + Vector3.new(0, HEIGHT + 0.5, 0), GREY)
	for _, side in {-1, 1} do
		block(name .. "Side", Vector3.new(1, HEIGHT, ROOM), origin + Vector3.new(side * (ROOM / 2 + 0.5), HEIGHT / 2, 0), GREY)
		block(name .. "End", Vector3.new(ROOM, HEIGHT, 1), origin + Vector3.new(0, HEIGHT / 2, side * (ROOM / 2 + 0.5)), GREY)
	end
end
room("Near", Vector3.zero)
room("Far", FAR)

-- The doorway: mouth A in the middle of the near room facing +Z, mouth B in
-- the far room the same way, so the near room's +Z half looks into the far
-- room's -Z half. Five wide and seven high, so a character (four wide at its
-- arms, five tall) walks through without touching the frame.
local DOOR = Vector3.new(2.5, 3.5, 0.05)
local near = Instance.new("Wormhole")
near.Name = "NearMouth"
near.CFrame = CFrame.new(0, DOOR.Y, 0)
near.Shape = Enum.WormholeShape.Box
near.Size = DOOR
near.Depth = 0.001
near.Softness = 0.001
near.Parent = workspace
local far = Instance.new("Wormhole")
far.Name = "FarMouth"
far.CFrame = CFrame.new(FAR + Vector3.new(0, DOOR.Y, 0))
far.Parent = workspace
near.Destination = far

-- The lamp, in the far room in front of its mouth on the side the near room
-- looks through.
local fitting = block("Lamp", Vector3.new(1, 0.4, 1), FAR + Vector3.new(0, HEIGHT - 1, -3), Color3.fromRGB(255, 220, 160))
fitting.CanCollide = false
local bulb = Instance.new("PointLight")
bulb.Name = "Bulb"
bulb.Color = Color3.fromRGB(255, 176, 96)
bulb.Brightness = 250
bulb.Range = 16
bulb.Parent = fitting
