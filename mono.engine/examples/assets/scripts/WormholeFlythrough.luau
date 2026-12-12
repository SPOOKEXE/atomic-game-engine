--!strict
-- A scripted flight into a long sphere throat: the video's repeating worlds.
--
-- One sphere mouth pair between two closed checker rooms, room A red and room
-- B blue, with the throat as long and as pinched as a sphere allows, so a ray
-- sent sideways from its middle circles the throat several times before it
-- leaves and the walls of both rooms repeat around the view. The client
-- camera (`client/DemoCameras/WormholeFlythrough.client.luau`) flies in from
-- room A, stops at the throat's middle and turns to look sideways.
--
--     client --script WormholeFlythrough.luau

local Lighting = game:GetService("Lighting")

-- Closed rooms: neutral ambient so the tile colours read as authored.
Lighting.Ambient = Color3.new(0.85, 0.85, 0.85)
Lighting.OutdoorAmbient = Color3.new(0.85, 0.85, 0.85)

local ROOM_HALF = 20
local ROOM_HEIGHT = 20
local TILE = 5
local ROOM_B_OFFSET = Vector3.new(400, 0, 0)
local MOUTH_HEIGHT = 8

-- Builds a closed checker room centred on `origin`: floor, ceiling and four walls.
local function checkerRoom(name: string, origin: Vector3, dark: Color3, light: Color3)
	local room = Instance.new("Folder")
	room.Name = name
	room.Parent = workspace
	local function tile(position: Vector3, size: Vector3, useDark: boolean)
		local part = Instance.new("Part")
		part.Anchored = true
		part.Size = size
		part.CFrame = CFrame.new(origin + position)
		part.Color = if useDark then dark else light
		part.Parent = room
	end
	local tiles = ROOM_HALF * 2 // TILE
	for row = 0, tiles - 1 do
		for column = 0, tiles - 1 do
			local a = -ROOM_HALF + (row + 0.5) * TILE
			local b = -ROOM_HALF + (column + 0.5) * TILE
			local up = (row + column) % 2 == 0
			tile(Vector3.new(a, -0.5, b), Vector3.new(TILE, 1, TILE), up)
			tile(Vector3.new(a, ROOM_HEIGHT + 0.5, b), Vector3.new(TILE, 1, TILE), not up)
		end
	end
	local rows = ROOM_HEIGHT // TILE
	for row = 0, rows - 1 do
		for column = 0, tiles - 1 do
			local height = (row + 0.5) * TILE
			local along = -ROOM_HALF + (column + 0.5) * TILE
			local up = (row + column) % 2 == 0
			tile(Vector3.new(along, height, -ROOM_HALF - 0.5), Vector3.new(TILE, TILE, 1), up)
			tile(Vector3.new(along, height, ROOM_HALF + 0.5), Vector3.new(TILE, TILE, 1), not up)
			tile(Vector3.new(-ROOM_HALF - 0.5, height, along), Vector3.new(1, TILE, TILE), up)
			tile(Vector3.new(ROOM_HALF + 0.5, height, along), Vector3.new(1, TILE, TILE), not up)
		end
	end
end

checkerRoom("RoomA", Vector3.zero, Color3.new(0.85, 0.08, 0.06), Color3.new(1, 0.55, 0.5))
checkerRoom("RoomB", ROOM_B_OFFSET, Color3.new(0.06, 0.12, 0.85), Color3.new(0.5, 0.6, 1))

-- The longest throat a sphere takes is a quarter of its size, and a squash
-- below 1 pinches its middle so the sideways rays wind round it.
local mouthA = Instance.new("Wormhole")
mouthA.Name = "MouthA"
mouthA.CFrame = CFrame.new(0, MOUTH_HEIGHT, 0)
mouthA.Shape = Enum.WormholeShape.Sphere
mouthA.Size = Vector3.new(3, 3, 3)
mouthA.Depth = 0.75
mouthA.Squash = 0.6
mouthA.Softness = 0.3
mouthA.Parent = workspace

local mouthB = Instance.new("Wormhole")
mouthB.Name = "MouthB"
mouthB.CFrame = CFrame.new(ROOM_B_OFFSET + Vector3.new(0, MOUTH_HEIGHT, 0))
mouthB.Parent = workspace

mouthA.Destination = mouthB
