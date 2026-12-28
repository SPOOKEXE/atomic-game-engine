--!strict
-- What grows, hangs and lies in the palace. Crystals stand in families: one large, a few middling against it, small
-- ones round their feet, and bare floor between the families. A few great clusters hang from a field of small crystals
-- along the crown of the roof, and the vault beside them is bare, so that each one is seen.

local Layout = require(script.Parent.Layout)
local Place = require(script.Parent.Place)

local v = Vector3.new
local put = Place.Put

local Dressing = {}

-- One family of crystals at a corner of the floor, leaning away from the wall behind it. `size` is 1 for man-high.
local function family(parent: Instance, dice: Random, x: number, y: number, z: number, size: number)
	local tall = if size > 0.8 then "cluster-d" else "cluster-c"
	put(parent, tall, x, y, z, dice:NextNumber(0, 360), { Size = size })
	local around = dice:NextNumber(0, 360)
	for index, small in { "cluster-b", "cluster-a", "cluster-b", "cluster-a" } do
		local angle = math.rad(around + index * 88 + dice:NextNumber(-20, 20))
		local far = (if index % 2 == 1 then 1.1 else 1.5) * size
		put(parent, small, x + math.sin(angle) * far, y, z + math.cos(angle) * far, dice:NextNumber(0, 360), {
			Size = size * dice:NextNumber(0.7, 1.05),
		})
	end
end

