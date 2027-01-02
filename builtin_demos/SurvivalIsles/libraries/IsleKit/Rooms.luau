--!strict
-- Furnishes the rooms of a shell. Each bay of wall without a door is a place for one thing with its back to the wall, a
-- window takes only what stays below it, and what is left goes to the middle of the floor.

local Materials = require(script.Parent.Materials)
local Place = require(script.Parent.Place)
local Shell = require(script.Parent.Shell)
local Things = require(script.Parent.Things)

export type Kind = "living" | "sleep" | "store" | "work" | "net" | "bare"

type Slot = { At: CFrame, Low: boolean }
type Item = { Asset: string, Back: number, High: boolean?, Turn: number? }

-- What each kind of room holds, the most needed first. `Back` is how far its middle stands from the wall.
local ITEMS: { [string]: { Item } } = {
	living = {
		{ Asset = "prop/cupboard", Back = 0.28, High = true },
		{ Asset = "prop/bed", Back = 0.52, Turn = math.pi / 2 },
		{ Asset = "prop/shelf", Back = 0.2, High = true },
		{ Asset = "prop/chest", Back = 0.34 },
		{ Asset = "prop/bench", Back = 0.22 },
		{ Asset = "prop/crate_small", Back = 0.3 },
	},
	sleep = {
		{ Asset = "prop/bed", Back = 0.52, Turn = math.pi / 2 },
		{ Asset = "prop/chest", Back = 0.34 },
		{ Asset = "prop/bed", Back = 0.52, Turn = -math.pi / 2 },
		{ Asset = "prop/cupboard", Back = 0.28, High = true },
		{ Asset = "prop/chair", Back = 0.35 },
	},
	store = {
		{ Asset = "prop/crate", Back = 0.36 },
		{ Asset = "prop/barrel", Back = 0.42 },
		{ Asset = "prop/shelf", Back = 0.2, High = true },
		{ Asset = "prop/sacks", Back = 0.32 },
		{ Asset = "prop/drum", Back = 0.4 },
		{ Asset = "prop/crate_open", Back = 0.4 },
	},
	work = {
		{ Asset = "prop/workbench", Back = 0.55, High = true },
		{ Asset = "prop/shelf", Back = 0.2, High = true },
		{ Asset = "prop/crate", Back = 0.36 },
		{ Asset = "prop/drum", Back = 0.4 },
		{ Asset = "prop/sacks", Back = 0.32 },
		{ Asset = "prop/bucket", Back = 0.3 },
	},
	net = {
		{ Asset = "shore/net_pile", Back = 0.85 },
		{ Asset = "prop/workbench", Back = 0.55, High = true },
		{ Asset = "shore/pots", Back = 0.6 },
		{ Asset = "prop/barrel", Back = 0.42 },
		{ Asset = "shore/rope", Back = 0.45 },
		{ Asset = "prop/crate_open", Back = 0.4 },
	},
}

-- Nobody sees the furniture through a window from a hundred metres.
local INSIDE: Things.Options = { Looks = Materials.Dry, Far = 100 }

local Rooms = {}

-- The free places along the walls of a storey, between the bays `from` and `to` of the ridge.
local function slots(house: Shell.House, storey: number, from: number, to: number): { Slot }
	local plan = house.Plan
	local found: { Slot } = {}
	local thick = if plan.Walls == "stone" then 0.52 elseif plan.Walls == "log" then 0.3 else 0.14
	for _, side in { "Back", "Front", "Left", "Right" } :: { Shell.Side } do
		if side == plan.Joined or side == "Left" and from > 1 or side == "Right" and to < plan.Bays then
			continue
		end
		local bays = Shell.SideLength(house, side) / Shell.Bay
		local row = plan.Openings[`{side}{storey}`] or {}
		local gate = false
		for bay = 1, bays do
			local form = row[bay] or "a"
			local taken = gate or form == "door" or form == "gate" or form == "none"
			gate = form == "gate"
			-- The bay along the ridge, counted from the left end whichever side it is seen from.
			local ridge = if side == "Front" then bay elseif side == "Back" then bays + 1 - bay elseif side == "Left" then 1 else plan.Bays
			if side == "Left" or side == "Right" then
				-- The long walls keep the corners.
				taken = taken or bay == 1 or bay == bays
			end
			if taken or ridge < from or ridge > to or plan.Stair == ridge then
				continue
			end
			local along = -bays * Shell.Bay / 2 + (bay - 0.5) * Shell.Bay
			local high = plan.Floor + (storey - 1) * Shell.Storey
			table.insert(found, { At = Shell.WallFrame(house, side, along, high) * CFrame.new(0, 0, -thick) * CFrame.Angles(0, math.pi, 0), Low = form == "window" })
		end
	end
	return found
end

