--!strict
--!native
-- Sea cliffs as sheets of points: split into pillars and blocks, stepped by ledges, stained, mossy above and flat out
-- under the water at their foot, where the sea turns white over the shallows.

local Fracture = require(script.Parent.Fracture)
local Pace = require(script.Parent.Parent.TuftShow.Pace)
local Shapes = require(script.Parent.Parent.TuftNature.Shapes)
local Skins = require(script.Parent.Parent.TuftNature.Skins)

local Cliffs = {}

local chance = Fracture.Chance

-- A piece of rock that faces up, where something can grow: a corner of it, its two sides and its square metres.
export type Tread = { At: Vector3, Along: Vector3, Over: Vector3, Area: number }
-- Where the rock comes out of the water at rest, and the way from there to the open sea.
export type Foot = { At: Vector3, Out: Vector3 }
-- `Places` are all its points.
export type Sheet = { Part: MeshPart, Places: { Vector3 }, Treads: { Tread }, Feet: { Foot } }

local function smooth(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- A line through places at even steps with its corners rounded, and the way out of the rock at each: to the left of
-- the way the line goes, seen from above.
local function Line(places: { Vector2 }, step: number): ({ Vector2 }, { Vector2 }, number)
	local round = places
	for _ = 1, 3 do
		local next_: { Vector2 } = { round[1] }
		for index = 1, #round - 1 do
			table.insert(next_, round[index]:Lerp(round[index + 1], 0.25))
			table.insert(next_, round[index]:Lerp(round[index + 1], 0.75))
		end
		table.insert(next_, round[#round])
		round = next_
	end
	local whole = 0
	for index = 1, #round - 1 do
		whole += (round[index + 1] - round[index]).Magnitude
	end
	local count = math.ceil(whole / step)
	local at: { Vector2 }, out: { Vector2 } = {}, {}
	local index, behind = 1, 0
	for number = 0, count do
		local wanted = whole * number / count
		local span = (round[index + 1] - round[index]).Magnitude
		while index < #round - 1 and behind + span < wanted do
			behind += span
			index += 1
			span = (round[index + 1] - round[index]).Magnitude
		end
		at[number + 1] = round[index]:Lerp(round[index + 1], math.clamp((wanted - behind) / span, 0, 1))
	end
	for number = 1, count + 1 do
		-- Over a few steps, or the rock fans out at every corner.
		local way = (at[math.min(number + 5, count + 1)] - at[math.max(number - 5, 1)]).Unit
		out[number] = Vector2.new(way.Y, -way.X)
	end
	return at, out, count
end

export type Wall = {
	Seed: number,
	-- The foot of the wall at the water, in metres on the map. The sea is to the left of the way it goes.
	Places: { Vector2 },
	Height: number,
	-- Other heights along it: { part of the way, metres }, with even slopes between them.
	Tops: { Vector2 }?,
	-- Metres the wall leans back over its height.
	Batter: number,
	-- Ledges, as heights, and how far the wall steps back at each.
	Ledges: { { At: number, Deep: number } },
	-- Metres between two points.
	Fine: number,
	Tint: Color3?,
	-- Metres the rock goes on under the water, out from its foot.
	Shelf: number?,
	-- The middle of a stack in the sea. Its top closes over it, and has no land behind.
	Heart: Vector2?,
}

-- The height at which the rock ends below.
local BOTTOM = -5
-- How far back and up the land goes on behind the edge.
local BACK = { { 0.35, 0.12 }, { 1, 0.3 }, { 2.4, 0.5 }, { 5.5, 1.1 }, { 13, 2.4 } }

local function topAt(plan: Wall, along: number): number
	local tops = plan.Tops
	if tops == nil then
		return plan.Height
	end
	for index = 1, #tops - 1 do
		local from, to = tops[index], tops[index + 1]
		if along <= to.X then
			return from.Y + (to.Y - from.Y) * smooth(from.X, to.X, along)
		end
	end
	return tops[#tops].Y
end

-- The numbers of a wall, with nothing of the engine in them: for each point its place, how mossy and how shaded it is,
-- and its colour.
function Cliffs.Grid(plan: Wall): ({ Vector3 }, { number }, { number }, { Vector3 }, number, number)
	local seed, fine = plan.Seed, plan.Fine
	local at, out, columns = Line(plan.Places, fine)
	local rows = math.ceil((plan.Height - BOTTOM) / fine)
	local wide = rows + #BACK + 1
	-- A slit takes two points at least, so a coarse sheet has fewer and wider pillars.
	local pillars = Fracture.Pillars(seed + 60, math.max(3.1, fine * 8), 0.95, math.max(0.55, fine * 1.4))
	local ribs = Fracture.Pillars(seed + 80, math.max(1.15, fine * 5), 0.16, math.max(0.26, fine))
	local great = Fracture.Blocks(seed, 4.6, 8.5, 0.5, 0.14)
	local middling = Fracture.Blocks(seed + 20, 1.5, 4.2, 0.24, 0.16)
	local small = Fracture.Blocks(seed + 40, 0.75, 0.85, 0.09, 0.2)
	local beds = Fracture.Beds(seed, 1.15)
	local shelf, heart = plan.Shelf or 5, plan.Heart
	local places: { Vector3 }, moss: { number }, shade: { number }, paint: { Vector3 } = {}, {}, {}, {}
	local reach: { number } = {}
	for column = 0, columns do
		-- Three heights out of blocks and a dozen noises for every point.
		Pace.Work(wide * 8)
		local s = column * fine
		local _, _, own = pillars(s)
		-- The edge steps from pillar to pillar.
		local even = topAt(plan, column / columns)
		local high = even + (own - 0.5) * 2.8 + math.noise(s * 0.35, seed, 3.3) * 0.7
		local foot = at[column + 1]
		local way = out[column + 1]
		for row = 0, rows do
			local y = BOTTOM + (high - BOTTOM) * row / rows
			-- Joints wander a little on their way up, and beds dip along the wall.
			local bent = s + math.noise(y * 0.22, s * 0.05, seed) * 1.3
			local dipped = y + s * 0.045 + math.noise(s * 0.11, seed, 1.5) * 0.8
			local pillar, slit, numberP, breaks = pillars(bent)
			local rib, seam = ribs(bent + math.noise(y * 0.5, s * 0.1, seed + 3) * 0.4)
			local a, crackA, numberA = great(bent, dipped)
			local b, crackB, numberB = middling(bent + a * 0.7, dipped)
			local c, crackC, numberC = small(bent, dipped)
			local bed, edge, numberBed = beds(dipped)
			local push = pillar + rib + a + b + c - plan.Batter * math.max(y, 0) / plan.Height
			-- Soft beds are eaten back, and a thin groove runs between two of them.
			push += bed * 0.16 * math.min(edge * 5, 1) - 0.07 * (1 - math.min(edge * 6, 1))
			push -= (1 - slit) * 1.8 + (1 - seam) * 0.2 + (1 - crackA) * 0.16 + (1 - crackB) * 0.12
			-- One pillar in three has lost its upper part, and its stump stands before the others.
			if breaks < 0.34 then
				local stump = plan.Height * (0.22 + breaks * 1.1) + b
				push += 1.1 - 1.5 * smooth(stump - 0.15, stump + 0.25, y)
			end
			for _, ledge in plan.Ledges do
				-- Each pillar breaks off at a height of its own.
				local height = ledge.At + (numberP - 0.5) * 5 + (numberB - 0.5) * 0.7
				push -= ledge.Deep * smooth(height - 0.12, height + 0.3, y) * (0.35 + 0.7 * numberP)
			end
			-- The sea has worn a hollow at its own height, and left a floor before it: so low that no trough lays it bare.
			push -= 0.7 * math.exp(-((y - 0.9) / 0.8) ^ 2)
			local under = smooth(-0.5, -1.4, y)
			push = push * (1 - under * 0.55) + under * (1 + 0.8 * numberB) + math.max(-1 - y, 0) ^ 0.8 * shelf / (-BOTTOM - 1) ^ 0.8
			local index = column * wide + row + 1
			reach[index] = push
			local flat = foot + way * push
			places[index] = Vector3.new(flat.X, y, flat.Y)
			-- Moss hangs over the edge and keeps clear of the spray.
			local hang = smooth(high - 5.5, high, y)
			moss[index] = -0.12 + 0.42 * hang + math.noise(s * 0.4, y * 0.16, seed + 9) * (0.3 + 0.5 * hang) - 1.2 * smooth(4.5, 2, y)
			-- Beds and blocks of unlike colour, rust and lime run down from the joints, brown weed at the water.
			local tone = 0.8 + 0.12 * numberBed + 0.24 * numberP + 0.12 * (numberA - 0.5) + 0.16 * (numberB - 0.5) + 0.14 * (numberC - 0.5)
			local streak = smooth(0.1, 0.55, math.noise(bent * 1.1, y * 0.05, seed + 14)) * 0.34
			local rust = smooth(0, 0.5, math.noise(s * 0.16, y * 0.13, seed + 21))
			local weed = smooth(2.3, 0.6, y + math.noise(s * 0.7, seed, y * 0.4))
			local colour = Vector3.new(1, 1, 1):Lerp(Vector3.new(1.1, 0.95, 0.8), rust) * tone * (1 - streak) * (0.14 + 0.86 * smooth(0, 1, slit)) * (0.6 + 0.4 * seam)
			paint[index] = colour:Lerp(Vector3.new(0.84, 0.8, 0.52) * tone, weed * 0.6)
			shade[index] = 0.8 * (1 - slit) + 0.25 * (1 - seam) + 0.2 * (1 - crackA) + 0.2 * (1 - crackB) + 0.1 * (1 - crackC)
		end
		local edgeAt = column * wide + rows + 1
		-- The land takes its way from a long piece of the line, or it folds over itself behind every corner.
		local bow = math.round(9 / fine)
		local ahead = at[math.min(column + 1 + bow, columns + 1)] - at[math.max(column + 1 - bow, 1)]
		local inland = if heart then way else Vector2.new(ahead.Y, -ahead.X).Unit
		for step, back in BACK do
			local index = edgeAt + step
			local far = back[1]
			local flat, level, swell
			if heart then
				local share = step / #BACK
				local rim = foot + way * reach[edgeAt]
				flat = rim:Lerp(heart, share)
				level = high + (even - high) * share
				-- Low over the rim, highest in the middle, as soil lies on a stack.
				swell = math.sin(share * math.pi / 2) * 0.12 * (rim - heart).Magnitude
			else
				flat = foot + way * reach[edgeAt] - inland * far
				level = high + (even - high) * smooth(0, 3, far)
				swell = back[2]
			end
			places[index] = Vector3.new(flat.X, level + swell + math.noise(flat.X * 0.3, flat.Y * 0.3, seed) * 0.5 * math.min(far, 1), flat.Y)
			reach[index] = reach[edgeAt]
			moss[index], shade[index], paint[index] = 0.7, 0, Vector3.one
		end
	end
	-- The dark of a hollow: how far the rock round about stands before it.
	local far = math.max(math.round(0.9 / fine), 1)
	for column = 0, columns do
		for row = 0, rows do
			local index = column * wide + row + 1
			local sum = 0
			for _, side in { -far, far } do
				local beside = math.clamp(column + side, 0, columns)
				local over = math.clamp(row + side, 0, rows)
				sum += math.max(reach[beside * wide + row + 1] - reach[index], 0) + math.max(reach[column * wide + over + 1] - reach[index], 0)
			end
			shade[index] = math.clamp(shade[index] + sum * 0.26, 0, 0.82)
		end
	end
	return places, moss, shade, paint, columns, wide
end

export type Slope = {
	Seed: number,
	-- The land stands `Height` metres high behind z = 0, and the sea begins `Shore(x)` metres before it.
	Height: number,
	Shore: (x: number) -> number,
	-- How steeply the reef goes down there, 1 for a gentle one.
	Drop: (x: number) -> number,
	Low: Vector2,
	High: Vector2,
	Fine: number,
}

-- A cliff to be seen from above: broken steps from the land down to a reef in the surf. Its rows lie at even
-- distances down the slope and the rock stands out along the slope's own way out. As heights over a map its steep
-- faces would have no points between top and foot, and what is painted on them would be drawn out long.
-- The answers are those of `Grid`, its columns along x and its rows along z.
function Cliffs.Steps(plan: Slope): ({ Vector3 }, { number }, { number }, { Vector3 }, number, number)
	local seed, fine = plan.Seed, plan.Fine
	local columns = math.round((plan.High.X - plan.Low.X) / fine)
	local great = Fracture.Blocks(seed, 4.2, 5.2, 1.2, 0.3)
	local middling = Fracture.Blocks(seed + 20, 1.6, 2, 0.55, 0.42)
	local small = Fracture.Blocks(seed + 40, 0.7, 0.8, 0.15, 0.4)
	local places: { Vector3 }, moss: { number }, shade: { number }, paint: { Vector3 } = {}, {}, {}, {}
	-- The land without its breaks: how high it stands `z` metres out from the edge where the sea
	-- begins `shore` metres out.
	local function whole(shore: number, drop: number, z: number): number
		if z < 0 then
			return plan.Height - z * 0.12
		elseif z < shore then
			local t = 1 - z / shore
			return 0.9 + (plan.Height - 0.9) * (0.62 * t + 0.38 * t ^ 2.6)
		end
		return math.max(0.9 - 0.62 * drop * (z - shore) ^ 0.9, -5.4)
	end
	-- The slope of each column, walked in short steps: how far down it each step is.
	local short = 0.05
	local steps = math.round((plan.High.Y - plan.Low.Y) / short)
	local walks: { { number } } = {}
	local longest = 0
	for column = 0, columns do
		local x = plan.Low.X + column * fine
		Pace.Work(steps // 2)
		local walk = table.create(steps + 1, 0)
		local shore, drop = plan.Shore(x), plan.Drop(x)
		local last = whole(shore, drop, plan.Low.Y)
		for step = 1, steps do
			local y = whole(shore, drop, plan.Low.Y + step * short)
			walk[step + 1] = walk[step] + math.sqrt(short * short + (y - last) ^ 2)
			last = y
		end
		walks[column + 1] = walk
		longest = math.max(longest, walk[steps + 1])
	end
	local rows = math.ceil(longest / (fine * 1.15))
	local wide = rows + 1
	for column = 0, columns do
		local x = plan.Low.X + column * fine
		Pace.Work(wide * 6)
		local walk = walks[column + 1]
		local shore, drop = plan.Shore(x), plan.Drop(x)
		local shoreA, dropA, shoreB, dropB = plan.Shore(x - 0.5), plan.Drop(x - 0.5), plan.Shore(x + 0.5), plan.Drop(x + 0.5)
		local step = 1
		for row = 0, rows do
			local down = walk[steps + 1] * row / rows
			while step < steps and walk[step + 1] < down do
				step += 1
			end
			local part = math.clamp((down - walk[step]) / (walk[step + 1] - walk[step]), 0, 1)
			local z = plan.Low.Y + (step - 1 + part) * short
			local land = whole(shore, drop, z)
			-- The way out of the slope, over half a metre.
			local out = Vector3.new(whole(shoreA, dropA, z) - whole(shoreB, dropB, z), 1, whole(shore, drop, z - 0.5) - whole(shore, drop, z + 0.5)).Unit
			local bent = x + math.noise(x * 0.17, down * 0.12, seed) * 2.2
			local along = down + math.noise(x * 0.15, down * 0.1, seed + 5) * 1.6
			local a, crackA, numberA = great(bent, along)
			local b, crackB, numberB = middling(bent, along)
			local c, crackC, numberC = small(bent, along)
			-- Ledges: the slope is pushed out below each and in above it.
			local tread = (along * 0.23 + (numberA - 0.5) * 0.5) % 1
			local ledge = (smooth(0, 0.8, tread) - smooth(0.86, 1, tread)) * 1.5 - 0.6
			local rough = smooth(plan.Height + 0.5, plan.Height - 3, land) * 0.85 + 0.15
			local push = (a * smooth(0, 4, math.abs(land) + 1.5) + b + c + ledge * smooth(1, 5, land)) * rough
			push -= ((1 - crackA) * 0.7 + (1 - crackB) * 0.35 + (1 - crackC) * 0.1) * rough
			local place = Vector3.new(x, land, z) + out * push
			local y = place.Y
			local index = column * wide + row + 1
			places[index] = place
			local patch = math.noise(x * 0.21, z * 0.21, seed + 9)
			moss[index] = -0.2 + 0.75 * patch + 0.3 * smooth(6, plan.Height, y) - 1.4 * smooth(5, 2.2, y)
			local tone = 0.8 + 0.3 * numberA + 0.24 * (numberB - 0.5) + 0.16 * (numberC - 0.5)
			local rust = smooth(-0.1, 0.5, math.noise(x * 0.14, z * 0.2, seed + 21))
			local weed = smooth(3.4, 1.1, y + math.noise(x * 0.5, z * 0.5, seed) * 1.2)
			local colour = Vector3.new(1, 1, 1):Lerp(Vector3.new(1.16, 0.95, 0.74), rust) * tone
			paint[index] = colour:Lerp(Vector3.new(0.84, 0.8, 0.52), weed * 0.6)
			shade[index] = 0.5 * (1 - crackA) + 0.25 * (1 - crackB) + 0.1 * (1 - crackC)
		end
	end
	local far = math.max(math.round(0.75 / fine), 1)
	for column = 0, columns do
		for row = 0, rows do
			local index = column * wide + row + 1
			local own, sum = places[index].Y, 0
			for _, side in { -far, far } do
				sum += math.clamp(places[math.clamp(column + side, 0, columns) * wide + row + 1].Y - own, 0, 3)
				sum += math.clamp(places[column * wide + math.clamp(row + side, 0, rows) + 1].Y - own, 0, 3)
			end
			shade[index] = math.clamp(shade[index] + sum * 0.1, 0, 0.8)
		end
	end
	return places, moss, shade, paint, columns, wide
end

local function Sheet(name: string, places: { Vector3 }, moss: { number }, shade: { number }, paint: { Vector3 }, columns: number, wide: number, look: Skins.Look, at: CFrame, parent: Instance): MeshPart
	local b = Shapes.New((columns + 1) * wide)
	for index, place in places do
		if index % wide == 0 then
			Pace.Work(wide)
		end
		Shapes.Point(b, place, Vector3.yAxis, 0, 0, paint[index])
		Shapes.Row(b, 0, moss[index], shade[index], 0, 0)
	end
	for column = 0, columns - 1 do
		for row = 0, wide - 2 do
			local first = column * wide + row
			local beside = first + wide
			Shapes.Triangle(b, first, first + 1, beside)
			Shapes.Triangle(b, first + 1, beside + 1, beside)
		end
	end
	return Shapes.Part(name, Shapes.Finish(b, name, true), Skins.Make(look), at, parent)
end

-- Where the sheet faces up, dry and out of the spray.
local function Treads(places: { Vector3 }, columns: number, wide: number): { Tread }
	local treads: { Tread } = {}
	for column = 1, columns - 1 do
		for row = 0, wide - 2 do
			local index = column * wide + row + 1
			local place, over = places[index], places[index + 1]
			local along = places[index + wide] - place
			local normal = (over - place):Cross(along)
			local area = normal.Magnitude
			if place.Y > 4 and area > 1e-4 and normal.Y / area > 0.62 then
				table.insert(treads, { At = place, Along = along, Over = over - place, Area = area })
			end
		end
	end
	return treads
end

-- The line of the water along the sheet, one place for each column that has one. `side` is 1 where the sea lies to the
-- left of the way the columns go and -1 where it lies to the right.
local function Feet(places: { Vector3 }, columns: number, wide: number, side: number): { Foot }
	local line: { Vector3 } = {}
	for column = 0, columns do
		for row = 1, wide - 1 do
			local index = column * wide + row
			local below, above = places[index], places[index + 1]
			if (below.Y < 0.3) ~= (above.Y < 0.3) then
				table.insert(line, below:Lerp(above, (0.3 - below.Y) / (above.Y - below.Y)))
				break
			end
		end
	end
	local feet: { Foot } = {}
	for index, at in line do
		local way = line[math.min(index + 8, #line)] - line[math.max(index - 8, 1)]
		local out = Vector3.new(way.Z, 0, -way.X) * side
		feet[index] = { At = at, Out = if out.Magnitude > 0 then out.Unit else Vector3.zAxis }
	end
	return feet
end

-- The skin is wet up to here, metres over the sea at rest. The sea itself darkens a band above that, and both on one
-- place, over the weed, make the rock black.
local WETTED = -0.4

local LOOK: Skins.Look = { Skin = "Stone", Metres = 4.2, Moss = 0.36, Relief = 1.25, Patches = 0.45, Waterline = WETTED, Points = true, Tint = Color3.new(1.95, 1.56, 1.16) }
-- Lighter and warmer than the walls, for nothing of it stands in the shade.
local ABOVE: Skins.Look = { Skin = "Stone", Metres = 3, Moss = 0.28, Relief = 1.2, Patches = 0.4, Waterline = WETTED, Points = true, Tint = Color3.new(2.9, 1.95, 1.15) }

local function tinted(tint: Color3?): Skins.Look
	local look = table.clone(LOOK)
	look.Tint = tint or LOOK.Tint
	return look
end

-- A cliff wall, and the treads on it that face up. Everything is in the space of `at`.
function Cliffs.Wall(name: string, plan: Wall, at: CFrame, parent: Instance): Sheet
	local places, moss, shade, paint, columns, wide = Cliffs.Grid(plan)
	return {
		Part = Sheet(name, places, moss, shade, paint, columns, wide, tinted(plan.Tint), at, parent),
		Places = places,
		Treads = Treads(places, columns, wide),
		Feet = Feet(places, columns, wide, 1),
	}
end

-- A cliff to be seen from above, and its treads.
function Cliffs.Slope(name: string, plan: Slope, at: CFrame, parent: Instance): Sheet
	local places, moss, shade, paint, columns, wide = Cliffs.Steps(plan)
	return {
		Part = Sheet(name, places, moss, shade, paint, columns, wide, ABOVE, at, parent),
		Places = places,
		Treads = Treads(places, columns, wide),
		Feet = Feet(places, columns, wide, -1),
	}
end

return Cliffs
