--!strict
-- Puts the shell of a house together from bays of 2 by 2 metres: footings, floors, walls, gables, roof, windows, doors,
-- stairs, and the unseen boxes one walks on and bumps into.
--
-- A house has its ridge along X and its gables at both ends. `Base` turns and moves it, so a house that shows its gable to
-- the road is the same house turned. Its floor lies `Floor` metres over the ground at Y = 0.

local Materials = require(script.Parent.Materials)
local Place = require(script.Parent.Place)

export type Side = "Front" | "Back" | "Right" | "Left"

export type Plan = {
	Bays: number, -- along the ridge
	Depth: number, -- metres across it: 4, 6 or 8
	Storeys: number,
	Floor: number,
	Walls: string, -- "lap", "plank", "log" or "stone"
	Cover: string, -- "shake" or "sheet"
	Lining: string?, -- "plank" or "plaster" on the inside, else one sees the frame
	Decay: number, -- 0 for kept up, 1 for falling in
	Coat: Color3?,
	Trim: Color3?,
	-- What a bay of a wall is, by side and storey: "Front1" = { "a", "door", "window" } from the left as one looks at it
	-- from outside. A bay nobody names is a plain wall. "gate" takes two bays, "none" leaves the bay out.
	Openings: { [string]: { string } },
	GableWindow: boolean?,
	Loft: boolean?, -- a floor at the top of the walls
	Stair: number?, -- the bay from the left that holds the stair, for houses 6 m deep or more
	Roofless: boolean?,
	Ragged: boolean?, -- the walls of a ruin
	Doors: string?, -- "plank" or "panel"
	Door: Color3?, -- the colour of the leaves, else the trim's
	NoFloor: boolean?,
	Hall: boolean?, -- no upper floors, however high the walls
	LoftBays: number?, -- the upper floors reach over so many bays from the left only
	Joined: Side?, -- the end that stands against another house: no wall, gable or verge there
	Hung: boolean?, -- something else carries it: no footings
	Pitch: number?, -- times steeper than the others, for a steeple
}

export type House = {
	Set: Place.Set,
	Plan: Plan,
	Base: CFrame,
	Random: Random,
	Wide: number, -- metres along X
	Top: number, -- of the walls
	Stairs: { CFrame }, -- the foot of each flight, which climbs to -Z
	Lantern: boolean?, -- hangs by a door already
}

local BAY, STOREY, RISE = 2, 2.6, 0.9
local SLOPE = math.atan(RISE)
local TURN = { Front = 0, Right = math.pi / 2, Back = math.pi, Left = -math.pi / 2 }
local SIDES: { Side } = { "Front", "Right", "Back", "Left" }

local Shell = {}
Shell.Bay, Shell.Storey, Shell.Rise = BAY, STOREY, RISE

local function flip(random: Random, chance: number): boolean
	return random:NextNumber() < chance
end

-- The frame of a bay's wall: X along it to the right as one looks from outside, +Z outwards.
function Shell.WallFrame(house: House, side: Side, along: number, high: number): CFrame
	local plan = house.Plan
	local out = if side == "Front" or side == "Back" then plan.Depth / 2 else house.Wide / 2
	return house.Base * CFrame.Angles(0, TURN[side], 0) * CFrame.new(along, high, out)
end

function Shell.SideLength(house: House, side: Side): number
	return if side == "Front" or side == "Back" then house.Wide else house.Plan.Depth
end

local function openingOf(plan: Plan, side: Side, storey: number, bay: number): string?
	local row = plan.Openings[`{side}{storey}`]
	return row and row[bay]
end

local function window(house: House, frame: CFrame)
	local plan, random, set = house.Plan, house.Random, house.Set
	local form
	if plan.Walls == "stone" then
		form = if flip(random, plan.Decay) then "window/deep_broken" else "window/deep"
	else
		local state = random:NextNumber()
		form = if state < plan.Decay * 0.35
			then "window/boarded"
			elseif state < plan.Decay * 0.9 then "window/broken"
			else "window/whole"
	end
	local trim: Place.Options = { Color = plan.Trim }
	Place.Piece(set, form, frame, trim)
	if plan.Walls == "lap" and form ~= "window/boarded" and house.Random:NextNumber() < 0.55 then
		-- Shutters lie open against the wall. One in a while has gone, or hangs.
		for _, way in { -1, 1 } do
			if not flip(random, plan.Decay * 0.5) then
				local hang = if flip(random, plan.Decay * 0.3) then random:NextNumber(0.06, 0.16) else 0
				local at = frame * CFrame.new(way * 0.55, 0.95, 0.035)
				local turned = if way > 0 then CFrame.Angles(0, -0.05, -hang) else CFrame.new(-0.46, 0, 0) * CFrame.Angles(0, 0.05, hang)
				Place.Piece(set, "window/shutter", at * turned, trim)
			end
		end
	end
