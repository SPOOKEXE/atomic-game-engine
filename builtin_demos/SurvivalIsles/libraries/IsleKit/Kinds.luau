--!strict
-- The buildings themselves: for each kind a rule that makes one from a seed. A rule works in metres about the middle of
-- its lot, with the way in at +Z. At a shore lot the water is at -Z.

local Materials = require(script.Parent.Materials)
local Place = require(script.Parent.Place)
local Rooms = require(script.Parent.Rooms)
local Shell = require(script.Parent.Shell)
local Things = require(script.Parent.Things)
local Works = require(script.Parent.Works)

export type Job = {
	Set: Place.Set,
	Random: Random, -- of the shell
	Decay: number, -- 0 kept up, 1 falling in
	Coat: Color3?,
	Length: number?, -- of piers and bridges
	Depth: number?, -- how far the bed or the gap lies below their deck
	Yard: boolean,
	Interior: boolean,
}

export type Kind = {
	Kind: string, -- "house", "farm", "work", "shore", "sea", "church", "tower", "radio", "ruin", "camp", "bridge" or "pier"
	Footprint: Vector2, -- metres along X and Z, whatever the seed
	Door: CFrame, -- where the path to it ends; it looks away from the building
	Weight: number, -- how often a settlement takes it
	Shore: boolean?, -- wants water at -Z
	-- What stands on level ground: the middle and the size of the house without its yard. The whole lot where nothing is said.
	Body: Rect?,
	Make: (Job) -> (),
}

local WHITE = Color3.new(0.50, 0.485, 0.43)
local COATS = {
	Color3.new(0.25, 0.052, 0.038), -- iron red
	WHITE,
	Color3.new(0.44, 0.25, 0.065), -- ochre
	Color3.new(0.085, 0.145, 0.185), -- slate blue
	Color3.new(0.075, 0.13, 0.085), -- bottle green
	Color3.new(0.27, 0.285, 0.27), -- lead grey
}
local TRIMS = { WHITE, Color3.new(0.055, 0.075, 0.07), Color3.new(0.40, 0.39, 0.34) }
local DOORS = { Color3.new(0.04, 0.12, 0.13), Color3.new(0.24, 0.035, 0.03), Color3.new(0.05, 0.10, 0.055), Color3.new(0.36, 0.19, 0.05) }
local ROOFS = { Color3.new(0.145, 0.045, 0.034), Color3.new(0.06, 0.085, 0.075) }

