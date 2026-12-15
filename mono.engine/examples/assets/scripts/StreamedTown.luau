--!strict
-- A town two kilometres across of which each player is sent only the part near
-- them. The server holds all of it; `WorldStreamingService` decides who has what.
--
-- What it builds:
--   ground     one always-loaded slab, so nobody ever stands over a hole
--   blocks     `TownBlocks` by `TownBlocks` (default 24) of them, each a house of
--              nine parts and four trees, in streaming cells of 64 m
--   landmark   a tower in the middle set to `AlwaysLoaded`, held by everybody
--   pads       one at each end of the main street. Standing on it leases the
--              cells at the other end for half a minute and then sends the player
--              there, so the far end is in before they arrive
--   dungeon    under the spawn end of the street, down the ramp behind it. A
--              `StreamingRegion` that is a cell of its own and loads for those who
--              go in, so walking over it neither loads it nor sends it
--   vault      in the dungeon, behind the plate at its far end. Loaded by hand, for
--              the one player who stands on the plate
--   mill       kept loaded and running by `KeepLoaded`, so its sails turn for
--              everybody however far away they are
--
-- The client half (`client/DemoCameras/StreamedTown.client.luau`) shows how many
-- of the town's houses this client holds.
--
-- Run it on a server, where there is somebody to leave things out for:
--
--     SCENE=StreamedTown.luau scripts/demos/run-local-server.sh 1
--
-- `client --script StreamedTown.luau` plays the same town whole: the world shown
-- is the world simulated, so nothing may be missing from it.

local RunService = game:GetService("RunService")
if RunService:IsReplica() then
	return
end

local Players = game:GetService("Players")
local streaming = game:GetService("WorldStreamingService")

local authored = workspace:GetAttribute("TownBlocks")
local BLOCKS = if typeof(authored) == "number" then math.clamp(math.floor(authored), 1, 48) else 24
local BLOCK = 84
local HALF = BLOCKS * BLOCK / 2

streaming.CellSize = Vector3.new(64, 256, 64)
streaming.NearRange = 64
streaming.StreamingRange = 192
streaming.LeaveRange = 256
-- A town twice this wide would move the world's origin to its players, so what is
-- kept below is kept as an absolute place.
streaming.OriginDistance = 2048
streaming.Enabled = true

local function block(name: string, size: Vector3, frame: CFrame, colour: Color3, parent: Instance): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.CFrame = frame
	part.Color = colour
	part.Anchored = true
	part.Parent = parent
	return part
end

-- --- always loaded ---------------------------------------------------------------

local ground = Instance.new("Folder")
ground.Name = "Ground";
(ground :: any).StreamingMode = "AlwaysLoaded"
ground.Parent = workspace

-- The grass is in four pieces around the hole the dungeon's ramp goes down.
local GRASS = Color3.fromRGB(86, 112, 70)
local EDGE = HALF + 100
local DOOR = HALF + 22
local TOP = DOOR + 28
local DEEP = 14
local function grass(x0: number, x1: number, z0: number, z1: number)
	block("Grass", Vector3.new(x1 - x0, 2, z1 - z0), CFrame.new((x0 + x1) / 2, -1, (z0 + z1) / 2), GRASS, ground)
end
grass(-EDGE, EDGE, -EDGE, DOOR)
grass(-EDGE, EDGE, TOP, EDGE)
grass(-EDGE, -4, DOOR, TOP)
grass(4, EDGE, DOOR, TOP)
block("Street", Vector3.new(12, 0.1, HALF * 2), CFrame.new(0, 0.05, 0), Color3.fromRGB(70, 70, 74), ground)
block("SpawnLocation", Vector3.new(6, 0.2, 6), CFrame.new(0, 0.2, HALF - 20), Color3.fromRGB(200, 190, 120), ground)
block("Tower", Vector3.new(14, 160, 14), CFrame.new(40, 80, 0), Color3.fromRGB(170, 176, 190), ground)

-- --- the town --------------------------------------------------------------------

local random = Random.new(27)
local WALLS = {
	Color3.fromRGB(196, 176, 148),
	Color3.fromRGB(176, 132, 112),
	Color3.fromRGB(150, 164, 172),
	Color3.fromRGB(204, 196, 178),
}