end

-- A lantern on a hook beside a door, on the side of the hinge.
local function lantern(house: House, frame: CFrame)
	local set = house.Set
	local hook = frame * CFrame.new(-0.78, 1.98, 0.03)
	Place.Piece(set, "prop/hook", hook, { Far = 90 })
	local hand = hook * CFrame.new(0, -0.01, 0.235)
	Place.Piece(set, "tool/lantern", hand, { Far = 160 })
	Place.Lamp(set, hand * CFrame.new(0, -0.229, 0), "door")
end

local function door(house: House, frame: CFrame, storey: number)
	local plan, random, set = house.Plan, house.Random, house.Set
	local deep = plan.Walls == "stone"
	if set.Lit and not house.Lantern and storey == 1 then
		house.Lantern = true
		lantern(house, frame)
	end
	Place.Piece(set, if deep then "door/frame_deep" else "door/frame", frame, { Color = plan.Trim })
	if flip(random, plan.Decay * 0.35) then
		return
	end
	local leaf = if plan.Doors == "panel" then "door/panel" elseif flip(random, plan.Decay * 0.5) then "door/plank_broken" else "door/plank"
	-- It stands open inwards, wide enough to walk past.
	local open = random:NextNumber(1.45, 1.95)
	local hinge = frame * CFrame.new(-0.45, 0.01, if deep then -0.28 else -0.08)
	Place.Piece(set, leaf, hinge * CFrame.Angles(0, open, 0), { Color = plan.Door or plan.Trim })
end

local function wall(house: House, side: Side, storey: number)
	local plan, random, set = house.Plan, house.Random, house.Set
	local bays = Shell.SideLength(house, side) / BAY
	local high = plan.Floor + (storey - 1) * STOREY
	local thick = if plan.Walls == "stone" then 0.5 elseif plan.Walls == "log" then 0.28 else 0.16
	-- A run of wall without a way through is one box.
	local begun: number? = nil
	local function close(stop: number)
		if begun and stop - begun > 0.05 then
			local tall = if plan.Ragged then 1.4 else STOREY
			local at = Shell.WallFrame(house, side, (begun + stop) / 2, high + tall / 2)
			Place.Collider(set, at * CFrame.new(0, 0, -thick / 2 + 0.03), Vector3.new(stop - begun, tall, thick))
		end
		begun = nil
	end
	local start = -bays * BAY / 2
	begun = start
	local skip = false
	for bay = 1, bays do
		local along = start + (bay - 0.5) * BAY
		if skip then
			skip = false
			continue
		end
		local form = openingOf(plan, side, storey, bay) or "a"
		local frame = Shell.WallFrame(house, side, along, high)
		if form == "none" then
			close(along - 1)
			begun = along + 1
			continue
		elseif form == "gate" then
			-- Over two bays, with its middle between them.
			local middle = Shell.WallFrame(house, side, along + 1, high)
			Place.Piece(set, "wall/gate_4", middle, { Color = plan.Coat })
			for _, way in { -1, 1 } do
				if not flip(random, plan.Decay * 0.25) then
					local open = random:NextNumber(1.9, 2.7)
					local hinge = middle * CFrame.new(way * 1.42, 0, 0.06)
					local leaf = if way < 0 then CFrame.Angles(0, -open, 0) else CFrame.Angles(0, open - math.pi, 0)
					Place.Piece(set, "door/barn", hinge * leaf, { Color = plan.Door or plan.Trim, Stretch = Vector3.new(1.42, 1, 1) })
				end
			end
			close(along - 0.4)
			begun = along + 2.4
			Place.Collider(set, middle * CFrame.new(0, 2.5, -0.05), Vector3.new(2.8, 0.2, 0.16))
			skip = true
			continue
		end
		if form == "a" then
			form = if plan.Ragged and flip(random, 0.55) or flip(random, plan.Decay * 0.28) then "broken" elseif flip(random, 0.5) then "b" else "a"
		elseif form == "whole" then
			form = "a"
		end
		Place.Piece(set, `wall/{plan.Walls}_{form}`, frame, { Color = plan.Coat, Foot = storey == 1 and not plan.Hung })
		if plan.Lining and form ~= "broken" then
			Place.Piece(set, `lining/{plan.Lining}_{if form == "b" then "a" else form}`, frame, { Looks = { Wood = "WoodDry", Mortar = "Plaster" } })
		end
		if form == "window" and not plan.Ragged then
			window(house, frame)
		elseif form == "door" then
			if not plan.Ragged then
				door(house, frame, storey)
			end
			close(along - 0.5)
			begun = along + 0.5
			Place.Collider(set, frame * CFrame.new(0, (2.05 + STOREY) / 2, -thick / 2 + 0.03), Vector3.new(1, STOREY - 2.05, thick))
		end
	end
	close(-start)