local function pick<T>(random: Random, list: { T }): T
	return list[random:NextInteger(1, #list)]
end

local function flip(random: Random, chance: number): boolean
	return random:NextNumber() < chance
end

-- The way in: a point on the land, looking out of the lot.
local function door(z: number, x: number?): CFrame
	return CFrame.lookAt(Vector3.new(x or 0, 0, z), Vector3.new(x or 0, 0, z + 1))
end

-- A row of a wall's bays: windows here and there, and a door at one place.
local function row(random: Random, bays: number, windows: number, doorAt: number?): { string }
	local list = table.create(bays, "a")
	for bay = 1, bays do
		if flip(random, windows) then
			list[bay] = "window"
		end
	end
	if doorAt then
		list[doorAt] = "door"
		-- A door has a window beside it.
		local beside = if doorAt > 1 then doorAt - 1 else doorAt + 1
		if beside <= bays and windows > 0 then
			list[beside] = "window"
		end
	end
	return list
end

-- How paint and tin look after the years this place has stood.
local function weather(job: Job)
	local set, random = job.Set, job.Random
	set.Looks.Paint = if job.Decay > 0.55 then "PaintWorn" elseif job.Decay < 0.25 then "PaintFresh" else "Paint"
	if flip(random, 0.35) then
		set.Looks.Rust = "RustPainted"
		set.Colors.Rust = pick(random, ROOFS)
	end
end

local function coat(job: Job): Color3
	local drawn = pick(job.Random, COATS)
	return job.Coat or drawn
end

-- The floor stands clear of the highest land under the house.
local function floorOver(job: Job, x: number, z: number, wide: number, depth: number, clear: number): number
	local high = -math.huge
	for _, sx in { -1, 0, 1 } do
		for _, sz in { -1, 0, 1 } do
			high = math.max(high, Place.Land(job.Set, x + sx * wide / 2, z + sz * depth / 2))
		end
	end
	return high + clear
end

-- Things that lean and lie about a house, each at a place by its wall. `at` counts bays from the middle of the wall.
local function lean(job: Job, house: Shell.House, side: Shell.Side, along: number, asset: string, out: number, turn: number?, options: Things.Options?)
	local at = Shell.WallFrame(house, side, along, 0) * CFrame.new(0, 0, out)
	local _, y = at:ToOrientation()
	Things.Stand(job.Set, asset, at.X, at.Z, y + (turn or 0), options)
end

-- A chimney of stone outside a gable, up past the ridge.
local function chimney(job: Job, house: Shell.House, side: Shell.Side)
	local set, plan = job.Set, house.Plan
	local at = Shell.WallFrame(house, side, 0, 0) * CFrame.new(0, 0, 0.42)
	local y = Place.Land(set, at.X, at.Z)
	local base = CFrame.new(0, y, 0) * at
	local bare = { Mortar = "MortarBare" }
	Place.Piece(set, "chimney/foot", base, { Looks = bare })
	local ridge = house.Top + plan.Depth / 2 * Shell.Rise - y
	local shafts = math.max(0, math.ceil((ridge - 2.6 - 0.2) / 2.6))
	-- The last shaft is cut to end just above the ridge.
	local left = ridge + 0.15 - 2.6
	for shaft = 0, shafts - 1 do
		local part = math.min(left - shaft * 2.6, 2.6)
		Place.Piece(set, "chimney/shaft", base * CFrame.new(0, 2.6 * (shaft + 1), 0), { Looks = bare, Stretch = Vector3.new(1, part / 2.6, 1) })
	end
	Place.Piece(set, "chimney/head", base * CFrame.new(0, 2.6 + math.max(left, 0), 0), { Looks = bare })
	Place.Collider(set, base * CFrame.new(0, 1.3, 0), Vector3.new(1.4, 2.6, 0.8))
	if job.Interior then
		local thick = if plan.Walls == "stone" then 0.5 elseif plan.Walls == "log" then 0.3 else 0.14
		Things.Put(set, "chimney/hearth", Shell.WallFrame(house, side, 0, plan.Floor) * CFrame.new(0, 0, -thick) * CFrame.Angles(0, math.pi, 0), { Looks = Materials.Dry })
	end
end

-- A fence about the lot, open before the door and here and there.
local function fence(job: Job, wide: number, deep: number, kind: string, gate: number, back: boolean?)
	local random, set = job.Random, job.Set
	local function choose(): string?
		if kind == "dyke" then
			return if flip(random, 0.08 + job.Decay * 0.2) then "fence/dyke_broken" elseif flip(random, 0.5) then "fence/dyke_a" else "fence/dyke_b"
		elseif kind == "rail" then
			return if flip(random, job.Decay * 0.25) then "fence/rail_broken" elseif flip(random, 0.7) then "fence/rail_a" else "fence/rail_b"
		end
		return if flip(random, job.Decay * 0.2) then nil else "fence/" .. kind
	end
	local x, z = wide / 2, deep / 2
	Things.Row(set, Vector2.new(-x, z), Vector2.new(-gate / 2, z), choose, WHITE)
	Things.Row(set, Vector2.new(gate / 2, z), Vector2.new(x, z), choose, WHITE)
	Things.Row(set, Vector2.new(x, z), Vector2.new(x, -z), choose, WHITE)
	Things.Row(set, Vector2.new(-x, -z), Vector2.new(-x, z), choose, WHITE)
	if back ~= false then
		Things.Row(set, Vector2.new(x, -z), Vector2.new(-x, -z), choose, WHITE)
	end
	if kind == "dyke" then
		for _, at in { Vector2.new(-x, z), Vector2.new(x, z), Vector2.new(-gate / 2, z), Vector2.new(gate / 2, z), Vector2.new(-x, -z), Vector2.new(x, -z) } do
			Things.Stand(set, "fence/dyke_corner", at.X, at.Y, random:NextInteger(0, 3) * math.pi / 2)
		end
	end
	if gate < 2.5 then
		Things.Stand(set, "fence/gate", -gate / 2 + 0.06, z, random:NextNumber(0.9, 1.6))
	end
end

local Kinds: { [string]: Kind } = {}

-- Houses. ---------------------------------------------------------------------------------------------

-- One room or two under a low roof, with the gear of a boat about it.
Kinds.Cabin = {
	Kind = "house",
	Footprint = Vector2.new(13, 13),
	Body = Rect.new(-5.3, -4.9, 4.7, 4.1),
	Door = door(5.4),
	Weight = 5,
	Make = function(job: Job)
		local set, random = job.Set, job.Random
		weather(job)
		local bays = random:NextInteger(3, 4)
		local depth = pick(random, { 4, 4, 6 })
		local entry = random:NextInteger(2, bays - 1)
		local x = bays - (entry - 0.5) * 2
		local z = 1 - depth / 2
		local base = CFrame.new(x, 0, z)
		local walls = pick(random, { "lap", "lap", "plank" })
		local plain = walls == "plank" and flip(random, 0.6)
		if plain then
			set.Looks.Paint = "Wood"
		end
		local porch = flip(random, 0.6)
		local house = Shell.Build(set, {
			Bays = bays, Depth = depth, Storeys = 1, Floor = floorOver(job, x, z, bays * 2, depth, if porch then 0.6 else 0.45),
			Walls = walls, Cover = pick(random, { "shake", "shake", "sheet" }), Lining = "plank", Decay = job.Decay,
			Coat = coat(job), Trim = pick(random, TRIMS), Door = pick(random, DOORS), Doors = "plank",
			Openings = {
				Front1 = row(random, bays, 0.5, entry), Back1 = row(random, bays, 0.4),
				Right1 = row(random, depth / 2, 0.5), Left1 = if depth == 4 then { "a", "a" } else { "a", "a", "a" },
			},
			GableWindow = flip(random, 0.4),
		}, base, random)
		local front = z + depth / 2
		local top = CFrame.new(0, house.Plan.Floor, front)
		if porch then
			local first = math.max(1, entry - 1)
			local count = math.min(bays, first + 1) - first + 1
			Shell.Porch(house, base * CFrame.new(-bays + (first - 0.5) * 2, 0, depth / 2), count, entry - first, job.Decay > 0.5)
			Shell.Steps(set, top * CFrame.new(0, 0, 2.05))
		else
			Shell.Steps(set, top * CFrame.new(0, 0, 0.05), flip(random, 0.5))
		end
		Place.Way(set, top * CFrame.new(0, 0, -0.8))
		if depth == 6 then
			chimney(job, house, "Left")
		elseif job.Interior then
			Rooms.Stove(house, "Left", 0.7)
		end
		if job.Interior then
			Rooms.Furnish(house, 1, "living")
		end
		if job.Yard then
			lean(job, house, "Back", random:NextNumber(-1, 1), "prop/woodpile", 0.5)
			lean(job, house, "Right", -0.6, "prop/barrel", 0.55)
			lean(job, house, "Right", 0.9, pick(random, { "shore/pots", "prop/crate", "shore/net_pile" }), 1, math.pi / 2)
			Place.Piece(set, "shore/buoys", Shell.WallFrame(house, "Front", bays - 0.5, house.Plan.Floor) * CFrame.new(0, 0.1, 0.04), { Far = 90 })
			Things.Stand(set, "shore/hull", -4.8, 3.4, random:NextNumber(-0.5, 0.5), { Color = pick(random, COATS) })
			Things.Stand(set, pick(random, { "shore/net_hung", "shore/rack" }), 4.2, 5.2, random:NextNumber(-0.3, 0.3))
			Things.Stand(set, "prop/choppingblock", -4.4, -4.2, random:NextNumber(0, 6))
			if flip(random, 0.5) then
				fence(job, 13, 13, pick(random, { "picket", "rail", "wire" }), 2, flip(random, 0.5))
			end
		end
	end,
}

-- Two storeys, a wing for the kitchen behind, and what a small farm needs.
Kinds.Farmhouse = {
	Kind = "farm",
	Footprint = Vector2.new(20, 22),
	Body = Rect.new(-6.4, -9.3, 5.6, 6.3),
	Door = door(6.6),
	Weight = 2,
	Make = function(job: Job)
		local set, random = job.Set, job.Random
		weather(job)
		local bays = random:NextInteger(4, 5)
		local depth, entry = 6, 3
		local x, z = bays - 5, 0
		local stair = if bays == 5 then 4 else 2
		local color, trim = coat(job), pick(random, TRIMS)
		local floor = floorOver(job, x, z, bays * 2, depth, 0.6)
		local joint = random:NextInteger(1, 2) -- the bay behind which the wing begins
		local back = row(random, bays, 0.6)
		-- Seen from outside the back counts from the other end.
		back[bays + 1 - joint] = "door"
		back[bays - joint] = "a"
		local plan: Shell.Plan = {
			Bays = bays, Depth = depth, Storeys = 2, Floor = floor, Walls = "lap", Cover = pick(random, { "shake", "sheet" }),
			Lining = pick(random, { "plaster", "plank" }), Decay = job.Decay, Coat = color, Trim = trim, Door = pick(random, DOORS), Doors = "panel",
			Openings = {
				Front1 = row(random, bays, 0.8, entry), Back1 = back, Right1 = row(random, 3, 0.4), Left1 = { "window", "a", "window" },
				Front2 = row(random, bays, 0.85), Back2 = row(random, bays, 0.6), Right2 = { "a", "window", "a" }, Left2 = { "window", "a", "window" },
			},
			Stair = stair, GableWindow = true,
		}
		local base = CFrame.new(x, 0, z)
		local house = Shell.Build(set, plan, base, random)
		-- The wing turns its ridge to the back; its left end stands against the house.
		local deep = random:NextInteger(2, 3)
		local wx, wz = x - bays + joint * 2, -3.03 - deep
		local wing = Shell.Build(set, {
			Bays = deep, Depth = 4, Storeys = 1, Floor = floor, Walls = "lap", Cover = plan.Cover, Lining = plan.Lining, Decay = job.Decay,
			Coat = color, Trim = trim, Door = plan.Door, Doors = "plank", Joined = "Left",
			Openings = { Front1 = row(random, deep, 0.5), Back1 = row(random, deep, 0.4, deep), Right1 = { "window", "a" } },
		}, CFrame.new(wx, 0, wz) * CFrame.Angles(0, math.pi / 2, 0), random)
		Shell.Steps(set, Shell.WallFrame(wing, "Back", -deep + (deep - 0.5) * 2, floor) * CFrame.new(0, 0, 0.05), true)
		local first, count = if flip(random, 0.5) then 1 else 2, 3
		if first == 1 then
			count = bays
		end
		Shell.Porch(house, base * CFrame.new(-bays + (first - 0.5) * 2, 0, 3), count, entry - first, job.Decay > 0.4)
		Shell.Steps(set, CFrame.new(0, floor, 5.05))
		Place.Way(set, CFrame.new(0, floor, 2))
		Shell.Climb(house)
		chimney(job, house, if stair > 2 then "Left" else "Right")
		if job.Interior then
			Rooms.Partition(house, 1, if stair > 2 then 2 else 3, 2)
			Rooms.Furnish(house, 1, "living", if stair > 2 then 1 else 4, if stair > 2 then 2 else bays, 0.9)
			Rooms.Furnish(house, 1, "store", if stair > 2 then 3 else 1, if stair > 2 then bays else 3, 0.5)
			Rooms.Furnish(house, 2, "sleep", nil, nil, 0.7)
			Rooms.Stove(wing, "Right", 0.8)
			Rooms.Furnish(wing, 1, "living", nil, nil, 0.7)
		end
		if job.Yard then
			lean(job, house, "Right", 1.5, "prop/barrel", if stair > 2 then 0.55 else 1.4)
			lean(job, wing, "Front", 0.2, "prop/woodpile", 0.55)
			Things.Stand(set, "yard/well", -7.4, -5.5, random:NextNumber(0, 6))
			Things.Stand(set, "yard/cart", 7.2, 6.6, random:NextNumber(0, 6))
			Things.Stand(set, "yard/hutch", 8.2, -4, -math.pi / 2)
			Things.Stand(set, "prop/choppingblock", 5.4, -8.2, random:NextNumber(0, 6))
			Things.Stand(set, "yard/trough", -8.4, 5, math.pi / 2)
			Things.Stand(set, "prop/lantern_post", 2.2, 9.4, random:NextNumber(0, 6))
			fence(job, 20, 22, pick(random, { "dyke", "rail", "picket" }), 2)
		end
	end,
}

-- Logs and shakes, one room, for whoever ran the traps.
Kinds.TrapperCabin = {
	Kind = "house",
	Footprint = Vector2.new(12, 12),
	Body = Rect.new(-4, -3.7, 4, 2.5),
	Door = door(4.8),
	Weight = 2,
	Make = function(job: Job)
		local set, random = job.Set, job.Random
		weather(job)
		set.Looks.Paint = "Wood"
		local bays = random:NextInteger(2, 3)
		local entry = random:NextInteger(1, bays)
		local x, z = bays - (entry - 0.5) * 2, -1
		local floor = floorOver(job, x, z, bays * 2, 4, 0.35)
		local house = Shell.Build(set, {
			Bays = bays, Depth = 4, Storeys = 1, Floor = floor, Walls = "log", Cover = "shake", Decay = job.Decay,
			Openings = { Front1 = row(random, bays, 0.5, entry), Back1 = row(random, bays, 0.3), Right1 = { "a", "window" } },
		}, CFrame.new(x, 0, z), random)
		Shell.Steps(set, CFrame.new(0, floor, 1.05), true)
		Place.Way(set, CFrame.new(0, floor, 0.2))
		if job.Interior then
			Rooms.Stove(house, "Left", 0.7)
			Rooms.Furnish(house, 1, "living", nil, nil, 0.8)
		end
		if job.Yard then
			lean(job, house, "Right", 0, "prop/woodpile", 0.5)
			Things.Stand(set, "camp/hides", -4.6, 1.5, random:NextNumber(0.2, 0.9))
			Things.Stand(set, "camp/fire", -2.6, 4.4, 0)
			Things.Stand(set, "prop/bench", -2.6, 5.6, 0.1)
			Things.Stand(set, "prop/choppingblock", 3.6, 3.2, random:NextNumber(0, 6))
		end
	end,
}

-- Stone walls that stand as high as the weather has left them, and nothing over them.
Kinds.Croft = {
	Kind = "ruin",
	Footprint = Vector2.new(16, 14),
	Body = Rect.new(-4.5, -3.2, 4.5, 1.2),
	Door = door(4.2),
	Weight = 2,
	Make = function(job: Job)
		local set, random = job.Set, job.Random
		local bays = random:NextInteger(3, 5)
		local entry = random:NextInteger(2, bays - 1)
		local x, z = bays - (entry - 0.5) * 2, -1
		local house = Shell.Build(set, {
			Bays = bays, Depth = 4, Storeys = 1, Floor = floorOver(job, x, z, bays * 2, 4, 0.12), Walls = "stone", Cover = "shake", Decay = 0.9,
			Openings = { Front1 = row(random, bays, 0.5, entry), Back1 = row(random, bays, 0.35) },
			Roofless = true, Ragged = true, NoFloor = true,
		}, CFrame.new(x, 0, z), random)
		-- One gable still stands, with its hearth.
		local gable: Shell.Side = if flip(random, 0.5) then "Left" else "Right"
		local at = Shell.WallFrame(house, gable, 0, house.Top)
		for _, way in { -1, 1 } do
			Place.Piece(set, "wall/stone_a", at * CFrame.new(way, -Shell.Storey, 0.01))
		end
		Place.Piece(set, "gable/stone_4", at)
		Place.Piece(set, "gable/coping_4", at)
		Things.Put(set, "chimney/hearth", at * CFrame.new(0, -Shell.Storey, -0.5) * CFrame.Angles(0, math.pi, 0))
		Place.Piece(set, "chimney/head", at * CFrame.new(0, 1.7, -0.25))
		local sill = CFrame.new(0, house.Plan.Floor, 1.05)
		local high = house.Plan.Floor - Place.Land(set, 0, 2)
		if high > 0.3 then
			Shell.Steps(set, sill, true)
		else
			-- Too low for a step to be seen, but a foot may not catch on its edge.
			Shell.Ramp(set, sill * CFrame.new(0, -math.max(high, 0) - 0.05, 0.75), sill, 1.24, "Stone")
		end
		Place.Way(set, CFrame.new(0, house.Plan.Floor, -0.4))
		-- What fell of the roof.
		for _ = 1, 5 do
			local from = house.Base * CFrame.new(random:NextNumber(-bays + 1, bays - 1), house.Plan.Floor + 0.1, random:NextNumber(-1.2, 1.2))
			local fallen = from * CFrame.Angles(random:NextNumber(-0.2, 0.2), random:NextNumber(0, 6), random:NextNumber(1.35, 1.6))
			Place.Piece(set, "beam/timber", fallen, { Stretch = Vector3.new(0.13, random:NextNumber(1.6, 3.2), 0.15) })
		end
		Things.Put(set, "prop/crate_open", house.Base * CFrame.new(random:NextNumber(-1, 1), house.Plan.Floor, -1.1) * CFrame.Angles(0, 0.4, 0))
		if job.Yard then
			fence({ Set = set, Random = random, Decay = 1, Yard = true, Interior = true }, 16, 14, "dyke", 3)
			Things.Stand(set, "yard/wheel", 5.5, 5.8, 0.2)
		end
	end,
}

-- Work. -----------------------------------------------------------------------------------------------

-- A tall hall with a gate in its gable, hay below and more on the loft.
Kinds.Barn = {
	Kind = "farm",
	Footprint = Vector2.new(16, 20),
	Body = Rect.new(-4.5, -6.3, 4.5, 7.5),
	Door = door(8),
	Weight = 2,
	Make = function(job: Job)
		local set, random = job.Set, job.Random
		weather(job)
		local bays = random:NextInteger(5, 6)
		if flip(random, 0.35) then
			set.Looks.Paint = "Wood"
		end
		local floor = floorOver(job, 0, 6 - bays, 8, bays * 2, 0.15)
		-- Its ridge runs from the road to the back: the right gable is the front.
		local base = CFrame.new(0, 0, 6 - bays) * CFrame.Angles(0, -math.pi / 2, 0)
		local house = Shell.Build(set, {
			Bays = bays, Depth = 8, Storeys = 2, Floor = floor, Walls = "plank", Cover = pick(random, { "sheet", "sheet", "shake" }), Decay = job.Decay,
			Coat = coat(job), Trim = pick(random, TRIMS), Hall = true, LoftBays = 2, Stair = nil, GableWindow = true,
			Openings = {
				Right1 = { "a", "gate", "gate", "a" }, Left1 = { "a", "a", "door", "a" },
				Front1 = row(random, bays, 0.25), Back1 = row(random, bays, 0.25), Right2 = { "a", "window", "window", "a" },
			},
		}, base, random)
		Shell.Boards(set, CFrame.new(0, floor, 6.04), 2.8)
		-- A stair to the loft, from the middle of the hall.
		local stair = house.Base * CFrame.new(-house.Wide / 2 + 6.42, floor, 1) * CFrame.Angles(0, math.pi / 2, 0)
		Place.Piece(set, "foot/stair", stair)
		Shell.Flight(set, stair, 2.42)
		house.Stairs = { stair }
		Place.Way(set, house.Base * CFrame.new(house.Wide / 2 - 1.5, floor, 0))
		Shell.Climb(house)
		if job.Interior then
			local function lay(asset: string, x: number, z: number, high: number, turn: number)
				Things.Put(set, asset, house.Base * CFrame.new(-house.Wide / 2 + x, floor + high, z) * CFrame.Angles(0, turn, 0))
			end
			lay("yard/haystack", 1.9, -2, 0, 0)
			for bale = 0, random:NextInteger(5, 9) do
				lay("yard/bale", 0.8 + (bale % 3) * 0.95, 2.2 + (bale % 2) * 0.6, 2.6 + math.floor(bale / 6) * 0.47, random:NextNumber(-0.1, 0.1))
			end
			lay("yard/bale", 4.6, -3, 0, 0.4)
			lay("yard/bale", 5.3, -3.2, 0, 1.2)
			lay("prop/crate", 2.6, 3.1, 2.6 * 0, 0.1)
			lay("yard/cart", 7, -2.3, 0, random:NextNumber(1.2, 1.9))
			lay("prop/workbench", 6.5, 3.35, 0, math.pi)
			lay("prop/sacks", 4.4, 3.4, 0, 2.8)
			lay("prop/barrel", bays * 2 - 0.8, 3.2, 0, 0)
		end
		if job.Yard then
			Things.Stand(set, "yard/haystack", -6.4, 4, random:NextNumber(0, 6))
			Things.Stand(set, "yard/wheel", 4.6, 6.35, 0)
			Things.Stand(set, "yard/trough", 6.6, 2, math.pi / 2)
			Things.Stand(set, "prop/drum", 4.6, -2, 0)
			Things.Row(set, Vector2.new(-8, 10), Vector2.new(-2.5, 10), function()
				return if flip(random, 0.8) then "fence/rail_a" else "fence/rail_broken"
			end)
			Things.Row(set, Vector2.new(8, 10), Vector2.new(8, -10), function()
				return if flip(random, 0.85) then "fence/rail_b" else nil
			end)
		end
	end,
}

-- A hall for a boat: the gate looks to the water and the rails go down into it, with a short pier beside them.
Kinds.Boathouse = {
	Kind = "shore",
	Footprint = Vector2.new(14, 30),
	Door = door(9.4),
	Weight = 3,
	Shore = true,
	Make = function(job: Job)
		local set, random = job.Set, job.Random
		weather(job)
		local bays = random:NextInteger(3, 4)
		local z = 7.5 - bays
		local floor = floorOver(job, 0, z, 6, bays * 2, 0.4)
		if flip(random, 0.3) then
			set.Looks.Paint = "Wood"
		end
		local base = CFrame.new(0, 0, z) * CFrame.Angles(0, -math.pi / 2, 0)
		local house = Shell.Build(set, {
			Bays = bays, Depth = 6, Storeys = 1, Floor = floor, Walls = pick(random, { "plank", "lap" }), Cover = pick(random, { "sheet", "shake" }), Decay = job.Decay,
			Coat = coat(job), Trim = pick(random, TRIMS), Door = pick(random, DOORS), GableWindow = true,
			-- The gate takes the two bays at one end of the water's side; the third is wall.
			Openings = { Right1 = { "window", "door", "a" }, Left1 = { "gate", "gate", "a" }, Front1 = row(random, bays, 0.4), Back1 = row(random, bays, 0.4) },
		}, base, random)
		Shell.Steps(set, CFrame.new(0, floor, 7.55), true)
		-- Rails down to the water and into it.
		local gate = Shell.WallFrame(house, "Left", -1, floor)
		local deep = math.min(-0.9, Place.Land(set, gate.X, -13) - floor)
		local run = gate.Z + 13
		local slope = math.atan2(-deep, run)
		local slip = CFrame.lookAt(gate.Position, gate.Position + Vector3.new(0, deep, -run))
		local count = math.ceil(run / math.cos(slope) / 2)
		for bay = 1, count do
			Place.Piece(set, "pier/slip", slip * CFrame.new(0, 0, -(bay - 0.5) * 2))
		end
		Place.Collider(set, slip * CFrame.new(0, -0.2, -count), Vector3.new(2.3, 0.3, count * 2), "Ramp")
		Works.Pier(set, CFrame.new(-4.6, floor, gate.Z + 1.5), 12, 2, job.Depth or 3.4, job.Decay, random)
		Shell.Steps(set, CFrame.new(-4.6, floor, gate.Z + 1.5))
		Place.Way(set, CFrame.new(0, floor, 6.6))
		Place.Way(set, CFrame.new(-0.55, floor, gate.Z + 1.2))
		Place.Way(set, CFrame.new(gate.X, floor, gate.Z + 0.12))
		Place.Way(set, slip * CFrame.new(0, 0, -6))
		if job.Interior then
			local boat = CFrame.new(gate.X, floor + 0.12, z + (if bays == 3 then -0.25 else 0.2)) * CFrame.Angles(0, random:NextNumber(-0.06, 0.06), 0)
			Things.Put(set, "shore/rowboat", boat, { Color = pick(random, COATS) })
			Rooms.Furnish(house, 1, "net", nil, nil, 0.5)
		end
		if job.Yard then
			Things.Stand(set, "shore/net_hung", 5.4, 3, math.pi / 2 + random:NextNumber(-0.2, 0.2))
			Things.Stand(set, "shore/anchor", 4.6, 8.2, random:NextNumber(0, 6))
			Things.Stand(set, "shore/hull", 5.2, -3.4, random:NextNumber(-0.3, 0.3), { Color = pick(random, COATS) })
			lean(job, house, "Right", -2.2, "shore/pots", 0.7)
			lean(job, house, "Right", 2.3, "shore/oars", 0.1)
		end
	end,
}

-- A small shed whose smoke never quite left the boards.
Kinds.Smokehouse = {
	Kind = "work",
	Footprint = Vector2.new(9, 9),
	Body = Rect.new(-1.4, -3.4, 3.4, 2.4),
	Door = door(3.8),
	Weight = 4,
	Make = function(job: Job)
		local set, random = job.Set, job.Random
		weather(job)
		set.Looks.Paint = if flip(random, 0.7) then "Wood" else set.Looks.Paint
		local bays = random:NextInteger(1, 2)
		local x = bays - 1
		local floor = floorOver(job, x, -1, bays * 2, 4, 0.3)
		local house = Shell.Build(set, {
			Bays = bays, Depth = 4, Storeys = 1, Floor = floor, Walls = "plank", Cover = pick(random, { "shake", "sheet" }), Decay = job.Decay, Coat = coat(job),
			Trim = pick(random, TRIMS), Openings = { Front1 = { "door" }, Back1 = row(random, bays, 0.3) },
		}, CFrame.new(x, 0, -1), random)
		Shell.Steps(set, CFrame.new(0, floor, 1.05), true)
		Place.Way(set, CFrame.new(0, floor, 0))
		Place.Piece(set, "chimney/pipe", house.Base * CFrame.new(0, house.Top + 1.5, 0), { Stretch = Vector3.new(1.6, 1, 1.6) })
		if job.Interior then
			Things.Put(set, "shore/rack", house.Base * CFrame.new(0, floor + 0.4, -1.15), { Stretch = Vector3.new(if bays == 1 then 0.5 else 0.9, 1, 0.8) })
			Rooms.Furnish(house, 1, "store", nil, nil, 0.7)
		end
		if job.Yard then
			Things.Stand(set, "shore/rack", -3, 2.6, random:NextNumber(0.2, 0.7))
			lean(job, house, "Right", 0, "prop/woodpile", 0.5)
			lean(job, house, "Left", -1, "prop/barrel", 0.5)
			lean(job, house, "Front", if bays == 1 then 1.6 else 1.2, "prop/bucket", 0.4)
		end
	end,
}

-- A roof over a saw, open to the yard where the trunks lie.
Kinds.Sawmill = {
	Kind = "work",
	Footprint = Vector2.new(18, 16),
	Body = Rect.new(-5.5, -5.6, 5.5, 2.4),
	Door = door(4.6),
	Weight = 1,
	Make = function(job: Job)
		local set, random = job.Set, job.Random
		weather(job)
		set.Looks.Paint = "Wood"
		local bays = random:NextInteger(4, 5)
		-- The way in lies between two posts.
		local x, z = if bays % 2 == 0 then 1 else 0, -2
		local floor = floorOver(job, x, z, bays * 2, 6, 0.15)
		local front = table.create(bays, "none")
		front[bays] = "window"
		local house = Shell.Build(set, {
			Bays = bays, Depth = 6, Storeys = 1, Floor = floor, Walls = "plank", Cover = "sheet", Decay = job.Decay,
			Openings = { Front1 = front, Back1 = row(random, bays, 0.4), Left1 = { "none", "none", "a" }, Right1 = { "a", "window", "a" } },
		}, CFrame.new(x, 0, z), random)
		for post = 1, bays - 2 do
			local at = Shell.WallFrame(house, "Front", -bays + post * 2, floor) * CFrame.new(0, 0, -0.08)
			Place.Piece(set, "beam/post", at, { Stretch = Vector3.new(1, Shell.Storey / 2.2, 1.3) })
			Place.Collider(set, at * CFrame.new(0, 1.3, 0), Vector3.new(0.16, 2.6, 0.16))
		end
		Place.Piece(set, "beam/plate", house.Base * CFrame.new(-1, floor + Shell.Storey - 0.1, 2.92), { Stretch = Vector3.new(bays - 1, 1.4, 1.2) })
		Things.Put(set, "mill/saw", house.Base * CFrame.new(-bays + 2.6, floor, -0.4) * CFrame.Angles(0, math.pi / 2, 0))
		Things.Put(set, "mill/engine", house.Base * CFrame.new(-bays + 2.6, floor, -2.1))
		Shell.Boards(set, CFrame.new(0, floor, 1.04), 1.8)
		Place.Way(set, CFrame.new(0, floor, 0.2))
		if job.Interior then
			Rooms.Furnish(house, 1, "work", 4, nil, 0.9)
			Things.Put(set, "prop/planks", house.Base * CFrame.new(1.2, floor, -1.8) * CFrame.Angles(0, math.pi / 2, 0))
		end
		if job.Yard then
			Things.Stand(set, "prop/logs", -6, 4.4, math.pi / 2 + random:NextNumber(-0.15, 0.15))
			Things.Stand(set, "prop/planks", 5.6, 4, random:NextNumber(-0.2, 0.2))
			Things.Stand(set, "prop/planks", 7.2, 3.4, random:NextNumber(-0.2, 0.2))
			Things.Stand(set, "yard/cart", 2.8, 5.6, random:NextNumber(0, 6))
			Things.Stand(set, "prop/drum", -bays - 0.8, -3.6, 0)
			Things.Stand(set, "prop/drum", -bays - 0.7, -2.9, 1)
		end
	end,
}

-- Places people went to. ------------------------------------------------------------------------------

-- White boards, a steeple with its bell, and the graves behind a dry stone wall.
Kinds.Chapel = {
	Kind = "church",
	Footprint = Vector2.new(20, 26),
	Body = Rect.new(-3.5, -5.5, 3.5, 8.5),
	Door = door(9.6),
	Weight = 1,
	Make = function(job: Job)
		local set, random = job.Set, job.Random
		weather(job)
		set.Looks.Rust, set.Colors.Rust = nil :: any, nil :: any
		local color = job.Coat or WHITE
		local dark = pick(random, { Color3.new(0.05, 0.07, 0.065), Color3.new(0.15, 0.04, 0.03) })
		local bays = random:NextInteger(4, 5)
		local z = 5 - bays
		local floor = floorOver(job, 0, z + 1, 6, bays * 2 + 2, 0.6)
		local cover = pick(random, { "shake", "sheet" })
		local windows = table.create(bays, "window")
		windows[bays] = "a"
		local otherSide = table.create(bays, "window")
		otherSide[1] = "a"
		local house = Shell.Build(set, {
			Bays = bays, Depth = 6, Storeys = 1, Floor = floor, Walls = "lap", Cover = cover, Lining = "plank", Decay = job.Decay * 0.8, Coat = color, Trim = dark,
			Openings = { Front1 = windows, Back1 = otherSide, Right1 = { "a", "door", "a" } },
		}, CFrame.new(0, 0, z) * CFrame.Angles(0, -math.pi / 2, 0), random)
		-- The steeple stands before the gable and is its porch.
		local tower = Shell.Build(set, {
			Bays = 1, Depth = 2, Storeys = 3, Floor = floor, Walls = "lap", Cover = "shake", Decay = job.Decay * 0.5, Coat = color, Trim = dark, Door = dark, Doors = "panel",
			Joined = nil, Hall = true, Pitch = 2.2,
			Openings = { Right1 = { "door" }, Left1 = { "none" }, Front1 = { "whole" }, Back1 = { "whole" }, Front3 = { "window" }, Back3 = { "window" }, Right3 = { "window" } },
		}, CFrame.new(0, 0, 6.04) * CFrame.Angles(0, -math.pi / 2, 0), random)
		Place.Piece(set, "prop/bell", tower.Base * CFrame.new(0, tower.Top - 0.4, 0))
		Shell.Steps(set, CFrame.new(0, floor, 7.1))
		Place.Way(set, CFrame.new(0, floor, 5.6))
		Place.Way(set, CFrame.new(0, floor, z - bays + 1.9))
		if job.Interior then
			local rows = bays - 1
			for pew = 1, rows do
				for _, side in { -1, 1 } do
					if not flip(random, job.Decay * 0.25) then
						local turned = if flip(random, job.Decay * 0.4) then random:NextNumber(-0.4, 0.4) else 0
						-- One sits facing the altar, away from the door.
						Things.Put(set, "prop/pew", CFrame.new(side * 1.65, floor, z + bays - 1.4 - pew * 1.45) * CFrame.Angles(0, math.pi + turned, 0), { Looks = Materials.Dry })
					end
				end
			end
			Things.Put(set, "prop/altar", CFrame.new(0, floor, z - bays + 0.75), { Looks = Materials.Dry })
			Things.Put(set, "prop/chest", CFrame.new(-2.1, floor, z - bays + 0.6), { Color = dark })
		end
		if job.Yard then
			local stones = { "grave/round", "grave/plain", "grave/cross", "grave/wood" }
			for line = 0, 4 do
				for _, x in { -8, -6, 5.6, 7.6 } do
					if flip(random, 0.72) then
						local gx, gz = x + random:NextNumber(-0.3, 0.3), -8.5 + line * 3 + random:NextNumber(-0.3, 0.3)
						local tilt = CFrame.Angles(random:NextNumber(-0.12, 0.12), random:NextNumber(-0.15, 0.15), random:NextNumber(-0.09, 0.09))
						Things.Put(set, pick(random, stones), CFrame.new(gx, Place.Land(set, gx, gz), gz) * tilt)
						if flip(random, 0.4) then
							Things.Stand(set, "grave/mound", gx, gz + 1.25, random:NextNumber(-0.1, 0.1))
						end
					end
				end
			end
			fence(job, 20, 26, "dyke", 2.4)
		end
	end,
}

-- The light of the island, with the keeper's store beside it.
Kinds.Lighthouse = {
	Kind = "tower",
	Footprint = Vector2.new(16, 16),
	Body = Rect.new(-8, -6.7, 8, 4.3),
	Door = door(5.2),
	Weight = 0.5,
	Make = function(job: Job)
		local set, random = job.Set, job.Random
		set.Looks.Paint = "Paint"
		local white = Color3.new(0.54, 0.53, 0.48)
		local bands = pick(random, { { white }, { white, white, Color3.new(0.26, 0.045, 0.03) }, { white, Color3.new(0.07, 0.075, 0.075) } })
		local at = CFrame.new(0, floorOver(job, 0, 0, 6, 6, 0), 0)
		Place.Way(set, at * CFrame.new(0, 0.5, 2.4))
		Works.Lighthouse(set, at, random:NextInteger(4, 6), random, bands)
		Shell.Steps(set, at * CFrame.new(0, 0.5, 3.45), true)
		if job.Interior then
			Things.Put(set, "prop/chest", at * CFrame.new(1.4, 0.5, -1.5) * CFrame.Angles(0, -0.7, 0))
			Things.Put(set, "prop/barrel", at * CFrame.new(0.3, 0.5, -2.1))
		end
		if job.Yard then
			local x, z = if flip(random, 0.5) then 5.6 else -5.6, -4
			local floor = floorOver(job, x, z, 4, 4, 0.3)
			local store = Shell.Build(set, {
				Bays = 2, Depth = 4, Storeys = 1, Floor = floor, Walls = "stone", Cover = "sheet", Decay = job.Decay,
				Trim = pick(random, TRIMS), Openings = { Front1 = { "door", "window" } },
			}, CFrame.new(x, 0, z), random)
			Shell.Steps(set, CFrame.new(x - 1, floor, z + 2.05), true)
			if job.Interior then
				Rooms.Furnish(store, 1, "store", nil, nil, 0.9)
			end
			Things.Stand(set, "prop/drum", -x * 0.75, -3.4, 0)
			Things.Stand(set, "prop/drum", -x * 0.75 + 0.7, -3.7, 1)
			Things.Stand(set, "prop/lantern_post", 2.4, 6.4, random:NextNumber(0, 6))
		end
	end,
}

-- The last voice of the island: a hut, a mast on wires, drums for the generator.
Kinds.RadioStation = {
	Kind = "radio",
	Footprint = Vector2.new(24, 24),
	Body = Rect.new(-7.9, -10.4, 9.1, 6.6),
	Door = door(8.4, -4),
	Weight = 0.7,
	Make = function(job: Job)
		local set, random = job.Set, job.Random
		weather(job)
		local floor = floorOver(job, -5, 3, 6, 4, 0.5)
		local house = Shell.Build(set, {
			Bays = 3, Depth = 4, Storeys = 1, Floor = floor, Walls = pick(random, { "lap", "stone" }), Cover = "sheet", Lining = nil, Decay = job.Decay,
			Coat = job.Coat or pick(random, { COATS[5], COATS[6], WHITE }), Trim = pick(random, TRIMS), Door = pick(random, DOORS), Doors = "panel",
			Openings = { Front1 = { "window", "door", "a" }, Back1 = { "window", "a", "window" }, Right1 = { "a", "window" } },
		}, CFrame.new(-4, 0, 3), random)
		Shell.Steps(set, CFrame.new(-4, floor, 5.05))
		Place.Way(set, CFrame.new(-4, floor, 4))
		Works.Mast(set, CFrame.new(3.5, Place.Land(set, 3.5, -2), -2), random:NextInteger(5, 7), random, job.Decay > 0.6)
		if job.Interior then
			Rooms.Stove(house, "Left", 0.8)
			Things.Put(set, "prop/radio", Shell.WallFrame(house, "Back", 0, floor) * CFrame.new(0, 0, if house.Plan.Walls == "stone" then -1 else -0.6) * CFrame.Angles(0, math.pi, 0))
			Things.Put(set, "prop/chair", CFrame.new(-3.8, floor, 2.4) * CFrame.Angles(0, random:NextNumber(0.4, 1.4), 0))
			Rooms.Furnish(house, 1, "store", nil, nil, 0.4)
		end
		if job.Yard then
			for drum = 0, 4 do
				Things.Stand(set, "prop/drum", 0.6 + (drum % 3) * 0.66, 4.2 + math.floor(drum / 3) * 0.7, drum)
			end
			Things.Stand(set, "prop/crate", 1, 2.4, 0.3)
			fence(job, 24, 24, "wire", 2.6)
		end
	end,
}

-- A hut on tall legs, with a view of the whole island.
Kinds.Lookout = {
	Kind = "tower",
	Footprint = Vector2.new(12, 12),
	Body = Rect.new(-4, -3.5, 4, 3.5),
	Door = door(5.6, 3),
	Weight = 1,
	Make = function(job: Job)
		local set, random = job.Set, job.Random
		weather(job)
		set.Looks.Paint = "Wood"
		local flights = random:NextInteger(2, 3)
		local ground = Place.Land(set, 0, 0)
		local floor = ground + flights * Shell.Storey
		local center = CFrame.new(-1.4, 0, 0)
		Works.Legs(set, center * CFrame.new(0, ground, 0), floor - ground - 0.25, 1.7, 0.7)
		-- The deck is one bay wider than the hut where the stair arrives.
		local house = Shell.Build(set, {
			Bays = 2, Depth = 4, Storeys = 1, Floor = floor, Walls = "plank", Cover = "shake", Decay = job.Decay * 0.7,
			Openings = {
				Front1 = { "window", "window" }, Back1 = { "window", "window" }, Left1 = { "window", "window" }, Right1 = { "window", "door" },
			},
			GableWindow = false, Hung = true,
		}, center, random)
		-- Flights go to and fro beside the hut, each from a landing to the next.
		local x = 3
		for flight = 0, flights do
			local high = ground + flight * Shell.Storey
			local way = if flight % 2 == 0 then 1 else -1
			if flight > 0 then
				-- The landing at the head of the last flight.
				local z = way * 1 * 2.1
				local at = CFrame.new(x - 0.4, high, z)
				Place.Piece(set, "floor/deck_a", at)
				Place.Collider(set, at * CFrame.new(0, -0.15, 0), Vector3.new(2, 0.3, 2))
				Place.Piece(set, "pier/rail", at * CFrame.new(0.95, 0, 0) * CFrame.Angles(0, math.pi / 2, 0))
				Place.Collider(set, at * CFrame.new(1, 0.5, 0), Vector3.new(0.1, 1, 2))
				Place.Piece(set, "pier/rail", at * CFrame.new(0, 0, way * 0.95) * CFrame.Angles(0, if way > 0 then 0 else math.pi, 0))
				Place.Collider(set, at * CFrame.new(0, 0.5, way), Vector3.new(2, 1, 0.1))
				for _, sx in { -0.9, 0.9 } do
					for _, sz in { -0.9, 0.9 } do
						local px, pz = x - 0.4 + sx, z + sz
						local foot = Place.Land(set, px, pz) - 0.3
						Place.Piece(set, "beam/timber", CFrame.new(px, foot, pz), { Stretch = Vector3.new(0.14, high - 0.1 - foot, 0.14) })
					end
				end
			end
			if flight < flights then
				local lane = x + (if way > 0 then 0.1 else -0.9)
				local at = CFrame.new(lane, high, way * 1.25) * CFrame.Angles(0, if way > 0 then 0 else math.pi, 0)
				Place.Piece(set, "foot/stair", at)
				Shell.Flight(set, at, 2.35)
				Place.Way(set, at * CFrame.new(0, 0, 0.5))
				Place.Way(set, at * CFrame.new(0, Shell.Storey, -2.75))
			end
		end
		if job.Interior then
			Things.Put(set, "prop/table", house.Base * CFrame.new(-0.6, floor, -1.2), { Looks = Materials.Dry })
			Things.Put(set, "camp/bedroll", house.Base * CFrame.new(-1.4, floor, 0.8))
			Things.Put(set, "prop/lantern", house.Base * CFrame.new(-0.9, floor + 0.76, -1.2))
			Things.Put(set, "prop/crate_small", house.Base * CFrame.new(0.4, floor, 1.5))
		end
		if job.Yard then
			Things.Stand(set, "prop/woodpile", -4.6, -1, math.pi / 2)
			Things.Stand(set, "prop/barrel", -4.4, 2, 0)
			Things.Stand(set, "camp/fire", -3.4, 4.4, 0)
		end
	end,
}

-- Two nights that became a winter.
Kinds.Camp = {
	Kind = "camp",
	Footprint = Vector2.new(10, 10),
	Door = door(4.6),
	Weight = 3,
	Make = function(job: Job)
		local set, random = job.Set, job.Random
		local side = if flip(random, 0.5) then 1 else -1
		Place.Way(set, CFrame.new(0, Place.Land(set, 0, 1.6), 1.6))
		Things.Stand(set, "camp/fire", 0, 0, random:NextNumber(0, 6))
		if flip(random, 0.7) then
			Things.Stand(set, "camp/spit", 0, 0, random:NextNumber(0, 3))
		end
		local shelters = { "camp/tent", "camp/tarp" }
		Things.Shuffle(random, shelters)
		local cloth = pick(random, { Color3.new(0.30, 0.28, 0.19), Color3.new(0.12, 0.17, 0.10), Color3.new(0.33, 0.20, 0.08), Color3.new(0.10, 0.14, 0.19) })
		set.Colors.Cloth = cloth
		-- Each looks at the fire.
		Things.Stand(set, shelters[1], side * 0.6, -3.2, random:NextNumber(-0.2, 0.2))
		Things.Stand(set, "camp/bedroll", side * 0.6, -2.9, random:NextNumber(-0.1, 0.1))
		if flip(random, 0.6) then
			Things.Stand(set, shelters[2], side * 3.4, 0.2, -side * math.pi / 2 + random:NextNumber(-0.3, 0.3))
			Things.Stand(set, "camp/bedroll", side * 3.4, 0.2, -side * math.pi / 2)
		else
			Things.Stand(set, "camp/hides", side * 3.4, 0.4, -side * 1.3)
		end
		Things.Stand(set, "prop/bench", -side * 1.5, 0.2, math.pi / 2 + random:NextNumber(-0.2, 0.2))
		Things.Stand(set, "prop/crate", -side * 2.9, -1.6, random:NextNumber(0, 6))
		Things.Stand(set, "prop/crate_small", -side * 2.3, -2.4, random:NextNumber(0, 6))
		Things.Stand(set, "prop/choppingblock", -side * 3.2, 1.8, random:NextNumber(0, 6))
		Things.Stand(set, "prop/bucket", 0.9, 0.9, 0)
		Things.Stand(set, "prop/lantern", -side * 2.9, -0.6, 0)
	end,
}

Kinds.WaterTower = {
	Kind = "work",
	Footprint = Vector2.new(6, 6),
	Body = Rect.new(-2, -2, 2, 2.2),
	Door = door(3),
	Weight = 1,
	Make = function(job: Job)
		local set, random = job.Set, job.Random
		Works.Tank(set, CFrame.new(0, Place.Land(set, 0, 0), 0), random:NextNumber(4.6, 6.4))
		if job.Yard then
			Things.Stand(set, "yard/trough", 1.9, 2.2, 0.1)
			Things.Stand(set, "prop/bucket", 0.9, 2.5, 0)
		end
	end,
}

-- A boat that came ashore for good.
Kinds.Wreck = {
	Kind = "sea",
	Footprint = Vector2.new(9, 13),
	Door = door(6),
	Weight = 1,
	Shore = true,
	Make = function(job: Job)
		local set, random = job.Set, job.Random
		Things.Stand(set, "shore/wreck", 0, 0, random:NextNumber(-0.5, 0.5), { Sink = random:NextNumber(0.05, 0.3) })
		Things.Stand(set, "shore/net_pile", 2.6, 1.6, random:NextNumber(0, 6))
		Things.Stand(set, "shore/buoy", -2.4, 3, 0)
		Things.Stand(set, "prop/crate_open", 2.4, -2.4, random:NextNumber(0, 6), { Sink = 0.12 })
	end,
}

-- Lies on a beach and is tilted as that is, `sink` metres in the sand. What would lie in the sea is left out.
local function beached(set: Place.Set, asset: string, x: number, z: number, turn: number, sink: number?, options: Things.Options?, tilt: CFrame?): boolean
	local y = Place.Land(set, x, z)
	if set.Frame.Y + y < 0.25 and not asset:find("^rock/") then
		return false
	end
	local slope = Vector3.new(Place.Land(set, x - 0.8, z) - Place.Land(set, x + 0.8, z), 1.6, Place.Land(set, x, z - 0.8) - Place.Land(set, x, z + 0.8)).Unit
	local flat = Vector3.new(math.cos(turn), 0, -math.sin(turn))
	local frame = CFrame.fromMatrix(Vector3.new(x, y - (sink or 0), z), (flat - slope * flat:Dot(slope)).Unit, slope)
	Things.Put(set, asset, frame * (tilt or CFrame.identity), options)
	return true
end

type Lay = (asset: string, x: number, z: number, turn: number, sink: number?, options: Things.Options?, tilt: CFrame?) -> boolean
type Scene = (lay: Lay, random: Random, side: number) -> ()

local function sway(random: Random, most: number): number
	return random:NextNumber(-most, most)
end

-- What somebody who comes ashore finds beside them, 3 to 9 metres ahead on the side of +X. `lay` mirrors it, and a turn or a
-- lean to the side goes with `side`. Each is one thing that is seen first, and what belongs to it.
local ASHORE: { Scene } = {
	-- The boat they came in: half full of sand, on its bilge, its bow to the picture.
	function(lay: Lay, random: Random, side: number)
		lay("shore/rowboat", 3.7 + sway(random, 0.3), -7.2 + sway(random, 0.4), side * (0.12 + sway(random, 0.5)), 0.17, { Color = pick(random, COATS) }, CFrame.Angles(0, 0, side * 0.3))
		lay("shore/oars", 3.2, -4.4, side * -0.9 + sway(random, 0.2), 0, nil, CFrame.new(0, -0.41, 0) * CFrame.Angles(-1.37, 0, 0))
		lay("shore/rope", 2.0 + sway(random, 0.2), -8.4, random:NextNumber(0, 6), 0.02)
		lay("strand/crate_broken", 2.3 + sway(random, 0.2), -4.7, side * -0.7 + sway(random, 0.3), 0.04)
		lay("prop/crate_open", 6.4, -4.6 + sway(random, 0.3), 0.6 + sway(random, 0.3), 0.14, nil, CFrame.Angles(0.10, 0, 0.13))
		lay("shore/net_pile", 6.2, -8.8 + sway(random, 0.4), random:NextNumber(0, 6), 0.05)
		lay("shore/buoy", 5.0, -5.6, 0.4, 0.05, nil, CFrame.new(0, 0.2, 0) * CFrame.Angles(1.25, 0, 0))
		lay("shore/buoy", 5.7, -6.1 + sway(random, 0.2), 2.1, 0.08, nil, CFrame.new(0, 0.24, 0) * CFrame.Angles(1.4, 0, 0.2))
		lay("shore/pot", 7.0, -6.6, 0.5 + sway(random, 0.3), 0.06, nil, CFrame.Angles(0.2, 0, 0.1))
		lay("prop/barrel", 7.6, -10.4, side * 0.4, 0.2, nil, CFrame.new(0, 0.36, 0) * CFrame.Angles(math.pi / 2, 0, 0))
	end,
	-- A boat turned over for a roof, and what is left of the nights somebody spent there.
	function(lay: Lay, random: Random, side: number)
		-- Seen from the bow and the side at once, or it is a wall of boards.
		local turn = side * (math.pi - 0.62 + sway(random, 0.2))
		lay("shore/hull", 5.2 + sway(random, 0.2), -7.9, turn, -0.12, { Color = pick(random, COATS) }, CFrame.Angles(0, 0, side * 0.2))
		lay("camp/fire", 3.1 + sway(random, 0.2), -5.3, random:NextNumber(0, 6), 0.03)
		lay("strand/drift_log", 4.9, -4.5 + sway(random, 0.2), side * -0.35 + sway(random, 0.15), 0.06)
		lay("camp/bedroll", 5.9, -6.1, side * (1.1 + sway(random, 0.2)), 0.02)
		lay("prop/bucket", 2.3 + sway(random, 0.2), -6.6, random:NextNumber(0, 6), 0.05, nil, CFrame.Angles(0.1, 0, 0.08))
		lay("prop/crate", 7.3, -5.4, 0.5 + sway(random, 0.4), 0.05)
		lay("tool/tin", 3.9, -5.7, 0, 0.01)
		lay("tool/tin", 3.7, -4.7, 1, 0.01, nil, CFrame.new(0, 0.04, 0) * CFrame.Angles(math.pi / 2, 0, 0.6))
		lay("shore/oars", 7.6, -8.2, side * 0.7, 0, nil, CFrame.new(0, -0.41, 0) * CFrame.Angles(-1.37, 0, 0))
		lay("strand/drift_branch", 2.6, -3.6, side * 0.4 + sway(random, 0.4), 0.03)
	end,
	-- A fishing boat that a storm threw up, over on her side, with the sand up to her deck.
	function(lay: Lay, random: Random, side: number)
		lay("shore/smack", 6.2 + sway(random, 0.3), -11.6 + sway(random, 0.4), side * (0.75 + sway(random, 0.25)), 0.34, { Color = pick(random, COATS) }, CFrame.Angles(0.05, 0, side * -0.52))
		lay("shore/anchor", 2.6 + sway(random, 0.2), -6.2, side * -0.5 + sway(random, 0.3), 0.03, nil, CFrame.Angles(0, 0, 0.12))
		lay("shore/rope", 3.5, -7.4, random:NextNumber(0, 6), 0.02)
		lay("shore/net_pile", 4.7, -6.3 + sway(random, 0.3), random:NextNumber(0, 6), 0.05)
		lay("shore/pots", 7.2, -6.2, 0.4 + sway(random, 0.3), 0.1, nil, CFrame.Angles(0.06, 0, 0.1))
		lay("shore/buoy", 3.4, -4.5, 0.4, 0.06, nil, CFrame.new(0, 0.22, 0) * CFrame.Angles(1.3, 0, 0))
		lay("strand/crate_broken", 5.6, -4.3, side * 0.7 + sway(random, 0.3), 0.05)
		lay("prop/barrel", 2.2, -9.4, side * 1.1, 0.24, nil, CFrame.new(0, 0.36, 0) * CFrame.Angles(math.pi / 2, 0, 0))
	end,
	-- A raft: logs side by side, boards across them, a barrel for a float. It has come far enough.
	function(lay: Lay, random: Random, side: number)
		local x, z, turn = 4.4 + sway(random, 0.2), -6.7 + sway(random, 0.3), side * (0.35 + sway(random, 0.25))
		local function on(right: number, ahead: number): (number, number)
			local cos, sin = math.cos(turn * side), math.sin(turn * side)
			return x + right * cos + ahead * sin, z - right * sin + ahead * cos
		end
		for log = -2, 2 do
			local px, pz = on(sway(random, 0.15), log * 0.4)
			lay("strand/drift_log", px, pz, turn + (if log % 2 == 0 then 0 else math.pi) + sway(random, 0.03), 0.10, { Stretch = Vector3.new(1, 0.8, 1) })
		end
		for board = -1, 1 do
			local px, pz = on(board * 0.95, 0)
			lay("strand/plank", px, pz, turn + math.pi / 2 + sway(random, 0.05), -0.22)
		end
		local bx, bz = on(-2.3, 0.2)
		lay("prop/barrel", bx, bz, turn, 0.16, nil, CFrame.new(0, 0.36, 0) * CFrame.Angles(math.pi / 2, 0, 0))
		local sx, sz = on(0.5, 0.1)
		lay("prop/sacks", sx, sz, turn + 0.4, -0.27)
		local rx, rz = on(-0.9, 0.3)
		lay("shore/rope", rx, rz, random:NextNumber(0, 6), -0.27)
		lay("shore/oars", 2.4, -4.1, side * -0.8 + sway(random, 0.2), 0, nil, CFrame.new(0, -0.41, 0) * CFrame.Angles(-1.37, 0, 0))
		lay("prop/drum", 7.6, -8.6, 0, 0.16, nil, CFrame.new(0, 0.32, 0) * CFrame.Angles(1.45, 0, 0.3))
		lay("prop/bucket", 5.9, -4.5, 0, 0.06, nil, CFrame.new(0, 0.14, 0) * CFrame.Angles(1.35, 0, 0))
		lay("prop/crate_small", 7.0, -6.0, 0.7 + sway(random, 0.4), 0.09, nil, CFrame.Angles(0.08, 0, 0.1))
	end,
	-- The ribs of a boat that has lain here for years, and the cargo of one that has not.
	function(lay: Lay, random: Random, side: number)
		lay("shore/wreck", 6.0 + sway(random, 0.3), -10.8 + sway(random, 0.4), side * (0.55 + sway(random, 0.3)), 0.38, nil, CFrame.Angles(0.04, 0, side * 0.16))
		lay("prop/chest", 3.3 + sway(random, 0.2), -5.6, side * 0.5 + sway(random, 0.3), 0.12, nil, CFrame.Angles(0.12, 0, 0.1))
		lay("prop/barrel", 4.6, -4.7, side * -0.5, 0.2, nil, CFrame.new(0, 0.36, 0) * CFrame.Angles(math.pi / 2, 0, 0))
		lay("prop/barrel", 5.6, -5.7 + sway(random, 0.2), 0, 0.18, nil, CFrame.Angles(0.16, 0, 0.1))
		lay("prop/crate", 4.4, -6.7, 0.6 + sway(random, 0.3), 0.14, nil, CFrame.Angles(0.1, 0, -0.12))
		lay("prop/crate_open", 6.9, -5.0, 0.3 + sway(random, 0.4), 0.12, nil, CFrame.Angles(-0.08, 0, 0.12))
		lay("prop/sacks", 2.4, -7.4 + sway(random, 0.2), random:NextNumber(0, 6), 0.05)
		lay("shore/rope", 2.9, -8.9, random:NextNumber(0, 6), 0.02)
		lay("strand/crate_broken", 2.5, -4.1, side * -0.7 + sway(random, 0.3), 0.04)
	end,
}

-- What the sea has left where somebody comes ashore, set as a picture is: they stand at the frame and look along -Z over it.
-- The middle stays open to walk. The seed chooses the scene, its side where the beach is wide enough on both, and which stones,
-- boards and wood lie round it.
Kinds.Landing = {
	Kind = "sea",
	Footprint = Vector2.new(16, 20),
	Door = door(1),
	Weight = 0,
	Shore = true,
	Make = function(job: Job)
		local set, random = job.Set, job.Random
		local side = if Place.Land(set, 5, -6) >= Place.Land(set, -5, -6) then 1 else -1
		local drawn = random:NextInteger(1, #ASHORE)
		-- On the side of the sea there has to be dry sand for all of it.
		local narrow = math.huge
		for _, z in { -4, -8, -11 } do
			narrow = math.min(narrow, set.Frame.Y / set.Scale + Place.Land(set, -7 * side, z))
		end
		-- And where the land begins, high grass would hide it.
		local high = set.Frame.Y / set.Scale + math.max(Place.Land(set, 4.5 * side, -7), Place.Land(set, 6.5 * side, -5))
		if (flip(random, 0.5) or high > 1.75) and narrow > 0.6 then
			side = -side
		elseif high > 1.75 and (drawn == 2 or drawn == 4) then
			-- No sand on the other side either, and those two are low: the fishing boat stands over the grass.
			drawn = 3
		end
		local function lay(asset: string, x: number, z: number, turn: number, sink: number?, options: Things.Options?, tilt: CFrame?): boolean
			return beached(set, asset, x * side, z, turn, sink, options, tilt)
		end
		ASHORE[drawn](lay, random, side)
		-- Boards, each where the sand is.
		for _ = 1, random:NextInteger(2, 5) do
			lay("strand/plank", random:NextNumber(1.0, 3.2), random:NextNumber(-5.6, -3.4), random:NextNumber(0, 6), 0.004)
		end
		-- Across from it a whole tree or a log, with what caught in its roots, or bare stones.
		local wood = random:NextNumber()
		local at, slant = -6.6 + sway(random, 1.2), side * (if flip(random, 0.5) then 1 else -0.7) + sway(random, 0.25)
		if wood < 0.55 then
			if not lay("strand/drift_tree", -4.3 + sway(random, 0.2), at, slant, 0.20) then
				lay("strand/drift_log", -3.2, -6 + sway(random, 0.2), slant, 0.12)
			end
		elseif wood < 0.8 then
			lay("strand/drift_log", -3.7, at, slant, 0.10)
			lay("strand/drift_log", -4.8, at - 1.5, slant + 0.5, 0.14)
		end
		lay("strand/drift_branch", -2.3 + sway(random, 0.4), -10.2 + sway(random, 0.8), side * 0.9 + sway(random, 0.9), 0.04)
		lay("strand/sticks", -2.5 + sway(random, 0.6), -3.3, sway(random, 1.5), 0.01)
		lay("strand/sticks", 0.8, -11.5 + sway(random, 0.6), sway(random, 1.5), 0.01)
		-- Stones frame both sides.
		for _, spot in { { -8.2, -9.5, 0.34 }, { -7.4, -5.6, 0.24 }, { -9.6, -6.8, 0.4 }, { 10.2, -7.6, 0.4 }, { 9.4, -4.4, 0.24 }, { 11.2, -11.4, 0.4 } } do
			if flip(random, 0.8) then
				lay(`rock/boulder_{random:NextInteger(1, 5)}`, spot[1] + sway(random, 0.7), spot[2] + sway(random, 1), random:NextNumber(0, 6), spot[3])
			end
		end
		for _ = 1, 7 do
			local out = if flip(random, 0.6) then -random:NextNumber(3.6, 9.2) else random:NextNumber(3.6, 9)
			lay(if flip(random, 0.5) then "strand/cobbles_a" else "strand/cobbles_b", out, random:NextNumber(-12, -3.6), random:NextNumber(0, 6), 0.03)
		end
		for _ = 1, 16 do
			lay(if flip(random, 0.5) then "strand/pebbles_a" else "strand/pebbles_b", random:NextNumber(-7, 6), random:NextNumber(-11, -2.2), random:NextNumber(0, 6), 0.008)
		end
		lay("strand/wrack_a", -1.0 + sway(random, 0.6), -4.4 + sway(random, 0.6), side * 0.5 + sway(random, 0.6), 0.012)
		lay("strand/wrack_b", -2.8 + sway(random, 0.5), -8.8 + sway(random, 0.6), side * 0.8 + sway(random, 0.5), 0.02)
		if flip(random, 0.6) then
			lay("strand/wrack_b", 1.6 + sway(random, 0.5), -10.2, side * 0.4 + sway(random, 0.5), 0.02)
		end
	end,
}

-- Ways over water. ------------------------------------------------------------------------------------

-- From the shore at the middle of its lot's +Z edge out along -Z. Its deck is at the height of the frame it is given.
Kinds.Pier = {
	Kind = "pier",
	Footprint = Vector2.new(8, 24),
	Door = door(12),
	Weight = 2,
	Shore = true,
	Make = function(job: Job)
		local random = job.Random
		local drawn = random:NextInteger(6, 10) * 2
		local long = job.Length or drawn
		Works.Pier(job.Set, CFrame.new(0, 0, 12), long - (if long >= 12 then 4 else 0), if long >= 20 or flip(random, 0.3) then 4 else 2, job.Depth or 3.5, job.Decay, random, long >= 12, true)
		if job.Yard and long >= 20 then
			Works.Quay(job.Set, 12 - long, random, COATS, beached)
		end
	end,
}

-- Along Z, with the middle of its deck at the frame it is given. `Length` is the gap from bank to bank.
Kinds.Bridge = {
	Kind = "bridge",
	Footprint = Vector2.new(4.6, 12),
	Door = door(6),
	Weight = 0,
	Make = function(job: Job)
		Works.Bridge(job.Set, CFrame.new(), math.clamp(job.Length or 11, 3, 40), job.Depth or 3.5, job.Decay * 0.6, job.Random)
	end,
}

return Kinds