-- How high a vault hangs at `x`, from its heights at every metre.
local function vaultAt(vault: { number }, x: number): number
	local far = math.min(math.abs(x), #vault - 1.001)
	local whole = math.floor(far)
	return vault[whole + 1] + (vault[whole + 2] - vault[whole + 1]) * (far - whole)
end

local function roof(parent: Instance, dice: Random, from: number, to: number, floor: number, vault: { number }, hole: Vector3, apart: number)
	local function hang(asset: string, x: number, z: number, size: number)
		-- Nothing hangs through the chandelier.
		if math.sqrt((x - hole.X) ^ 2 + (z - hole.Z) ^ 2) > 3.6 then
			put(parent, asset, x, floor + vaultAt(vault, x) + 0.1, z, dice:NextNumber(0, 360), { Size = size })
		end
	end
	for z = from + 2.2, to - 2, 3.9 do
		for _, x in { -2, 2 } do
			local field = if dice:NextNumber() < 0.5 then "roof-field-a" else "roof-field-b"
			hang(field, x + dice:NextNumber(-0.3, 0.3), z, dice:NextNumber(0.85, 1.1))
		end
	end
	-- One great cluster on the left and on the right in turn, and a lesser one over against it.
	local count = math.round((to - from) / apart)
	for index = 1, count do
		local z = from + (to - from) * (index - 0.5) / count
		local side = if index % 2 == 0 then -1 else 1
		hang(if index % 3 == 0 then "roof-cluster-b" else "roof-cluster-c", side * dice:NextNumber(2.6, 4), z, dice:NextNumber(1.4, 1.7))
		hang(if index % 2 == 0 then "roof-cluster-a" else "roof-cluster-b", -side * dice:NextNumber(5.4, 7), z + 1.6, dice:NextNumber(1.1, 1.4))
	end
end

-- Snowflakes that hang still in the air on both sides of the way, over people's heads, and leave the view along the
-- axis free.
local FLAKES = { "flake-a", "flake-b", "flake-c", "flake-d", "flake-e", "flake-f" }
local function flakes(parent: Instance, dice: Random, from: number, to: number, low: number, high: number, count: number)
	for index = 1, count do
		local side = if index % 2 == 0 then -1 else 1
		put(parent, FLAKES[index % 6 + 1], side * dice:NextNumber(3.4, 8.6), dice:NextNumber(low, high),
			from + (to - from) * (index - 0.5) / count, dice:NextNumber(-35, 35), { Size = dice:NextNumber(0.5, 1.15) })
	end
end

local function throneRoom(parent: Instance)
	local Room = Layout.Throne
	local dice = Random.new(5)
	local boulders = { "boulder-a", "boulder-b", "boulder-c" }
	for _, side in { -1, 1 } do
		-- Rough ice breaks out of the walls at the feet of the pillars.
		for index, z in { 16.2, 11.25, 5.75, 0.25, -5.4 } do
			local kind = boulders[(index + (if side > 0 then 1 else 0)) % 3 + 1]
			put(parent, kind, side * 14.9, 0, z + side * 0.4, -90 * side, { Size = if index == 1 or index == 3 then 1.05 else 0.7 })
		end
		family(parent, dice, side * 13, 0, 14.2, 0.62)
		family(parent, dice, side * 13.4, 0, 3, 0.5)
		family(parent, dice, side * 8.2, 0, -18.2, 0.95)
		family(parent, dice, side * 9.1, 0, -14.4, 0.34)
		put(parent, "frost-spikes", side * 6.4, 0, -18.6, dice:NextNumber(0, 360), { Size = 0.9 })
		put(parent, "cluster-a", side * 5.6, Room.DaisHigh, -19, 40 * side)
		put(parent, "cluster-b", side * 4, Room.DaisHigh, -19.1, -70 * side)
		-- Vines climb the gothic wall from both sides of the throne's niche, and the fronts of the galleries.
		put(parent, "vine-a", side * 4.6, 2.2, -19.7, 0, { Stretch = v(side, 1, 1) })
		put(parent, "vine-b", side * 8.2, 0, -19.7, 0, { Stretch = v(side, 1, 1) })
		put(parent, "vine-c", side * 12.6, 4.2, -19.6, 0, { Stretch = v(side, 1, 1) })
		put(parent, "banner", side * 8.75, 9.4, 17.85, 180)
		for z = 14, -2.5, -Room.Bay do
			for _, along in { -1.6, 1.6 } do
				put(parent, if along > 0 then "icicle-row-a" else "icicle-row-b", side * 14.8, 10.6, z + along, -90 * side)
			end
		end
		put(parent, "icicle-row-a", side * 11.4, 4.2, -14.95, 0)
		put(parent, "icicle-row-b", side * 13.4, 4.2, -14.95, 0)
	end
	roof(parent, dice, Room.North + 1.5, Room.South, 0, Room.Vault, v(0, 0, 0), 5.6)
	flakes(parent, dice, -11, 15, 6.5, 11, 14)
end

local function hall(parent: Instance)
	local Room = Layout.Hall
	local dice = Random.new(8)
	for _, side in { -1, 1 } do
		-- Ice has grown at the foot of the landing and of the round platform, where nobody walks.
		family(parent, dice, side * 9.4, Room.Nave, 25.6, 0.95)
		family(parent, dice, side * 5.2, Room.Nave, 30.6, 0.6)
		family(parent, dice, side * 12, Room.Nave, 33.2, 0.55)
		family(parent, dice, side * 6.2, Room.Nave, 53.4, 0.5)
		family(parent, dice, side * 12.4, Room.Nave, 51.4, 0.6)
		-- Then at the feet of every other pillar on alternating sides.
		for index, z in { 55.2, 64, 72.8, 81.6 } do
			local grown = (index + (if side > 0 then 1 else 0)) % 2 == 0
			family(parent, dice, side * 12.5, Room.Nave, z + 1.2, if grown then 0.62 else 0.34)
			if grown then
				put(parent, "boulder-b", side * 13.9, Room.Nave, z - 1, -90 * side, { Size = 0.8 })
			end
			put(parent, "banner", side * (Room.PillarX - 1.05), Room.Nave + 9.4, z, -90 * side, { Size = 0.92 })
		end
		-- Every pillar has its flame, and `Lights` paints the pool of light under it.
		for index = 1, Room.Bays - 1 do
			put(parent, "sconce", side * Room.Sconce.X, Room.Sconce.Y, Room.North + index * Room.Bay, -90 * side)
		end
		-- Heads look down beside the doors, and ice hangs from the doorway's shoulders.
		put(parent, "statue-head", side * 7, 7.4, Room.North + 0.05, 0, { Size = 1.3 })
		put(parent, "icicle-row-a", side * 4.4, 12.6, Room.North + 0.1, 0)
	end
	roof(parent, dice, Room.North, Room.South, Room.Nave, Room.Vault, v(0, 0, Room.MedallionZ), Room.Bay)
	flakes(parent, dice, 32, 86, 4, 8.5, 20)
end

function Dressing.Build(parent: Instance)
	throneRoom(Place.Folder(parent, "ThroneRoomIce"))
	hall(Place.Folder(parent, "HallIce"))
end

return Dressing