end

local function floors(house: House)
	local plan, random, set = house.Plan, house.Random, house.Set
	local rows = plan.Depth / BAY
	local dry: Place.Options = { Looks = Materials.Dry }
	local function level(high: number, asset: string, thick: number, upper: boolean)
		local bays = if upper and plan.LoftBays then plan.LoftBays else plan.Bays
		for bay = 1, bays do
			local x = -house.Wide / 2 + (bay - 0.5) * BAY
			local open = upper and plan.Stair == bay
			for row = 1, rows do
				local z = -plan.Depth / 2 + (row - 0.5) * BAY
				-- The stair climbs from the front to the back through the middle of its bay.
				if not (open and math.abs(z) < 1.5) then
					local broken = flip(random, plan.Decay * (if upper then 0.18 else 0.08))
					Place.Piece(set, if broken then "floor/room_broken" else asset, house.Base * CFrame.new(x, high, z), if plan.Roofless then nil else dry)
				end
			end
			if open then
				local rim = plan.Depth / 2 - 1
				for _, way in { -1, 1 } do
					Place.Collider(set, house.Base * CFrame.new(x, high - thick / 2, way * (1 + rim / 2)), Vector3.new(BAY, thick, rim))
				end
			end
		end
		if upper and plan.Stair then
			local left, right = (plan.Stair - 1) * BAY, (bays - plan.Stair) * BAY
			local hole = -house.Wide / 2 + plan.Stair * BAY
			for _, side in { { left, -house.Wide / 2 + left / 2 }, { right, hole + right / 2 } } do
				if side[1] > 0 then
					Place.Collider(set, house.Base * CFrame.new(side[2], high - thick / 2, 0), Vector3.new(side[1], thick, plan.Depth))
				end
			end
		else
			local wide = bays * BAY
			Place.Collider(set, house.Base * CFrame.new((wide - house.Wide) / 2, high - thick / 2, 0), Vector3.new(wide, thick, plan.Depth))
		end
	end
	if not plan.NoFloor then
		level(plan.Floor, "floor/room_a", 0.2, false)
	end
	local last = if plan.Hall and not plan.LoftBays then 1 else plan.Storeys + (if plan.Loft then 1 else 0)
	for storey = 2, last do
		level(plan.Floor + (storey - 1) * STOREY, "floor/loft", 0.2, true)
	end
	if plan.Stair then
		local x = -house.Wide / 2 + (plan.Stair - 0.5) * BAY
		for storey = 1, last - 1 do
			local foot = house.Base * CFrame.new(x, plan.Floor + (storey - 1) * STOREY, 1.25)
			Place.Piece(set, "foot/stair", foot, dry)
			Shell.Flight(set, foot, 2.25)
			table.insert(house.Stairs, foot)
		end
	end
end

-- The slope over a flight of stairs whose foot is at `foot`. It ends `reach` metres on, at the edge of the floor above.
function Shell.Flight(set: Place.Set, foot: CFrame, reach: number)
	Shell.Ramp(set, foot * CFrame.new(0, 0, 0.25), foot * CFrame.new(0, STOREY, -reach), 0.95)
end

-- An unseen slope from one place to another, for stairs: people walk on it and not on the steps.
function Shell.Ramp(set: Place.Set, from: CFrame, to: CFrame, wide: number, step: string?)
	local a, b = from.Position, to.Position
	local long = (b - a).Magnitude
	local along = CFrame.lookAt(a, b, Vector3.yAxis)
	-- It ends where it should at its head, or a foot would catch on its edge, and goes on into the ground below.
	Place.Collider(set, along * CFrame.new(0, -0.1, -long / 2 + 0.05), Vector3.new(wide, 0.2, long + 0.1), "Ramp", step)
