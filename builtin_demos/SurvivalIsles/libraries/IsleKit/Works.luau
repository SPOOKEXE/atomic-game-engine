--!strict
-- What people built that is not a house: piers, bridges, the lighthouse, masts, tanks and lookouts.

local Place = require(script.Parent.Place)
local Shell = require(script.Parent.Shell)
local Things = require(script.Parent.Things)

local Works = {}

local function flip(random: Random, chance: number): boolean
	return random:NextNumber() < chance
end

-- A pier from `at` along its -Z, its deck at the height of `at`, `wide` 2 or 4 metres. Piles reach the bed, which lies
-- `depth` under the deck at its far end.
function Works.Pier(set: Place.Set, at: CFrame, long: number, wide: number, depth: number, decay: number, random: Random, head: boolean?, walked: boolean?)
	local bays, rows = math.max(1, math.round(long / 2)), wide / 2
	local pile = if depth > 3.8 then "pier/pile_long" else "pier/pile"
	local rail = random:NextInteger(0, 2) -- none, left or right
	local function deck(x: number, z: number, whole: boolean?)
		local form = if not whole and flip(random, decay * 0.35) then "floor/deck_broken" elseif flip(random, 0.5) then "floor/deck_a" else "floor/deck_b"
		-- Its boards lie across the pier.
		Place.Piece(set, form, at * CFrame.new(x, 0, z))
	end
	local function bent(z: number, across: number, tall: boolean)
		for row = 0, across - 1 do
			Place.Piece(set, "pier/bent", at * CFrame.new(-across + 1 + row * 2, 0, z))
		end
		for post = 0, across do
			local edge = post == 0 or post == across
			local lean = CFrame.Angles(random:NextNumber(-0.02, 0.02), random:NextNumber(0, 6), random:NextNumber(-0.02, 0.02))
			-- Now and then a head stands tall enough to tie a boat to.
			local asset = if edge and tall then pile else "pier/pile_low"
			local reach = if asset == "pier/pile_low" and depth > 3.8 then depth / 3.8 else 1
			Place.Piece(set, asset, at * CFrame.new(-across + post * 2 + (if post == 0 then -0.14 elseif edge then 0.14 else 0), 0, z) * lean, { Stretch = Vector3.new(1, reach, 1) })
		end
	end
	for bay = 1, bays do
		local z = -(bay - 0.5) * 2
		for row = 0, rows - 1 do
			deck(-rows + 1 + row * 2, z, bay == 1)
		end
		bent(-bay * 2 + 0.12, rows, bay % 2 == 0 or bay == bays)
		if rail > 0 and bay < bays then
			local side = if rail == 1 then -1 else 1
			local form = if flip(random, decay * 0.5) then "pier/rail_broken" else "pier/rail"
			Place.Piece(set, form, at * CFrame.new(side * (rows - 0.06), 0, z) * CFrame.Angles(0, side * math.pi / 2, 0))
			Place.Collider(set, at * CFrame.new(side * rows, 0.5, z), Vector3.new(0.12, 1, 2))
		end
	end
	Place.Collider(set, at * CFrame.new(0, -0.15, -bays), Vector3.new(wide + 0.1, 0.3, bays * 2), "Deck")
	if walked then
		Place.Way(set, at * CFrame.new(0, 0, -1))
		Place.Way(set, at * CFrame.new(if rail == 2 then 0.35 else -0.35, 0, -bays * 2 + 0.5))
		if head then
			Place.Way(set, at * CFrame.new(0, 0, -bays * 2 - 1.5))
		end
	end
	if head then
		-- Its head is a deck across the end.
		local z = -bays * 2
		local across = rows + 2
		for row = 0, across - 1 do
			for deep = 0, 1 do
				deck(-across + 1 + row * 2, z - 1 - deep * 2)
			end
		end
		bent(z - 2, across, false)
		bent(z - 3.9, across, true)
		Place.Collider(set, at * CFrame.new(0, -0.15, z - 2), Vector3.new(across * 2 + 0.1, 0.3, 4), "Deck")
		Things.Put(set, "pier/ladder", at * CFrame.new(across - 1.2, 0, z - 4.05) * CFrame.Angles(0, math.pi, 0))
		for _, x in { -across + 0.6, across - 0.6 } do
			Things.Put(set, "pier/bollard", at * CFrame.new(x, 0, z - 3.6))
		end
		Things.Put(set, "pier/crane", at * CFrame.new(-across + 0.7, 0, z - 1.4) * CFrame.Angles(0, random:NextNumber(3.4, 4.4), 0))
		Things.Put(set, "shore/pots", at * CFrame.new(across - 1.2, 0, z - 1) * CFrame.Angles(0, random:NextNumber(-0.4, 0.4), 0))
		Things.Put(set, "prop/crate", at * CFrame.new(random:NextNumber(-0.6, 0.6), 0, z - 3.2) * CFrame.Angles(0, random:NextNumber(-0.6, 0.6), 0))
		Things.Put(set, "shore/rope", at * CFrame.new(-across + 1.2, 0, z - 3.3))
		-- For boats that come in late, at the corner where nobody steps ashore.
		Things.Put(set, "prop/lantern_post", at * CFrame.new(across - 0.25, 0, z - 0.3) * CFrame.Angles(0, -math.pi * 0.75, 0))
	else
		Things.Put(set, "pier/ladder", at * CFrame.new(rows * 0.4, 0, -bays * 2 - 0.05) * CFrame.Angles(0, math.pi, 0))
		Things.Put(set, "pier/bollard", at * CFrame.new(-rows + 0.35, 0, -bays * 2 + 0.4))
		Things.Put(set, "shore/pots", at * CFrame.new((if rail == 2 then -1 else 1) * (rows - 0.55), 0, -bays * 2 + 2.4) * CFrame.Angles(0, math.pi / 2, 0))
	end
