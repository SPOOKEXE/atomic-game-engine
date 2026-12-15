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
block("Grass", Vector3.new(HALF * 2 + 200, 2, HALF * 2 + 200), CFrame.new(0, -1, 0), Color3.fromRGB(86, 112, 70), ground)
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