end

-- How far the land lies under the floor at a place of the house, in metres.
local function below(house: House, at: CFrame): number
	return at.Y - Place.Land(house.Set, at.X, at.Z)
end

local function footings(house: House)
	local plan, random, set = house.Plan, house.Random, house.Set
	local low: Place.Options = { Looks = { Stone = "StoneLow" } }
	local stone = plan.Walls == "stone" or plan.Floor < 0.75
	local deepest = plan.Floor
	-- A course of stones is a metre high; on a slope there are more of them.
	local function courses(asset: string, at: CFrame)
		local deep = below(house, at)
		deepest = math.max(deepest, deep)
		for course = 0, math.clamp(math.ceil((deep - 0.95) / 1.02), 0, 5) do
			Place.Piece(set, asset, at * CFrame.new(0, -course * 1.02, 0), low)
		end
	end
	for _, side in SIDES do
		if side == plan.Joined then
			continue
		end
		local bays = Shell.SideLength(house, side) / BAY
		for bay = 1, bays do
			local along = -bays * BAY / 2 + (bay - 0.5) * BAY
			if stone then
				courses("foot/stone", Shell.WallFrame(house, side, along, plan.Floor))
			else
				local at = Shell.WallFrame(house, side, along - 1, plan.Floor) * CFrame.new(0, 0, -0.12)
				local deep = below(house, at)
				Place.Piece(set, "foot/pile", at * CFrame.Angles(0, random:NextNumber(0, 6), 0), { Looks = low.Looks, Stretch = Vector3.new(1, math.max(1, (deep + 0.3) / 1.5), 1) })
			end
		end
		if stone then
			local x, z = Shell.SideLength(house, side) / 2, (if side == "Front" or side == "Back" then plan.Depth else house.Wide) / 2
			courses("foot/corner", house.Base * CFrame.Angles(0, TURN[side], 0) * CFrame.new(x, plan.Floor, z))
		end
	end
	if stone and plan.Floor > 0.05 then
		-- It ends level with the boards of the floor, and a foot may meet either: only without boards does it sound like stone.
		local step = if plan.NoFloor then "Stone" else nil
		Place.Collider(set, house.Base * CFrame.new(0, plan.Floor - 0.1 - deepest / 2, 0), Vector3.new(house.Wide + 0.1, deepest + 0.2, plan.Depth + 0.1), nil, step)
	end
end

local function roof(house: House)
	local plan, random, set = house.Plan, house.Random, house.Set
	local run, top = plan.Depth / 2, house.Top
	-- A steeple wears the smallest slope, made narrower and steeper.
	local pitch = plan.Pitch or 1
	local kind = math.max(run, 2)
	local thin = Vector3.new(1, run / kind * pitch, run / kind)
	local slope = math.atan(RISE * pitch)
	local looks = if plan.Decay > 0.55 then { Shake = "ShakeMossy" } else {}
	local options: Place.Options = { Looks = looks, Color = plan.Trim, Stretch = thin }
	for _, back in { false, true } do
		local face = house.Base * CFrame.Angles(0, if back then math.pi else 0, 0)
		for bay = 1, plan.Bays do
			local x = -house.Wide / 2 + (bay - 0.5) * BAY
			local form = if flip(random, plan.Decay * 0.35) then "broken" elseif flip(random, 0.5) then "a" else "b"
			Place.Piece(set, `roof/{plan.Cover}_{kind}_{form}`, face * CFrame.new(x, top, run), options)
		end
		if plan.Joined ~= (if back then "Left" else "Right") then
			Place.Piece(set, `roof/{plan.Cover}_{kind}_right`, face * CFrame.new(house.Wide / 2, top, run), options)
		end
		if plan.Joined ~= (if back then "Right" else "Left") then
			Place.Piece(set, `roof/{plan.Cover}_{kind}_left`, face * CFrame.new(-house.Wide / 2, top, run), options)
		end
		local long = run / math.cos(slope) + 0.4
		local slab = face * CFrame.new(0, top, run) * CFrame.Angles(slope - math.pi / 2, 0, 0) * CFrame.new(0, long / 2 - 0.4, 0)
		Place.Collider(set, slab, Vector3.new(house.Wide + 0.5, long, 0.16), "Roof")
	end
	Place.Piece(set, `roof/{plan.Cover}_ridge`, house.Base * CFrame.new(0, top + run * RISE * pitch, 0), { Stretch = Vector3.new((house.Wide + 0.58) / 2, 1, 1), Looks = looks })
