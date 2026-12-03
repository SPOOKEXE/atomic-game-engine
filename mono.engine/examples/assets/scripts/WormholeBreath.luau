--!strict
-- A wormhole that breathes while a player stands inside it.
--
-- A square doorway in a wall between room A (red) and room B (blue) opens from
-- a point over OPEN_SECONDS, then its throat stretches and pinches: Depth and
-- Squash swing through their whole valid range on two different periods, and
-- Softness follows Depth. Walk into the doorway and stand still: the throat
-- reshapes around you and you keep your place in it (riders keep their
-- fraction of the way through). The client camera
-- (`client/DemoCameras/WormholeBreath.client.luau`) follows the player.
--
--     client --script WormholeBreath.luau

local Players = game:GetService("Players")
local RunService = game:GetService("RunService")

local ROOM_B_OFFSET = Vector3.new(400, 0, 0)
-- Five wide and seven high: a character is four wide at its arms, five tall.
local DOOR = Vector3.new(2.5, 3.5, 0.05)
local DOOR_HEIGHT = DOOR.Y
local OPEN_SECONDS = 3

local function block(name: string, position: Vector3, size: Vector3, colour: Color3)
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.Position = position
	part.Color = colour
	part.Parent = workspace
end

-- Each room: a floor and a wall at z = 0 with a doorway-sized gap.
local function room(name: string, origin: Vector3, colour: Color3)
	block(`{name}Floor`, origin + Vector3.new(0, -0.5, 0), Vector3.new(40, 1, 40), colour)
	local wallHeight = 8
	local side = (20 - DOOR.X) / 2
	local wall = Color3.fromRGB(220, 220, 220)
	block(`{name}WallLeft`, origin + Vector3.new(-(DOOR.X + side / 2), wallHeight / 2, 0), Vector3.new(side, wallHeight, 0.4), wall)
	block(`{name}WallRight`, origin + Vector3.new(DOOR.X + side / 2, wallHeight / 2, 0), Vector3.new(side, wallHeight, 0.4), wall)
	local above = wallHeight - 2 * DOOR_HEIGHT
	block(`{name}WallTop`, origin + Vector3.new(0, 2 * DOOR_HEIGHT + above / 2, 0), Vector3.new(2 * DOOR.X, above, 0.4), wall)
end
room("RoomA", Vector3.zero, Color3.fromRGB(200, 60, 50))
room("RoomB", ROOM_B_OFFSET, Color3.fromRGB(50, 80, 200))

local near = Instance.new("Wormhole")
near.Name = "DoorA"
near.CFrame = CFrame.new(0, DOOR_HEIGHT, 0)
near.Shape = Enum.WormholeShape.Box
near.Size = Vector3.new(0.001, 0.001, DOOR.Z)
near.Depth = 0.2
near.Softness = 0
near.Parent = workspace
local far = Instance.new("Wormhole")
far.Name = "DoorB"
far.CFrame = CFrame.new(ROOM_B_OFFSET + Vector3.new(0, DOOR_HEIGHT, 0))
far.Parent = workspace
near.Destination = far

-- Spawn players facing the door from room A.
Players.PlayerAdded:Connect(function(joined: Instance)
	local player = joined :: Player
	player.CharacterAdded:Connect(function(character: Instance)
		(character :: Model):PivotTo(CFrame.lookAt(Vector3.new(0, 3, -8), Vector3.new(0, 3, 0)))
	end)
end)

local elapsed = 0
RunService.Heartbeat:Connect(function(deltaTime: number)
	elapsed += deltaTime
	local open = math.min(elapsed / OPEN_SECONDS, 1)
	near.Size = Vector3.new(math.max(DOOR.X * open, 0.001), math.max(DOOR.Y * open, 0.001), DOOR.Z)
	if open < 1 then
		return
	end
	local breathing = elapsed - OPEN_SECONDS
	-- Depth is read up to a quarter of the door's size; Squash from 0.25 to 3.
	near.Depth = 0.05 + 0.4 * (0.5 + 0.5 * math.sin(breathing * 0.9))
	near.Squash = 1.1 + 0.85 * math.sin(breathing * 1.7)
	near.Softness = 0.3 * near.Depth
end)

-- A sky, so open ground meets something instead of black, and each mouth's
-- cube shows it where it saw no geometry.
local sky = Instance.new("SkyboxCompute")
sky.Parent = game:GetService("Lighting")
