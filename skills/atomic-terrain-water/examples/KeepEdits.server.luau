--!strict
-- Keeps what is dug on a planet in the data store: the edits alone, each region under a key of its own.
local DataStoreService = game:GetService("DataStoreService")
local ground = workspace.Terrain
ground.Smooth = true

local planet = Instance.new("TerrainPlanet")
planet.Position = Vector3.new(0, -3000, 0)
planet.Radius = 3000
planet.Relief = 60
planet.Parent = ground

-- A value holds 64 KiB, so the list of keys is kept in parts of this many.
local PART = 2000
local changed: { [string]: boolean } = {}
ground.RegionChanged:Connect(function(key)
	changed[key] = true
end)

local function save(): number
	local batch, count = changed, 0
	changed = {}
	for key in batch do
		local bytes = ground:ReadRegion(key)
		if bytes then
			DataStoreService:SetAsync("ground:" .. key, bytes)
		else
			DataStoreService:RemoveAsync("ground:" .. key)
		end
		count += 1
	end
	local keys = ground:GetEditedRegions()
	local parts = math.ceil(#keys / PART)
	for part = 1, parts do
		local first = (part - 1) * PART + 1
		DataStoreService:SetAsync("ground:keys:" .. part, table.move(keys, first, first + PART - 1, 1, {}))
	end
	DataStoreService:SetAsync("ground:parts", parts)
	return count
end

local function load(): number
	local count = 0
	for part = 1, (DataStoreService:GetAsync("ground:parts")) or 0 do
		for _, key in (DataStoreService:GetAsync("ground:keys:" .. part)) or {} do
			local bytes = DataStoreService:GetAsync("ground:" .. key)
			local good, reason = pcall(function()
				ground:WriteRegion(key, bytes)
			end)
			if good then
				count += 1
			else
				warn(`region {key} is lost: {reason}`)
			end
		end
	end
	return count
end

local place = assert(ground:FindGround(Vector3.new(0, 200, 0), Vector3.new(0, -400, 0)), "no ground")
assert(ground:DigBall(place, 8, 1), "refused")
task.wait() -- the regions are told of in the next beat
print("regions saved", save())

ground:Clear()
print("metres to the ground after Clear", math.round(ground:GetDistance(place) or 0))
print("regions loaded", load())
print("metres to the ground after load", math.round(ground:GetDistance(place) or 0))
