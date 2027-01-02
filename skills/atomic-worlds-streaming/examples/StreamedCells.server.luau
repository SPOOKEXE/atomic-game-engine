--!strict
-- A streamed world: cells, a region that stays loaded, a lease, and places that survive an origin move.
local RunService = game:GetService("RunService")
local streaming = game:GetService("WorldStreamingService")

streaming.CellSize = Vector3.new(64, 256, 64)
streaming.NearRange = 64
streaming.StreamingRange = 192
streaming.LeaveRange = 256
streaming.Enabled = true

local function House(x: number): Model
	local model = Instance.new("Model")
	model.Name = `House {x}`
	local wall = Instance.new("Part")
	wall.Anchored = true
	wall.Size = Vector3.new(8, 8, 8)
	wall.Position = Vector3.new(x, 4, 0)
	wall.Parent = model
	model.Parent = workspace
	return model
end
for x = 0, 640, 128 do
	House(x)
end

local tower = House(-64);
(tower :: any).StreamingMode = "AlwaysLoaded"

-- Loaded and running until destroyed, however far away everybody is.
streaming:KeepLoaded(Vector3.new(640, 4, 0), 16).Name = "Mill"

-- A group is a cell of its own, so its content loads and leaves as one.
local dungeon = Instance.new("StreamingRegion")
dungeon.Name = "Dungeon"
dungeon.CFrame = CFrame.new(0, -20, 200)
dungeon.Size = Vector3.new(40, 8, 40)
dungeon.Group = true
dungeon.Load = Enum.StreamingRegionLoad.Inside
dungeon.Parent = workspace

local absolute = streaming:ToAbsolute(Vector3.new(128, 4, 0))
local lease = streaming:RequestRegion(Vector3.new(256, 4, 0), Vector3.new(64, 64, 64), 10, { Priority = "travel" })

local ticks = 0
RunService.Heartbeat:Connect(function()
	ticks += 1
	if ticks ~= 40 then
		return
	end
	for _, region in streaming:GetRegions() do
		print(`region {region.Name}: ready {streaming:IsRegionReady(region)}`)
	end
	print(`cell of x 128: {streaming:GetCellName(Vector3.new(128, 4, 0))}`)
	print(`cell under the street: {streaming:GetCellName(dungeon.Position)}`)
	print(`group there: {streaming:GetRegionAt(dungeon.Position)}`)
	print(`back from absolute: {streaming:FromAbsolute(absolute)}`)
	local stats = streaming:GetStreamingStatistics()
	print(`leases {stats.Leases}, released {lease ~= nil and streaming:ReleaseRegion(lease)}`)
end)