end

local function gables(house: House)
	local plan, set = house.Plan, house.Set
	-- Logs stop at the eaves: boards close the gable over them.
	local family = if plan.Walls == "log" then "plank" else plan.Walls
	for _, side in { "Right", "Left" } :: { Side } do
		if side == plan.Joined then
			continue
		end
		local depth = math.max(plan.Depth, 4)
		local pitch = plan.Pitch or 1
		local asset = `gable/{family}_{depth}`
		if plan.GableWindow and Place.Has(asset .. "_window") then
			asset ..= "_window"
		end
		local frame = Shell.WallFrame(house, side, 0, house.Top)
		Place.Piece(set, asset, frame, { Color = plan.Coat, Stretch = Vector3.new(plan.Depth / depth, plan.Depth / depth * pitch, 1) })
		if plan.GableWindow and (family == "lap" or family == "plank" and plan.Depth == 6) then
			Place.Piece(set, "window/loft", frame, { Color = plan.Trim })
		end
		local rise = plan.Depth / 2 * RISE * pitch
		for step = 0, 2 do
			local wide = plan.Depth * (1 - (step + 0.4) / 3)
			Place.Collider(set, frame * CFrame.new(0, rise * (step + 0.5) / 3, -0.1), Vector3.new(wide, rise / 3, 0.16))
		end
	end
end

-- Builds the whole shell and answers the house, for its rooms and its yard.
function Shell.Build(set: Place.Set, plan: Plan, base: CFrame, random: Random): House
	local house: House = {
		Set = set, Plan = plan, Base = base, Random = random, Wide = plan.Bays * BAY, Top = plan.Floor + plan.Storeys * STOREY, Stairs = {},
	}
	if not plan.Hung then
		footings(house)
	end
	floors(house)
	for storey = 1, plan.Storeys do
		for _, side in SIDES do
			if side ~= plan.Joined then
				wall(house, side, storey)
			end
		end
		for _, side in SIDES do
			-- The corner at the right end of this side: it belongs to the next side too.
			local other = SIDES[(table.find(SIDES, side) :: number) % 4 + 1]
			if side == plan.Joined or other == plan.Joined then
				continue
			end
			local x, z = Shell.SideLength(house, side) / 2, (if side == "Front" or side == "Back" then plan.Depth else house.Wide) / 2
			if not (plan.Ragged and flip(random, 0.5)) then
				Place.Piece(set, `corner/{plan.Walls}`, base * CFrame.Angles(0, TURN[side], 0) * CFrame.new(x, plan.Floor + (storey - 1) * STOREY, z), {
					Color = if plan.Walls == "lap" then plan.Trim else plan.Coat,
					Foot = storey == 1 and not plan.Hung,
				})
			end
		end
	end
	if not plan.Roofless then
		gables(house)
		roof(house)
		-- A truss at each second bay holds the walls together over a room without a loft.
		if not plan.Loft and plan.Depth >= 4 then
			for bay = 1, plan.Bays - 1 do
				Place.Piece(set, `beam/tie_{plan.Depth}`, base * CFrame.new(-house.Wide / 2 + bay * BAY, house.Top, 0) * CFrame.Angles(0, math.pi / 2, 0))
			end
		end
	end
	-- Whoever is in has a lamp on each floor.
	if not plan.Roofless then
		for storey = 1, if plan.Hall then 1 else plan.Storeys do
			Place.Lamp(set, base * CFrame.new(0, plan.Floor + (storey - 1) * STOREY + 1.8, 0), "room")
		end
	end
	return house
end

-- Marks the walk up the stairs of a house.
function Shell.Climb(house: House)
	for _, foot in house.Stairs do
		Place.Way(house.Set, foot * CFrame.new(0, 0, 0.7))
		Place.Way(house.Set, foot * CFrame.new(0, STOREY, -2.9))
	end
end

