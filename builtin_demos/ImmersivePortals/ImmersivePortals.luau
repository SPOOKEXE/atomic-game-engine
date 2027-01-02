--!strict
-- Load this scene in immersive-portals-demo-1 and immersive-portals-demo-2.
-- Both rooms share one coordinate frame. A square wormhole doorway joins
-- them: the first world's mouth stands at x = -3, the second's at x = +3,
-- and each world places a stand-in where the other's mouth is. Crossing
-- changes the world and its colours while carrying the traveller's heading
-- and momentum through the throat, whose centre is where the server hands
-- the traveller over.

local workspace = game:GetService("Workspace")

local DEMO_ONE = "immersive-portals-demo-1"
local DEMO_TWO = "immersive-portals-demo-2"
local IS_SECOND = string.find(game.JobId, DEMO_TWO, 1, true) ~= nil
local DESTINATION = IS_SECOND and DEMO_ONE or DEMO_TWO
local BRICK_COLOUR = IS_SECOND and Color3.new(0.20, 0.55, 0.95) or Color3.new(0.95, 0.45, 0.12)

local FLOOR_SIZE = 60
local FLOOR_THICKNESS = 2
local GROUND_LIFT = 0.01
local BLOCK_SIZE = Vector3.new(10, 8, 0.4)
local BLOCK_AT = Vector3.new(0, 4, 0)

local floor = Instance.new("Part")
floor.Name = "Floor"
floor.Size = Vector3.new(FLOOR_SIZE, FLOOR_THICKNESS, FLOOR_SIZE)
floor.Position = Vector3.new(0, -FLOOR_THICKNESS / 2 + GROUND_LIFT, 0)
floor.Color = IS_SECOND and Color3.new(0.16, 0.18, 0.22) or Color3.new(0.22, 0.20, 0.17)
floor.Anchored = true
floor.Parent = workspace

local spawn = Instance.new("Part")
spawn.Name = "SpawnLocation"
spawn.Size = Vector3.new(10, 1, 10)
spawn.Position = Vector3.new(0, 0.5, 14)
spawn.Color = BRICK_COLOUR
spawn.Anchored = true
spawn.Parent = workspace

-- The wall the doorway is cut through: the mouth's own frame closes the gap
-- round the opening.
local HERE = BLOCK_AT + Vector3.new(if IS_SECOND then 3 else -3, 0, 0)
local THERE = BLOCK_AT + Vector3.new(if IS_SECOND then -3 else 3, 0, 0)
for _, side in {-1, 1} do
	local wall = Instance.new("Part")
	wall.Name = "Wall"
	wall.Size = Vector3.new(6, BLOCK_SIZE.Y, BLOCK_SIZE.Z)
	wall.Position = HERE + Vector3.new(side * (BLOCK_SIZE.X / 2 + 3), 0, 0)
	wall.Color = Color3.new(0.85, 0.85, 0.9)
	wall.Anchored = true
	wall.Parent = workspace
end

-- This world's real mouth names a local stand-in, placed where the other
-- world's mouth is, and that world.
local beyond = Instance.new("Wormhole")
beyond.Name = "Beyond"
beyond.CFrame = CFrame.new(THERE)
beyond.Parent = workspace

local mouth = Instance.new("Wormhole")
mouth.Name = "Hole"
mouth.CFrame = CFrame.new(HERE)
mouth.Shape = Enum.WormholeShape.Box
mouth.Size = Vector3.new(BLOCK_SIZE.X / 2, BLOCK_SIZE.Y / 2, 0.05)
mouth.Depth = 0.001
mouth.Softness = 0.001
mouth.DestinationWorld = DESTINATION
mouth.Destination = beyond
mouth.Parent = workspace

-- Matching markers on both sides identify the room from either approach.
-- They sit above the walking route so the doorway remains clear.
local brick = Instance.new("Part")
brick.Name = IS_SECOND and "CoolBrick" or "WarmBrick"
brick.Size = Vector3.new(3, 3, 3)
brick.Position = BLOCK_AT + Vector3.new(0, 3.5, 7)
brick.Color = BRICK_COLOUR
brick.Anchored = true
brick.Parent = workspace

local far = Instance.new("Part")
far.Name = brick.Name .. "Far"
far.Size = brick.Size
far.Position = BLOCK_AT + Vector3.new(0, 3.5, -7)
far.Color = BRICK_COLOUR
far.Anchored = true
far.Parent = workspace

workspace:KeepWorldAwake("immersive doorway: the other end must be live")