-- A table with its chairs, one of them pushed back, and what somebody left on it.
local function tableSet(house: Shell.House, at: CFrame)
	local random, set = house.Random, house.Set
	Things.Put(set, "prop/table", at, INSIDE)
	for _, way in { -1, 1 } do
		if random:NextNumber() < 0.8 then
			local seat = at * CFrame.new(random:NextNumber(-0.3, 0.3), 0, way * random:NextNumber(0.55, 0.85))
			seat *= CFrame.Angles(0, (if way > 0 then 0 else math.pi) + random:NextNumber(-0.5, 0.5), 0)
			if random:NextNumber() < house.Plan.Decay * 0.5 then
				-- It fell over on its back.
				seat *= CFrame.new(0, 0.2, 0.2 * way) * CFrame.Angles(math.pi / 2, 0, 0)
			end
			Things.Put(set, "prop/chair", seat, INSIDE)
		end
	end
	if random:NextNumber() < 0.6 then
		Things.Put(set, "prop/lantern", at * CFrame.new(random:NextNumber(-0.5, 0.5), 0.76, random:NextNumber(-0.2, 0.2)))
	end
end

-- Furnishes the bays `from` to `to` of a storey. `fill` is the part of the places that get something.
function Rooms.Furnish(house: Shell.House, storey: number, kind: Kind, from: number?, to: number?, fill: number?)
	if kind == "bare" then
		return
	end
	local plan, random, set = house.Plan, house.Random, house.Set
	local first, last = from or 1, to or plan.Bays
	local free = slots(house, storey, first, last)
	Things.Shuffle(random, free)
	local wanted = math.ceil(#free * (fill or 0.75))
	local placed = 0
	for _, item in ITEMS[kind] do
		if placed >= wanted then
			break
		end
		for index, slot in free do
			if not (item.High and slot.Low) then
				table.remove(free, index)
				local at = slot.At * CFrame.new(random:NextNumber(-0.2, 0.2), 0, item.Back) * CFrame.Angles(0, (item.Turn or 0) + random:NextNumber(-0.04, 0.04), 0)
				Things.Put(set, item.Asset, at, INSIDE)
				placed += 1
				break
			end
		end
	end
	if kind == "living" and plan.Depth >= 4 then
		local left = -house.Wide / 2
		local x = left + (first + last - 1) / 2 * Shell.Bay
		-- Not before the door.
		local entry = table.find(plan.Openings[`Front{storey}`] or {}, "door")
		if entry and last > first and math.abs(x - left - (entry - 0.5) * Shell.Bay) < 1.2 then
			x = left + (entry - 0.5) * Shell.Bay + (if entry * 2 > first + last then -1.7 else 1.7)
		end
		if plan.Stair and math.abs(x - (-house.Wide / 2 + (plan.Stair - 0.5) * Shell.Bay)) < 1.6 then
			x += if plan.Stair * 2 > plan.Bays then -Shell.Bay else Shell.Bay
		end
		tableSet(house, house.Base * CFrame.new(x, plan.Floor + (storey - 1) * Shell.Storey, 0) * CFrame.Angles(0, random:NextNumber(-0.2, 0.2) + math.pi / 2, 0))
	end
end

-- A stove by a gable wall with its pipe through the roof, `along` the wall from its middle.
function Rooms.Stove(house: Shell.House, side: Shell.Side, along: number)
	local plan, set = house.Plan, house.Set
	local thick = if plan.Walls == "stone" then 0.5 elseif plan.Walls == "log" then 0.3 else 0.14
	local at = Shell.WallFrame(house, side, along, plan.Floor) * CFrame.new(0, 0, -thick - 0.42) * CFrame.Angles(0, math.pi, 0)
	Things.Put(set, "prop/stove", at)
	-- The pipe goes on up to the roof and out of it.
	local rise = (plan.Depth / 2 - math.abs(along)) * Shell.Rise
	local through = at * CFrame.new(0, 2.6, 0)
	local inside = house.Top + rise - plan.Floor - 2.6
	if inside > 0.05 then
		Place.Piece(set, "chimney/pipe", through, { Stretch = Vector3.new(1, 1, 1), Far = 60 })
	end
	Place.Piece(set, "chimney/pipe", at * CFrame.new(0, 2.6 + math.max(inside - 0.25, 0), 0))
end

-- A wall across the house between two bays, with a door in the row `opening`.
function Rooms.Partition(house: Shell.House, storey: number, after: number, opening: number)
	local plan, set = house.Plan, house.Set
	local high = plan.Floor + (storey - 1) * Shell.Storey
	local rows = plan.Depth / Shell.Bay
	for row = 1, rows do
		local at = house.Base * CFrame.new(-house.Wide / 2 + after * Shell.Bay, high, plan.Depth / 2 - (row - 0.5) * Shell.Bay) * CFrame.Angles(0, math.pi / 2, 0)
		local open = row == opening
		Place.Piece(set, if open then "wall/partition_door" else "wall/partition", at, { Looks = INSIDE.Looks })
		if open then
			for _, way in { -1, 1 } do
				Place.Collider(set, at * CFrame.new(way * 0.75, 1.3, 0), Vector3.new(0.5, 2.6, 0.12))
			end
			Place.Collider(set, at * CFrame.new(0, 2.33, 0), Vector3.new(1, 0.54, 0.12))
		else
			Place.Collider(set, at * CFrame.new(0, 1.3, 0), Vector3.new(2, 2.6, 0.12))
		end
	end
end

return Rooms