-- Steps from a door down to the land: their top at `at`, whose +Z they follow. Answers how far they reach.
function Shell.Steps(set: Place.Set, at: CFrame, stone: boolean?): number
	local far = at * CFrame.new(0, 0, 1.4)
	local high = math.clamp(at.Y - Place.Land(set, far.X, far.Z), 0.1, 4)
	local reach = 0
	local slab = stone and high < 0.75
	if slab then
		Place.Piece(set, "foot/step_stone", at * CFrame.new(0, 0, 0.05), { Looks = { Stone = "StoneLow" }, Stretch = Vector3.new(1, math.clamp(high / 0.6, 0.6, 1.25), 1) })
		reach = 1.15
	else
		local flights = math.ceil(high / 1.15)
		local each = high / flights
		local count = if each > 0.7 then 5 else 3
		for flight = 0, flights - 1 do
			Place.Piece(set, if count == 5 then "foot/steps_five" else "foot/steps", at * CFrame.new(0, -flight * each, 0.05 + reach), {
				Stretch = Vector3.new(1, each / (0.16 * (count + 1)), 1),
			})
			reach += count * 0.28 + 0.2
		end
	end
	Shell.Ramp(set, at * CFrame.new(0, -high - 0.05, reach + 0.15), at, 1.24, if slab then "Stone" else nil)
	return reach
end

-- A bridge of boards from the land up to a floor that has no steps, `wide` metres: its head at `at`, whose +Z it follows.
function Shell.Boards(set: Place.Set, at: CFrame, wide: number)
	local far = at * CFrame.new(0, 0, 1.5)
	local high = at.Y - Place.Land(set, far.X, far.Z)
	if high < 0.1 then
		return
	end
	local long = math.clamp(high * 3, 0.8, 6)
	local foot = at * CFrame.new(0, -high, long)
	local slope = CFrame.lookAt(foot.Position, at.Position)
	local whole = (at.Position - foot.Position).Magnitude
	local rows = math.ceil(whole / 2)
	for row = 1, rows do
		Place.Piece(set, "floor/deck_a", slope * CFrame.new(0, -0.01, -(row - 0.5) * whole / rows), { Stretch = Vector3.new(wide / 2, 0.6, whole / rows / 2) })
	end
	Shell.Ramp(set, foot, at, wide)
end

-- A porch of `bays` along the wall whose first bay's middle is at `at`, 2 m deep, under a low roof.
function Shell.Porch(house: House, at: CFrame, bays: number, gap: number, broken: boolean?)
	local plan, set, random = house.Plan, house.Set, house.Random
	local high = plan.Floor
	for bay = 0, bays - 1 do
		local form = if flip(random, plan.Decay * 0.4) then "floor/deck_broken" elseif flip(random, 0.5) then "floor/deck_a" else "floor/deck_b"
		Place.Piece(set, form, at * CFrame.new(bay * BAY, high - 0.02, 1.02) * CFrame.Angles(0, math.pi / 2, 0))
		-- The roof runs on from the wall at a third of the pitch.
		local slope = at * CFrame.new(bay * BAY, high + 2.17, 2.1) * CFrame.Angles(math.rad(16) - SLOPE, 0, 0)
		Place.Piece(set, `roof/{plan.Cover}_2_{if broken and bay == bays - 1 then "broken" else "a"}`, slope, { Stretch = Vector3.new(1, 0.8, 0.8) })
	end
	for post = 0, bays do
		local ends = post == 0 or post == bays
		local foot = at * CFrame.new(post * BAY - 1, high, 1.93)
		Place.Piece(set, if ends then "beam/post_end" else "beam/post_painted", foot * CFrame.Angles(0, if post == bays then math.pi else 0, 0), {
			Color = plan.Trim, Stretch = Vector3.new(1, 0.96, 1),
		})
		Place.Collider(set, foot * CFrame.new(0, 1.05, 0), Vector3.new(0.13, 2.1, 0.13))
		Place.Piece(set, "foot/pile", at * CFrame.new(post * BAY - 1, high - 0.1, 1.72), { Looks = { Stone = "StoneLow" } })
		if post < bays and post ~= gap then
			Place.Piece(set, "pier/rail", at * CFrame.new(post * BAY, high, 1.98))
			Place.Collider(set, at * CFrame.new(post * BAY, high + 0.5, 1.98), Vector3.new(BAY, 1, 0.12))
		end
	end
	local wide = bays * BAY
	-- The beam the posts carry, under the rafters.
	Place.Piece(set, "beam/plate", at * CFrame.new(wide / 2 - 1, high + 2.12, 1.93), { Stretch = Vector3.new(bays + 0.1, 1, 1) })
	Place.Collider(set, at * CFrame.new(wide / 2 - 1, high - 0.12, 1.02), Vector3.new(wide, 0.2, 2.1))
	Place.Collider(set, at * CFrame.new(wide / 2 - 1, high + 2.5, 1.1) * CFrame.Angles(math.rad(16), 0, 0), Vector3.new(wide, 0.12, 2.6), "Roof")
end

return Shell