local function house(at: CFrame, index: number): Model
	local model = Instance.new("Model")
	model.Name = `House {index}`
	local wall = WALLS[random:NextInteger(1, #WALLS)]
	local height = random:NextNumber(5, 12)
	local middle = height / 2
	block("Floor", Vector3.new(16, 0.3, 12), at * CFrame.new(0, 0.15, 0), Color3.fromRGB(120, 92, 66), model)
	block("Back", Vector3.new(16, height, 0.4), at * CFrame.new(0, middle, 5.8), wall, model)
	block("Left", Vector3.new(0.4, height, 12), at * CFrame.new(-7.8, middle, 0), wall, model)
	block("Right", Vector3.new(0.4, height, 12), at * CFrame.new(7.8, middle, 0), wall, model)
	block("Front left", Vector3.new(6.5, height, 0.4), at * CFrame.new(-4.75, middle, -5.8), wall, model)
	block("Front right", Vector3.new(6.5, height, 0.4), at * CFrame.new(4.75, middle, -5.8), wall, model)
	block("Lintel", Vector3.new(3, height - 3, 0.4), at * CFrame.new(0, (height + 3) / 2, -5.8), wall, model)
	block("Roof", Vector3.new(18, 0.5, 14), at * CFrame.new(0, height + 0.25, 0), Color3.fromRGB(110, 62, 52), model)
	block("Chimney", Vector3.new(1.2, 3, 1.2), at * CFrame.new(5, height + 2, 3), Color3.fromRGB(96, 80, 74), model)
	return model
end

local function tree(at: Vector3): Model
	local model = Instance.new("Model")
	model.Name = "Tree"
	local height = random:NextNumber(3, 6)
	block("Trunk", Vector3.new(0.7, height, 0.7), CFrame.new(at + Vector3.new(0, height / 2, 0)), Color3.fromRGB(92, 70, 50), model)
	block("Crown", Vector3.new(4, 4.5, 4), CFrame.new(at + Vector3.new(0, height + 2, 0)), Color3.fromRGB(64, 108, 58), model)
	return model
end

local CORNERS: { Vector3 } = { Vector3.new(1, 0, 1), Vector3.new(-1, 0, 1), Vector3.new(1, 0, -1), Vector3.new(-1, 0, -1) }
local houses = 0
for column = 1, BLOCKS do
	for row = 1, BLOCKS do
		local centre = Vector3.new((column - 0.5) * BLOCK - HALF, 0, (row - 0.5) * BLOCK - HALF)
		houses += 1
		house(CFrame.new(centre) * CFrame.Angles(0, random:NextInteger(0, 3) * math.pi / 2, 0), houses).Parent = workspace
		for _, corner in CORNERS do
			tree(centre + corner * random:NextNumber(18, 28)).Parent = workspace
		end
	end
end
workspace:SetAttribute("TownHouses", houses)

-- --- the dungeon -----------------------------------------------------------------

local STONE = Color3.fromRGB(92, 90, 98)
local DARK = Color3.fromRGB(58, 56, 64)

-- The way down is the street's: it has to be there before anybody is near enough
-- to load what is below.
local RAMP = TOP - DOOR
local slope = math.atan2(DEEP, RAMP)
block(
	"Ramp",
	Vector3.new(8, 1, math.sqrt(RAMP * RAMP + DEEP * DEEP)),
	CFrame.new(0, -DEEP / 2 - 0.55, DOOR + RAMP / 2) * CFrame.Angles(-slope, 0, 0),
	STONE,
	ground
)
block("Landing", Vector3.new(8, 1, 3), CFrame.new(0, -DEEP - 0.5, DOOR - 1), STONE, ground)
for _, side in { -1, 1 } do
	block("Ramp wall", Vector3.new(0.5, DEEP, RAMP + 3), CFrame.new(side * 4.25, -DEEP / 2 - 1, DOOR + RAMP / 2 - 1), DARK, ground)
end

-- One hall, its floor at `-DEEP` and its door in the south wall.
local HALL = Vector3.new(40, 8, 80)
local middle = CFrame.new(0, -DEEP + HALL.Y / 2 - 0.5, DOOR - 2 - HALL.Z / 2)

local dungeon = Instance.new("StreamingRegion")
dungeon.Name = "Dungeon"
dungeon.Size = HALL
dungeon.CFrame = middle
dungeon.Group = true
dungeon.Load = Enum.StreamingRegionLoad.Inside
dungeon.Parent = workspace

local function hall(name: string, size: Vector3, at: Vector3, colour: Color3): Part
	return block(name, size, middle * CFrame.new(at), colour, workspace)
end
local x, y, z = HALL.X / 2, HALL.Y / 2, HALL.Z / 2
hall("Dungeon floor", Vector3.new(HALL.X, 1, HALL.Z), Vector3.new(0, -y, 0), STONE)
hall("Dungeon ceiling", Vector3.new(HALL.X, 0.5, HALL.Z), Vector3.new(0, y - 0.25, 0), DARK)
hall("Dungeon wall", Vector3.new(0.5, HALL.Y, HALL.Z), Vector3.new(0.25 - x, 0, 0), STONE)
hall("Dungeon wall", Vector3.new(0.5, HALL.Y, HALL.Z), Vector3.new(x - 0.25, 0, 0), STONE)
hall("Dungeon wall", Vector3.new(HALL.X, HALL.Y, 0.5), Vector3.new(0, 0, 0.25 - z), STONE)
for _, side in { -1, 1 } do
	hall("Dungeon wall", Vector3.new(x - 4, HALL.Y, 0.5), Vector3.new(side * (x + 4) / 2, 0, z - 0.25), STONE)
	for step = 1, 4 do
		local pillar = hall("Pillar", Vector3.new(1.5, HALL.Y, 1.5), Vector3.new(side * 9, 0, z - step * 14), DARK)
		local torch = Instance.new("PointLight")
		torch.Color = Color3.fromRGB(255, 170, 90)
		torch.Range = 18
		torch.Parent = pillar
		-- Loose, so the dungeon has something to bring back as it was left.
		hall("Barrel", Vector3.new(1.4, 2, 1.4), Vector3.new(side * 13, 2 - y, z - step * 14), Color3.fromRGB(120, 84, 52)).Anchored = false
	end
end

-- A room in the hall with a cell of its own. The smaller region owns what both
-- hold.
local room = middle * CFrame.new(0, 0, 8 - z)
local vault = Instance.new("StreamingRegion")
vault.Name = "Vault"
vault.Size = Vector3.new(10, 6, 10)
vault.CFrame = room
vault.Group = true
vault.Load = Enum.StreamingRegionLoad.Manual
vault.Parent = workspace
local GOLD = Color3.fromRGB(214, 176, 72)
block("Chest", Vector3.new(3, 2, 2), room * CFrame.new(0, 1.5 - y, -2), GOLD, workspace)
for _, side in { -1, 1 } do
	block("Vault wall", Vector3.new(0.4, 5, 9), room * CFrame.new(side * 4.6, -0.5, 0), Color3.fromRGB(120, 108, 72), workspace)
end
hall("Vault plate", Vector3.new(4, 0.2, 4), Vector3.new(0, 0.6 - y, 20 - z), GOLD).Touched:Connect(function(other: Instance)
	local character = other.Parent
	local player = if character ~= nil then Players:GetPlayerFromCharacter(character :: Model) :: Player? else nil
	if player ~= nil then
		streaming:LoadRegion(vault, player)
	end
end)
-- Whoever goes up again has to open it again.
streaming.PlayerLeftRegion:Connect(function(player: Player, region: StreamingRegion?)
	if region == dungeon then
		streaming:UnloadRegion(vault, player)
	end
end)

-- --- the mill --------------------------------------------------------------------

local MILL = Vector3.new(-40, 0, 0)
local mill = Instance.new("Model")
mill.Name = "Mill"
block("Mill tower", Vector3.new(10, 24, 10), CFrame.new(MILL + Vector3.new(0, 12, 0)), Color3.fromRGB(206, 198, 182), mill)
local sails: { Part } = {}
for index = 1, 2 do
	local sail = block("Sail", Vector3.new(2, 22, 0.3), CFrame.new(MILL + Vector3.new(0, 20, 6)), Color3.fromRGB(150, 112, 80), mill)
	sail.CanCollide = false
	sails[index] = sail
end
mill.Parent = workspace
streaming:KeepLoaded(MILL + Vector3.new(0, 12, 0), 16).Name = "Mill stays"
local hub = streaming:ToAbsolute(MILL + Vector3.new(0, 20, 6))
local turned = 0
RunService.Heartbeat:Connect(function(step: number)
	turned += step * 0.6
	local at = CFrame.new(streaming:FromAbsolute(hub))
	for index, sail in sails do
		sail.CFrame = at * CFrame.Angles(0, 0, turned + index * math.pi / 2)
	end
end)

-- --- the two pads ----------------------------------------------------------------

local LEAD = 1.5
local travelling: { [Player]: boolean } = {}

local function pad(name: string, at: Vector3, to: Vector3)
	local far = streaming:ToAbsolute(to)
	local plate = block(name, Vector3.new(6, 0.2, 6), CFrame.new(at), Color3.fromRGB(90, 130, 200), ground)
	plate.Touched:Connect(function(other: Instance)
		local character = other.Parent
		local player = if character ~= nil then Players:GetPlayerFromCharacter(character :: Model) :: Player? else nil
		if player == nil or travelling[player] then
			return
		end
		travelling[player] = true
		local lease = streaming:RequestRegion(streaming:FromAbsolute(far), Vector3.new(256, 64, 256), 30, {
			Purpose = "pad",
			Player = player,
			Priority = "travel",
		})
		task.wait(LEAD)
		local root = if player.Character ~= nil then player.Character:FindFirstChild("HumanoidRootPart") else nil
		if root ~= nil then
			(root :: BasePart).CFrame = CFrame.new(streaming:FromAbsolute(far) + Vector3.new(0, 4, 0))
		end
		task.wait(2)
		if lease ~= nil then
			streaming:ReleaseRegion(lease)
		end
		travelling[player] = nil
	end)
end

local SOUTH = Vector3.new(10, 0.2, 20 - HALF)
local NORTH = Vector3.new(10, 0.2, HALF - 20)
pad("To the north end", SOUTH, NORTH - Vector3.new(16, 0, 0))
pad("To the south end", NORTH, SOUTH - Vector3.new(16, 0, 0))