end

type Beached = (set: Place.Set, asset: string, x: number, z: number, turn: number, sink: number?, options: Things.Options?, tilt: CFrame?) -> boolean

-- What makes a harbour of a pier along Z that ends at `head`: boats at their moorings, others drawn up beside its foot, and
-- the gear of those who sailed them. Boats lie only where the sea is deep enough for them.
function Works.Quay(set: Place.Set, head: number, random: Random, coats: { Color3 }, beached: Beached)
	local sea = -set.Frame.Y / set.Scale
	local function sway(most: number): number
		return random:NextNumber(-most, most)
	end
	local function coat(): Color3
		return coats[random:NextInteger(1, #coats)]
	end
	local function deep(x: number, z: number): number
		return sea - Place.Land(set, x, z)
	end
	-- A box that stops a body, and what may be found in it, stay where they are while the boat rocks.
	local function float(at: CFrame, assets: { string }, box: Vector3): number
		Place.Collider(set, at * CFrame.new(0, box.Y / 2, 0), box, "Thing")
		Place.Loot(set, at * CFrame.new(0, box.Y, 0), "boat")
		return Place.Float(set, at, assets, coat())
	end
	local function smack(x: number, z: number, turn: number): (number?, CFrame)
		local at = CFrame.new(x, sea - 0.5, z) * CFrame.Angles(0, turn, sway(0.03))
		if deep(x, z) < 1 then
			return nil, at
		end
		return float(at, { "shore/smack" }, Vector3.new(2.3, 1.1, 7)), at
	end
	-- Under canvas, so that no sea stands in them.
	local function dinghy(x: number, z: number, turn: number): (number?, CFrame)
		local at = CFrame.new(x, sea - 0.13, z) * CFrame.Angles(sway(0.02), turn, sway(0.05))
		if deep(x, z) < 0.5 then
			return nil, at
		end
		return float(at, { "shore/rowboat", "shore/boat_cover" }, Vector3.new(1.4, 0.85, 4)), at
	end

	-- One across the end of the pier, with her lines on its bollards.
	local along = if random:NextNumber() < 0.5 then 1 else -1
	local first, alongside = smack(0, head - 1.85, along * math.pi / 2)
	if first then
		for _, side in { -1, 1 } do
			Place.Line(set, first, alongside, Vector3.new(-along * 1.0, 1.3, -along * side * 2.9), Vector3.new(side * 3.4, 0.3, head + 0.4))
		end
	end
	-- Another swings at her own buoy, on the side where there is water for it.
	local far = if random:NextNumber() < 0.5 then 1 else -1
	local off, down, swing = 11 + sway(1.5), head - 5 + sway(2), sway(0.7)
	if deep(far * off, down) < 1 or deep(far * off, down - 8) < 0.7 then
		far = -far
	end
	local second, swinging = smack(far * off, down, swing)
	if second then
		local place = (swinging * CFrame.new(0, 0, -7.5)).Position
		local at = CFrame.new(place.X, sea - 0.14, place.Z)
		local buoy = Place.Float(set, at, { "shore/buoy" }, nil, 160)
		Place.Line(set, second, swinging, Vector3.new(0, 1.5, -3.8), Vector3.new(0, 0.54, 0), buoy, at)
	end
	for _, berth in { { 3.05, 0.50 }, { -3.05, 0.62 }, { 3.1, 0.72 } } do
		local z = 12 + (head + 4 - 12) * berth[2]
		local side = if berth[1] > 0 then 1 else -1
		local boat, at = dinghy(berth[1], z + sway(0.4), (if random:NextNumber() < 0.5 then math.pi else 0) + sway(0.06))
		if boat then
			Place.Line(set, boat, at, Vector3.new(0, 0.62, -1.9), Vector3.new(side * 2.1, 0.1, z + 2.4 * (at.LookVector.Z < 0 and -1 or 1)))
		end
	end

	-- The beach on both sides of its foot. Whoever comes down the path has it free.
	local side = if random:NextNumber() < 0.5 then 1 else -1
	local function lay(asset: string, x: number, z: number, turn: number, sink: number?, options: Things.Options?, tilt: CFrame?)
		beached(set, asset, x * side, z, turn, sink, options, tilt)
	end
	lay("shore/rowboat", 5.2, 9.5 + sway(0.5), 0.2 + sway(0.15), 0.12, { Color = coat() }, CFrame.Angles(0, 0, side * 0.22))
	lay("shore/rowboat", 7.7, 10.4 + sway(0.5), 0.1 + sway(0.15), 0.12, { Color = coat() }, CFrame.Angles(0, 0, -side * 0.2))
	lay("shore/hull", 10.6, 12.6, 0.35 + sway(0.3), 0.06, { Color = coat() })
	lay("shore/rowboat", -5.6, 10 + sway(0.5), -0.25 + sway(0.2), 0.14, { Color = coat() }, CFrame.Angles(0, 0, side * 0.24))
	lay("shore/net_hung", 6.4, 16.2, 0.2 + sway(0.2))
	lay("shore/rack", -8.8, 14.4, 0.4 + sway(0.3))
	lay("shore/net_pile", 3.7, 12.9, random:NextNumber(0, 6), 0.03)
	lay("shore/net_pile", -4.4, 13.6, random:NextNumber(0, 6), 0.03)
	lay("prop/crate", -3.5, 15.6, sway(0.4), 0.02)
	lay("prop/crate", -4.5, 15.8, sway(0.4), 0.02)
	lay("prop/crate", -3.9, 15.7, 0.5 + sway(0.2), -0.6)
	lay("prop/crate_open", -5.7, 15.2, sway(0.6), 0.03)
	for _, spot in { { 3.6, 14.9 }, { 4.3, 15.3 }, { 3.7, 15.7 } } do
		lay("prop/barrel", spot[1], spot[2], random:NextNumber(0, 6), 0.03)
	end
	lay("shore/pots", 4.6, 7.0, math.pi / 2 + sway(0.3), 0.03)
	lay("shore/pots", -7.6, 12.2, sway(0.4), 0.03)
	lay("shore/buoys", 9.4, 15.6, random:NextNumber(0, 6))
	lay("shore/anchor", -3.3, 11.8, random:NextNumber(0, 6), 0.05)
	lay("shore/rope", 3.4, 11.4, 0, 0.02)
	lay("shore/oars", 6.5, 12.6, 0.4 + sway(0.3), 0, nil, CFrame.new(0, -0.41, 0) * CFrame.Angles(-1.37, 0, 0))
end

-- A bridge along Z with the middle of its deck at `at`, over a gap of `long` metres whose bed lies `depth` below. Shallow
-- gaps get trestles. Over deep ones a truss carries it from bank to bank.
function Works.Bridge(set: Place.Set, at: CFrame, long: number, depth: number, decay: number, random: Random)
	local bays = math.max(2, math.ceil((long + 1) / 3))
	local full = bays * 3
	local trestle = bays > 2 and depth <= 5.5
	local truss = bays > 2 and not trestle
	for bay = 1, bays do
		local z = -full / 2 + (bay - 0.5) * 3
		local form = if bay > 1 and bay < bays and flip(random, decay * 0.4) then "bridge/deck_broken" else "bridge/deck_a"
		Place.Piece(set, form, at * CFrame.new(0, 0, z) * CFrame.Angles(0, if flip(random, 0.5) then math.pi else 0, 0))
		for _, side in { -1, 1 } do
			-- Both edges are the +X edge of the piece, seen from the one end or from the other.
			local edge = at * CFrame.new(0, 0, z) * CFrame.Angles(0, if side > 0 then 0 else math.pi, 0)
			if not truss then
				if not flip(random, decay * 0.2) then
					Place.Piece(set, "bridge/rail", edge)
				end
			elseif bay == 1 or bay == bays then
				-- The end piece slopes down to +Z. On the edges where that is the wrong way it is turned about, which
				-- moves it to the other edge, so it is stretched across instead.
				local down = if bay == bays then 1 else -1
				Place.Piece(set, "bridge/truss_end", at * CFrame.new(side * 1.85, 0, z) * CFrame.Angles(0, if down > 0 then 0 else math.pi, 0) * CFrame.new(-1.85, 0, 0))
			else
				Place.Piece(set, "bridge/truss", edge)
			end
		end
		if trestle and bay < bays then
			Place.Piece(set, "bridge/bent", at * CFrame.new(0, 0, z + 1.5), { Stretch = Vector3.new(1, math.clamp((depth + 0.5) / 4.6, 0.5, 1.4), 1) })
		end
	end
	for _, way in { -1, 1 } do
		-- The banks: stone that faces the gap.
		local bank = at * CFrame.new(0, 0, way * (full / 2 - 0.4)) * CFrame.Angles(0, if way > 0 then math.pi else 0, 0)
		local rows = math.clamp(math.ceil((math.min(depth, 6) - 2.3) / 2.5), 0, 2)
		for row = 0, rows do
			Place.Piece(set, if row == 0 then "bridge/abutment" else "bridge/abutment_low", bank * CFrame.new(0, -row * 2.5, 0), { Looks = { Stone = "StoneLow" } })
		end
		Place.Collider(set, bank * CFrame.new(0, -1.65, -0.5), Vector3.new(4.3, 2.5, 1), nil, "Stone")
		Place.Collider(set, at * CFrame.new(way * (if truss then 1.85 else 1.72), 0.55, 0), Vector3.new(0.16, 1.2, full))
	end
	Place.Way(set, at * CFrame.new(0, 0, full / 2 - 0.5))
	Place.Way(set, at * CFrame.new(0, 0, 0.5 - full / 2))
	Place.Collider(set, at * CFrame.new(0, -0.2, 0), Vector3.new(3.3, 0.4, full), "Deck")
end

local RING, SHRINK = 3, 0.92
local CLIMB = 32 -- ramps in a ring of the winding stair: the fewer, the higher the sills where they meet

-- The lighthouse: rings of whitewashed stone that grow narrower, a stair that winds up inside, the gallery and its lantern.
-- Its door looks to +Z. Answers the height of the gallery.
function Works.Lighthouse(set: Place.Set, at: CFrame, rings: number, random: Random, colors: { Color3 }): number
	local floor = 0.5
	local base = at * CFrame.new(0, floor, 0)
	Place.Piece(set, "tower/foot", base, { Looks = { Stone = "StoneLow" } })
	local deep = floor - Place.Land(set, at.X, at.Z)
	Place.Collider(set, base * CFrame.new(0, -0.6 - deep / 2, 0), Vector3.new(4.9, 1.2 + deep, 4.9), nil, "Stone")
	Place.Collider(set, base * CFrame.new(0, -0.6 - deep / 2, 0) * CFrame.Angles(0, math.pi / 4, 0), Vector3.new(4.9, 1.2 + deep, 4.9), nil, "Stone")
	local windows = random:NextInteger(0, 3) * math.pi / 2
	for ring = 0, rings - 1 do
		local narrow = SHRINK ^ ring
		local stretch = Vector3.new(narrow, 1, narrow)
		local color = colors[ring % #colors + 1]
		local frame = base * CFrame.new(0, ring * RING, 0)
		local form = if ring == 0 then "tower/ring_door" elseif ring % 2 == 1 or ring == rings - 1 then "tower/ring_window" else "tower/ring"
		local turn = if ring == 0 then 0 else windows + ring * 2.2
		Place.Piece(set, form, frame * CFrame.Angles(0, turn, 0), { Stretch = stretch, Colors = { Mortar = color }, Color = Color3.new(0.55, 0.54, 0.5) })
		-- The stair winds on from ring to ring, three quarters of a turn in each.
		local start = math.pi * 0.35 + ring * math.pi * 1.5
		Place.Piece(set, "tower/stair", frame * CFrame.Angles(0, start, 0), { Stretch = stretch, Looks = { Stone = "StoneDry" } })
		-- Short ramps carry the body, in the middle of the treads. In the last ring they lead in under the lantern room, which
		-- is narrower than the tower, and a guard keeps the body from rising into its walls.
		local last = ring == rings - 1
		local middle, outside = 1.7 * narrow, 2.5 * narrow
		local function reach(turned: number): number
			return if last then math.max(0, 1 - turned / 0.4) else 1
		end
		local function round(turned: number, near: number, far: number, up: number): Vector3
			local a = start + math.pi * 1.5 * turned
			local out = near + (far - near) * reach(turned)
			return Vector3.new(math.sin(a) * out, (ring + turned) * RING + up, math.cos(a) * out)
		end
		for part = 0, CLIMB - 1 do
			local here, there = part / CLIMB, (part + 1) / CLIMB
			local from, to = round(here, 0.88, middle, 0), round(there, 0.88, middle, 0)
			local wide = 0.95 + (2 * (outside - middle) - 0.95) * reach(here)
			Shell.Ramp(set, base * CFrame.new(from), base * CFrame.new(to), wide, "Stone")
			if last then
				local p, q = round(here, 1.32, outside, 1.2), round(there, 1.32, outside, 1.2)
				Place.Collider(set, base * CFrame.lookAt((p + q) / 2, q), Vector3.new(0.1, 2.4, (q - p).Magnitude + 0.04), "Guard")
			end
			if part % 4 == 0 then
				Place.Way(set, base * CFrame.new(from))
			end
		end
	end
	local top = rings * RING
	-- One leaning board a side stops people, whatever the ring.
	local sides, foot, head = 12, 2.79, 2.79 * SHRINK ^ rings
	local high = top
	local lean = math.atan((foot - head) / high)
	for side = 0, sides - 1 do
		local a = side * math.pi * 2 / sides
		local low = if side == 0 then 2.1 else 0
		local out = CFrame.Angles(0, a, 0) * CFrame.new(0, low, foot - math.tan(lean) * low) * CFrame.Angles(-lean, 0, 0)
		Place.Collider(set, base * out * CFrame.new(0, (high - low) / 2, 0), Vector3.new(foot * 2 * math.tan(math.pi / sides) + 0.1, (high - low) / math.cos(lean), 0.36))
	end
	for _, way in { -1, 1 } do
		-- Beside the door, which is narrower than a side.
		Place.Collider(set, base * CFrame.new(way * 0.68, 1.05, foot), Vector3.new(0.3, 2.1, 0.4))
	end
	-- The gallery has a hatch where the stair comes up, and the lantern room stands on it.
	local deck = base * CFrame.new(0, top + 0.02, 0)
	local iron = Color3.new(0.045, 0.05, 0.05)
	Place.Piece(set, "tower/gallery", deck, { Colors = { Mortar = colors[1] } })
	-- The floor begins where the stair ends, and the way out to the gallery is in the middle of it.
	local arrive = deck * CFrame.Angles(0, math.pi * 0.35 + rings * math.pi * 1.5, 0)
	Place.Piece(set, "tower/hatch", arrive)
	local out = math.rad(65)
	Place.Way(set, arrive * CFrame.Angles(0, math.rad(20), 0) * CFrame.new(0, 0, 0.9))
	Place.Way(set, arrive * CFrame.Angles(0, out, 0) * CFrame.new(0, 0, 0.95))
	Place.Way(set, arrive * CFrame.Angles(0, out, 0) * CFrame.new(0, 0, 1.87))
	-- Its first board has its edge right at the head of the last ramp.
	Place.Collider(set, arrive * CFrame.new(0.4, -0.1, 0.85), Vector3.new(0.8, 0.2, 1.05), nil, "Stone")
	for _, turn in { 70, 102 } do
		Place.Collider(set, arrive * CFrame.Angles(0, math.rad(turn), 0) * CFrame.new(0, -0.1, 0.85), Vector3.new(0.95, 0.2, 1.05), nil, "Stone")
	end
	Place.Collider(set, arrive * CFrame.new(0, 0.4, 0), Vector3.new(0.6, 1.2, 0.6))
	local room = arrive * CFrame.Angles(0, out, 0)
	Place.Piece(set, "tower/lantern", room, { Color = iron, Looks = { Paint = "RustPainted" } })
	for side = 0, 9 do
		local out = room * CFrame.Angles(0, side * math.pi / 5, 0)
		Place.Collider(set, out * CFrame.new(0, -0.1, 1.9), Vector3.new(1.55, 0.2, 1.05), nil, "Stone")
		Place.Collider(set, out * CFrame.new(0, 0.5, 2.36), Vector3.new(1.55, 1.1, 0.08))
		if side > 0 then
			Place.Collider(set, out * CFrame.new(0, 1.2, 1.3), Vector3.new(0.86, 2.4, 0.1))
		end
	end
	Place.Piece(set, "tower/lamp", deck)
	Place.Lamp(set, deck * CFrame.new(0, 1.47, 0), "tower")
	return top + floor
end

local CONCRETE = { Mortar = "MortarBare" }

-- A lattice mast on its foot with three guy wires, `sections` of three metres high.
function Works.Mast(set: Place.Set, at: CFrame, sections: number, random: Random, bent: boolean)
	Place.Piece(set, "mast/anchor", at, { Looks = CONCRETE })
	local lean = if bent then CFrame.Angles(random:NextNumber(0.02, 0.05), 0, random:NextNumber(-0.04, 0.04)) else CFrame.new()
	local foot = at * CFrame.new(0, 0.15, 0) * lean
	for section = 0, sections - 1 do
		Place.Piece(set, "mast/section", foot * CFrame.new(0, section * 3, 0))
	end
	local high = sections * 3
	Place.Piece(set, "mast/top", foot * CFrame.new(0, high, 0) * CFrame.Angles(0, random:NextNumber(0, 6), 0))
	Things.Put(set, "mast/dish", foot * CFrame.new(0, high * 0.7, 0.4))
	Place.Collider(set, at * CFrame.new(0, high / 2, 0), Vector3.new(0.6, high, 0.6))
	for guy = 0, 2 do
		local a = guy * math.pi * 2 / 3 + 0.5
		local far = high * 0.42
		local flat = at * CFrame.new(math.sin(a) * far, 0, math.cos(a) * far)
		local ground = CFrame.new(flat.X, Place.Land(set, flat.X, flat.Z) + 0.12, flat.Z)
		Place.Piece(set, "mast/anchor", ground, { Looks = CONCRETE })
		for _, part in { 0.94, 0.55 } do
			if bent and guy == 1 and part < 0.9 then
				continue
			end
			local from, to = ground.Position + Vector3.yAxis * 0.3, (foot * CFrame.new(0, high * part, 0)).Position
			local way = to - from
			local up = CFrame.lookAt(from, to, Vector3.xAxis) * CFrame.Angles(-math.pi / 2, 0, 0)
			Place.Piece(set, "mast/wire", up, { Stretch = Vector3.new(0.018, way.Magnitude, 0.018), NoShadow = true })
		end
	end
end

-- Four timber legs that lean in, with braces, from the land to `high`. `half` is half their distance at the head.
function Works.Legs(set: Place.Set, at: CFrame, high: number, half: number, spread: number)
	local function corner(x: number, z: number, y: number): Vector3
		local reach = half + spread * (1 - y / high)
		return Vector3.new(x * reach, y, z * reach)
	end
	local function timber(from: Vector3, to: Vector3, thick: number)
		local a, b = at:PointToWorldSpace(from), at:PointToWorldSpace(to)
		local up = CFrame.lookAt(a, b, if math.abs((b - a).Unit.Y) > 0.9 then Vector3.xAxis else Vector3.yAxis) * CFrame.Angles(-math.pi / 2, 0, 0)
		Place.Piece(set, "beam/timber", up, { Stretch = Vector3.new(thick, (b - a).Magnitude, thick) })
	end
	local stages = math.max(1, math.round(high / 2.6))
	for _, leg in { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } } do
		local x, z = leg[1], leg[2]
		local foot = at:PointToWorldSpace(corner(x, z, 0))
		local deep = foot.Y - Place.Land(set, foot.X, foot.Z)
		local from = corner(x, z, 0) - Vector3.yAxis * (deep + 0.4)
		timber(from, corner(x, z, high), 0.24)
		local a, b = at:PointToWorldSpace(from), at:PointToWorldSpace(corner(x, z, high))
		Place.Collider(set, CFrame.lookAt((a + b) / 2, b, Vector3.xAxis), Vector3.new(0.26, 0.26, (b - a).Magnitude))
		-- The face from this leg to the next.
		local nx, nz = -z, x
		for stage = 0, stages - 1 do
			local y0, y1 = high * stage / stages + 0.25, high * (stage + 1) / stages - 0.05
			timber(corner(x, z, y0), corner(nx, nz, y1), 0.1)
			timber(corner(nx, nz, y0), corner(x, z, y1), 0.1)
			timber(corner(x, z, y1), corner(nx, nz, y1), 0.16)
		end
	end
end

-- A water tank on a timber tower.
function Works.Tank(set: Place.Set, at: CFrame, high: number)
	Works.Legs(set, at, high - 0.2, 1.1, 0.5)
	Place.Piece(set, "mast/tank", at * CFrame.new(0, high, 0))
	Place.Collider(set, at * CFrame.new(0, high + 1.1, 0), Vector3.new(2.4, 2.4, 2.4))
	Things.Put(set, "foot/ladder", at * CFrame.new(0, 0, 1.9), { Stretch = Vector3.new(1, high / 2.75, 1) })
end

return Works
