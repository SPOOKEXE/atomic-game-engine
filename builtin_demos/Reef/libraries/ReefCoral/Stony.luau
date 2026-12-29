--!native
--!strict
--!optimize 2
-- Corals that build stone, and sponges. Every maker takes a seed and a level: 0 to be seen from an arm's length,
-- 1 across the lane, 2 for the haze. Zero of a mesh is where it holds on to the rock, and it reaches a little below.

local Mesh = require(script.Parent.Parent.ReefKit.Mesh)
local Shapes = require(script.Parent.Shapes)

local Stony = {}

local Chance = Mesh.Chance
local TAU, GOLDEN = math.pi * 2, 2.399963
local v3 = Vector3.new
local noise = math.noise

local function Turned(turn: number, high: number): Vector3
	local flat = math.sqrt(math.max(1 - high * high, 0))
	return v3(math.cos(turn) * flat, high, math.sin(turn) * flat)
end

-- `speck` is for what is a few pixels large, and as `far` where nothing is given.
local function Pick<T>(level: number, near: T, middle: T, far: T, speck: T?): T
	if level == 0 then
		return near
	elseif level == 1 then
		return middle
	end
	return if level == 3 and speck ~= nil then speck else far
end

-- A thicket of long thin branches that bend up to the light. About 1.1 m wide and 0.7 m high.
function Stony.Staghorn(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(Pick(level, 9000, 2600, 700))
	local sides, high = Pick(level, 6, 4, 3), 0.72
	local salt = 0
	local function luck(): number
		salt += 1
		return Chance(seed, salt, 5)
	end
	local function branch(from: Vector3, way: Vector3, long: number, thick: number, deep: number)
		local steps = Pick(level, if deep == 0 then 6 else 4, if deep == 0 then 4 else 2, 2)
		local at, radius = { from }, { thick }
		local here, own = from, luck()
		for step = 1, steps do
			way = (way + v3(luck() - 0.5, luck() * 0.36, luck() - 0.5) * (1.5 / steps + 0.12)).Unit
			here += way * long / steps
			at[step + 1] = here
			radius[step + 1] = thick * (1 - 0.52 * step / steps)
		end
		local function light(p: Vector3): number
			return math.clamp(0.16 + p.Y / high * 0.75 + v3(p.X, 0, p.Z).Magnitude * 0.45, 0.1, 1)
		end
		Shapes.Limb(b, {
			At = at, Radius = radius, Sides = sides, Own = own, Dome = level == 0,
			Open = { light(from), light(here) }, Tip = { 0, 1 },
		})
		if deep >= Pick(level, 2, 2, 1, 0) then
			return
		end
		local many = Pick(level, if deep == 0 then 5 else 3, if deep == 0 then 4 else 2, 3)
		for child = 1, many do
			local t = 0.22 + 0.72 * (child - 0.5 * luck()) / many
			local index = math.min(math.floor(t * steps), steps - 1)
			local on = at[index + 1]:Lerp(at[index + 2], t * steps - index)
			local along = (at[index + 2] - at[index + 1]).Unit
			local turn = child * GOLDEN + own * TAU
			local side = Shapes.Across(along)
			side = side * math.cos(turn) + along:Cross(side) * math.sin(turn)
			branch(on, (along * 0.75 + side * (0.75 + 0.3 * luck()) + Vector3.yAxis * 0.25).Unit, long * (0.62 - 0.22 * t) * (0.75 + 0.5 * luck()), thick * (0.86 - 0.24 * t), deep + 1)
		end
	end
	local stems = Pick(level, 9, 9, 8)
	for stem = 1, stems do
		local turn = stem * GOLDEN + seed
		local lean = math.sqrt((stem - 0.5) / stems)
		local foot = v3(math.cos(turn), 0, math.sin(turn)) * lean * 0.2
		branch(foot - Vector3.yAxis * 0.12, Turned(turn, 1 - 0.72 * lean), 0.5 + 0.16 * luck(), Pick(level, 0.021, 0.023, 0.03, 0.055), 0)
	end
	return b
end

-- A table: one or more plates on stalks, over and beside each other, with a lawn of short fingers on each.
-- The widest is 1 m in radius.
function Stony.Table(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(Pick(level, 12000, 3000, 500))
	local plates = 1 + seed % 3
	for plate = 1, plates do
		local wide = 1 - 0.24 * (plate - 1)
		local turn = seed * 1.7 + plate * 2.2
		local middle = if plate == 1 then Vector3.zero else v3(math.cos(turn), 0, math.sin(turn)) * 0.55
		local lift = 0.27 + 0.17 * (plate - 1) + 0.08 * Chance(seed, plate, 1)
		local own = Chance(seed, plate, 2)
		-- Its outline has lobes, and here and there a piece broke off.
		local function rim(round: number): number
			local x, z = math.cos(round), math.sin(round)
			return wide * (0.86 + 0.26 * noise(x * 1.3 + seed, z * 1.3, plate) + 0.13 * noise(x * 3.7, z * 3.7 + seed, plate + 0.5) + 0.05 * noise(x * 11, z * 11, seed + 0.5))
		end
		local function top(round: number, share: number): Vector3
			local far = rim(round) * share
			local x, z = math.cos(round) * far, math.sin(round) * far
			return middle + v3(x, lift + 0.13 * share * share + 0.07 * noise(x * 2.2, z * 2.2, seed + plate * 3.3) * share, -z)
		end
		local around, rings = Pick(level, 48, 24, 12, 8), Pick(level, 6, 3, 2, 1)
		Shapes.Sheet(b, around, rings, 0.022, function(u, v)
			return top(u * TAU, 0.004 + 0.996 * v)
		end, function(u, v, back)
			-- Underneath it is dark in the middle.
			return if back then 0.5 + 0.4 * v * v else Pick(level, 0.32, 0.34, 0.6), if back then 0.45 * v ^ 6 else (if level < 2 then v ^ 9 else 0.62 + 0.38 * v), own, 0, 0, 0, 0, 0
		end)
		if level < 2 then
			-- Ribs that carry the plate, seen from below, and the stalk.
			local ribs = Pick(level, 15, 8, 0)
			for rib = 1, ribs do
				local round = rib / ribs * TAU + Chance(seed, rib, plate + 10) * 0.3
				local at, radius = {}, {}
				for step = 0, 3 do
					local share = 0.08 + 0.29 * step
					at[step + 1] = top(round + 0.05 * step, share) - Vector3.yAxis * (0.05 - 0.013 * step)
					radius[step + 1] = 0.034 - 0.008 * step
				end
				Shapes.Limb(b, { At = at, Radius = radius, Sides = 4, Own = own, Open = { 0.3, 0.6 }, Tip = { 0, 0.3 } })
			end
		end
		local foot = if plate == 1 then v3(0, -0.2, 0) else middle * 0.5 + v3(0, 0.1, 0)
		Shapes.Limb(b, {
			-- Its end stands upright, or the rim of its end would come through the plate.
			At = { foot, foot:Lerp(middle, 0.6) + v3(0, lift * 0.4, 0), middle + v3(0, lift - 0.13, 0), middle + v3(0, lift - 0.03, 0) },
			Radius = { 0.17, 0.11, 0.1, 0.13 }, Sides = Pick(level, 9, 6, 4), Own = own, Open = { 0.25, 0.4 }, Tip = { 0, 0 }, Dome = false,
		})
		-- The lawn. Fingers stand up in the middle and lean out at the rim, where they are palest.
		local many = math.floor(Pick(level, 1400, 480, 60, 0) * wide * wide)
		for finger = 1, many do
			local share = math.sqrt((finger - 0.3) / many)
			local round = finger * GOLDEN + Chance(seed, finger, plate + 20) * 0.35
			-- Its foot stays off the plate's other side, which is flat between the few points it has.
			local at = top(round, share * 0.985) + Vector3.yAxis * Pick(level, 0.008, 0.016, 0.03)
			local out = v3(math.cos(round), 0, -math.sin(round))
			local lean = share ^ 5
			local way = (Vector3.yAxis * (1 - 0.75 * lean) + out * (0.15 + 0.9 * lean) + v3(Chance(seed, finger, 31) - 0.5, 0, Chance(seed, finger, 32) - 0.5) * 0.5).Unit
			local tall = (0.034 + 0.03 * Chance(seed, finger, 33)) * Pick(level, 1, 1.2, 1.7)
			local thick = Pick(level, 0.0105, 0.02, 0.034)
			Shapes.Limb(b, {
				At = { at - way * 0.01, at + way * tall }, Radius = { thick, thick * 0.6 }, Sides = Pick(level, 4, 3, 3),
				Own = Chance(seed, finger, 34), Open = { 0.6, 1 }, Tip = { 0.2, 0.66 + 0.34 * lean }, Lift = 1.1,
			})
		end
	end
	return b
end

-- Broad flat limbs that fork like antlers of an elk. About 1.4 m wide and 0.8 m high.
function Stony.Elkhorn(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(Pick(level, 5000, 1600, 400))
	local salt = 0
	local function luck(): number
		salt += 1
		return Chance(seed, salt, 6)
	end
	local function blade(from: Vector3, way: Vector3, long: number, thick: number, flat: number, deep: number)
		local steps = Pick(level, 5, 3, 2)
		local at, radius = { from }, { thick }
		local here = from
		local wide = way:Cross(Vector3.yAxis).Unit
		local own = luck()
		for step = 1, steps do
			way = (way + v3(luck() - 0.5, 0.25 * luck(), luck() - 0.5) * 0.3).Unit
			here += way * long / steps
			at[step + 1] = here
			radius[step + 1] = thick * (1 + 0.35 * math.sin(step / steps * 2.4)) * (if step == steps then 0.72 else 1)
		end
		local function light(p: Vector3): number
			return math.clamp(0.2 + p.Y * 0.9, 0.12, 1)
		end
		Shapes.Limb(b, {
			At = at, Radius = radius, Sides = Pick(level, 10, 8, 4), Flat = flat, Wide = wide, Own = own, Dome = true,
			Open = { light(from), light(here) }, Tip = { 0, 1 },
		})
		if deep < Pick(level, 3, 2, 1, 0) then
			local many = 2 + (if luck() > 0.45 then 1 else 0)
			for child = 1, many do
				local spread = (child - (many + 1) / 2) * 1.15 + (luck() - 0.5) * 0.4
				local toward = (way * math.cos(spread) + wide * math.sin(spread) + Vector3.yAxis * (0.1 + 0.35 * luck())).Unit
				blade(here - way * thick * 0.8 + wide * math.sin(spread) * thick * flat * 0.5, toward, long * (0.62 + 0.25 * luck()), thick * 0.84, flat * 0.9, deep + 1)
			end
		end
	end
	local limbs = 5
	for limb = 1, limbs do
		local turn = limb / limbs * TAU + seed + luck() * 0.6
		blade(v3(math.cos(turn) * 0.05, -0.1, math.sin(turn) * 0.05), Turned(turn, 0.55 + 0.25 * luck()), 0.36 + 0.1 * luck(), 0.032, 2.7, 0)
	end
	return b
end

-- A round bush of stubby branches with blunt ends (Pocillopora). 0.5 m wide.
function Stony.Bush(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(Pick(level, 7000, 1700, 420))
	local many = Pick(level, 54, 38, 24, 11)
	for stem = 1, many do
		local high = 1 - 1.02 * (stem - 0.5) / many
		local way = Turned(stem * GOLDEN + seed, high)
		way = (way + v3(Chance(seed, stem, 1) - 0.5, Chance(seed, stem, 2) - 0.4, Chance(seed, stem, 3) - 0.5) * 0.3).Unit
		local long = 0.235 + 0.04 * Chance(seed, stem, 4) - 0.03 * (1 - high)
		local own = Chance(seed, stem, 5)
		local thick = Pick(level, 0.017, 0.022, 0.034, 0.055)
		local fork = way * long * 0.62
		if level >= 2 then
			Shapes.Limb(b, {
				At = { way * long * 0.35, way * long * 1.02 }, Radius = { thick * 0.8, thick * 1.35 }, Sides = 3, Own = own, Open = { 0.1, 0.95 }, Tip = { 0, 0.8 },
			})
			continue
		end
		Shapes.Limb(b, {
			At = { way * 0.03, fork }, Radius = { thick * 0.8, thick }, Sides = Pick(level, 6, 4, 3), Own = own,
			Open = { 0.06, 0.4 }, Tip = { 0, 0 },
		})
		local side = Shapes.Across(way)
		local prongs = Pick(level, 3, 2, 1)
		for prong = 1, prongs do
			local turn = prong / prongs * TAU + own * 9
			local off = (side * math.cos(turn) + way:Cross(side) * math.sin(turn)) * (if prongs == 1 then 0 else 1)
			local tall = long * (0.36 + 0.12 * Chance(seed, stem * 7 + prong, 6))
			local tip = fork + (way + off * 0.55).Unit * tall
			Shapes.Limb(b, {
				At = { fork - way * 0.01, fork:Lerp(tip, 0.6) + off * 0.006, tip }, Radius = { thick * 0.9, thick * 1.08, thick * 0.92 },
				Sides = Pick(level, 6, 4, 3), Own = own, Open = { 0.35, 0.95 }, Tip = { 0, 0.86 }, Dome = level < 2,
				Flat = 1.35, Wide = off:Cross(way),
			})
		end
	end
	return b
end

-- Upright fingers side by side (Porites cylindrica and its like). 0.45 m wide and 0.3 m high.
function Stony.Fingers(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(Pick(level, 3600, 1000, 260))
	local many = Pick(level, 44, 28, 15, 7)
	for finger = 1, many do
		local share = math.sqrt((finger - 0.4) / many)
		local turn = finger * GOLDEN + seed * 2.1
		local out = v3(math.cos(turn), 0, math.sin(turn))
		local tall = (0.3 - 0.17 * share * share) * (0.75 + 0.5 * Chance(seed, finger, 1))
		local foot = out * share * 0.17 - Vector3.yAxis * 0.06
		local bend = v3(Chance(seed, finger, 2) - 0.5, 0, Chance(seed, finger, 3) - 0.5) * 0.09
		local tip = foot + (Vector3.yAxis + out * share * 0.55).Unit * (tall + 0.06) + bend
		local thick = (0.0155 + 0.008 * Chance(seed, finger, 4)) * Pick(level, 1, 1.1, 1.35, 2)
		Shapes.Limb(b, {
			At = if level == 0 then { foot, foot:Lerp(tip, 0.35) - bend * 0.3, foot:Lerp(tip, 0.72), tip } else { foot, foot:Lerp(tip, 0.6), tip },
			Radius = if level == 0 then { thick, thick * 0.9, thick * 1.1, thick * 0.85 } else { thick, thick, thick * 0.85 },
			Sides = Pick(level, 7, 5, 3), Own = Chance(seed, finger, 5), Dome = level < 2,
			Open = { 0.12, 0.9 }, Tip = { 0, 0.8 },
		})
	end
	return b
end

-- A dome with knobs on it. `knobs` 0 is the round head of a brain coral. Radius about 0.5 m.
local function Dome(seed: number, level: number, knobs: number, deep: number): Mesh.Builder
	local around, rows = Pick(level, 44, 22, 12, 7), Pick(level, 22, 11, 6, 3)
	local b = Mesh.New((around + 1) * (rows + 1) + 8)
	local seats: { Vector3 } = {}
	for knob = 1, knobs do
		seats[knob] = Turned(knob * GOLDEN + seed, 1 - 1.15 * (knob - 0.4) / knobs)
	end
	local own = Chance(seed, 1, 9)
	Shapes.Lump(b, Vector3.zero, around, rows, math.pi * 0.66, own, function(way)
		local near, next_ = 0, 0
		for index, seat in seats do
			local close = way:Dot(seat) + 0.05 * Chance(seed, index, 2)
			if close > near then
				near, next_ = close, near
			elseif close > next_ then
				next_ = close
			end
		end
		-- A valley runs where two knobs are as near as each other.
		local valley = if knobs > 0 then 1 - math.clamp((near - next_) / 0.13, 0, 1) else 0
		local far = 0.5 * (1 - 0.2 * math.max(way.Y, 0)) * (1 - deep * valley * valley)
		far += 0.07 * noise(way.X * 1.7 + seed, way.Y * 1.7, way.Z * 1.7) + 0.02 * noise(way.X * 5, way.Y * 5 + seed, way.Z * 5)
		local open = math.clamp(0.5 + way.Y * 0.7, 0.12, 1) * (1 - 0.6 * valley)
		return far, open, 0
	end)
	return b
end

function Stony.Brain(seed: number, level: number): Mesh.Builder
	return Dome(seed, level, 0, 0)
end

function Stony.Boulder(seed: number, level: number): Mesh.Builder
	return Dome(seed, level, 9 + seed * 5, 0.24)
end

-- Leaves of stone with frilled rims, set round and over one another as in a lettuce. About 0.9 m wide. They
-- begin at zero and go out over +Y, so they may stand on a wall as well.
function Stony.Lettuce(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(Pick(level, 6400, 2000, 500))
	local leaves = Pick(level, 9, 7, 5, 4)
	for leaf = 1, leaves do
		local share = (leaf - 0.5) / leaves
		local turn = leaf * GOLDEN + seed
		local spread = 1.5 + 0.8 * Chance(seed, leaf, 1)
		local long = 0.5 - 0.2 * share + 0.08 * Chance(seed, leaf, 2)
		local rise = 0.1 + 1.0 * share
		local own = Chance(seed, leaf, 3)
		local key = seed * 7.3 + leaf * 3.1
		Shapes.Sheet(b, Pick(level, 28, 20, 8, 3), Pick(level, 8, 6, 3, 1), 0.012, function(u, v)
			local round = turn + (u - 0.5) * spread * (0.6 + 0.4 * v)
			local edge = math.sin(u * math.pi) ^ 0.35
			local far = long * v * (0.72 + 0.28 * edge) * (1 + 0.16 * noise(u * 5, key))
			-- The rim is longer than its circle, so it goes in waves.
			local frill = v * v * v * (0.075 * math.sin(u * spread * 7 + key) + 0.06 * noise(u * 7, key, 4.4))
			local up = far * rise * (0.6 + 0.4 * v) + frill
			return v3(math.cos(round) * far, up + 0.02 + 0.14 * share - 0.05, -math.sin(round) * far)
		end, function(_, v, back)
			return if back then 0.3 + 0.4 * v else 0.12 + 0.85 * v, v ^ 7, own, 0.3 + v * long, 0, 0, 0, 0
		end)
	end
	return b
end

type Vase = {
	Foot: Vector3,
	Way: Vector3,
	Tall: number,
	Wide: number,
	-- Of the widest: how wide foot and mouth are.
	Base: number,
	Mouth: number,
	Ribs: number,
	Deep: number,
	Own: number,
}

-- A hollow vessel with a lip.
local function Vessel(b: Mesh.Builder, seed: number, level: number, vase: Vase)
	local around = Pick(level, if vase.Ribs > 0 then math.min(vase.Ribs * 4, 60) else 14, if vase.Ribs > 0 then 20 else 8, 6)
	local rows = Pick(level, 9, 5, 3, 1)
	local way = vase.Way
	local right = Shapes.Across(way)
	local up = way:Cross(right)
	local first = b.Count
	local total = 0
	for row = 0, rows + 3 do
		local inside = math.max(row - rows, 0)
		local t = math.min(row / rows, 1) - (if inside > 1 then (inside - 1) * 0.32 else 0)
		local body = if t < 0.6
			then vase.Base + (1 - vase.Base) * math.sin(t / 0.6 * math.pi / 2)
			else 1 + (vase.Mouth - 1) * ((t - 0.6) / 0.4) ^ 2
		for index = 0, around do
			local round = index % around / around * TAU
			local c, s = math.cos(round), math.sin(round)
			local rib = if vase.Ribs > 0 then math.abs(math.cos(round * vase.Ribs * 0.5 + 0.5 * noise(t * 2, seed))) else 0.5
			local wobble = 1 + 0.16 * noise(c * 1.2 + seed, s * 1.2, t * 1.6 + vase.Own * 9)
			local wide = vase.Wide * body * wobble * (1 - vase.Deep * (1 - rib))
			if inside > 0 then
				wide = vase.Wide * body * wobble * (if inside == 1 then 0.84 else 0.74)
			end
			local out = right * c + up * s
			local lip = if inside == 0 then 0 else 0.02 * vase.Wide
			local ragged = if row >= rows and inside < 2 then 0.07 * vase.Tall * noise(c * 2 + seed, s * 2, 7.7) else 0
			local point = Mesh.Point(b, vase.Foot + way * (vase.Tall * t + lip + ragged) + out * wide, if inside > 0 then -out else out, index / around, t)
			local open = if inside == 0 then (0.25 + 0.6 * t) * (0.55 + 0.45 * rib) elseif inside == 1 then 0.8 else 0.32 / inside
			Mesh.Row(b, 0, open, if inside == 1 or row == rows then 1 else t * 0.5, vase.Own, 0)
			if index == around then
				Mesh.Weld(b, point, point - around)
			end
		end
		total += 1
	end
	Mesh.Grid(b, first, around + 1, total)
end

-- A barrel sponge, 0.8 m high.
function Stony.Barrel(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(1200)
	Vessel(b, seed, level, {
		Foot = v3(0, -0.12, 0), Way = Vector3.yAxis, Tall = 0.92, Wide = 0.36, Base = 0.55, Mouth = 0.72, Ribs = 17, Deep = 0.17,
		Own = Chance(seed, 1, 1),
	})
	return b
end

-- Tubes that stand together, the longest 0.6 m.
function Stony.Tubes(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(1800)
	local many = 6 + seed % 3
	for tube = 1, many do
		local turn = tube * GOLDEN + seed
		local share = math.sqrt((tube - 0.6) / many)
		local tall = (0.6 - 0.3 * share) * (0.8 + 0.4 * Chance(seed, tube, 1))
		Vessel(b, seed + tube, level, {
			Foot = v3(math.cos(turn), 0, math.sin(turn)) * share * 0.14 - Vector3.yAxis * 0.08,
			Way = Turned(turn, 1 - 0.13 * share), Tall = tall + 0.08, Wide = 0.052 + 0.02 * Chance(seed, tube, 2),
			Base = 0.75, Mouth = 0.92, Ribs = 0, Deep = 0, Own = Chance(seed, tube, 3),
		})
	end
	return b
end

-- Broken pieces of branches and shell that the waves left on the sand, over 1 m of it.
function Stony.Rubble(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(1400)
	local many = Pick(level, 34, 24, 12, 5)
	for piece = 1, many do
		local turn, share = piece * GOLDEN + seed, ((piece - 0.5) / many) ^ 0.7
		local at = v3(math.cos(turn) * share * 0.55, 0.004, math.sin(turn) * share * 0.55)
		local lie = Chance(seed, piece, 1) * TAU
		local long = 0.035 + 0.1 * Chance(seed, piece, 2) ^ 2
		local way = v3(math.cos(lie), 0.25 * (Chance(seed, piece, 3) - 0.4), math.sin(lie)).Unit
		local thick = 0.009 + 0.012 * Chance(seed, piece, 4)
		local bend = v3(-way.Z, 0.3, way.X) * long * 0.3 * (Chance(seed, piece, 5) - 0.5)
		Shapes.Limb(b, {
			At = { at - way * long, at + bend, at + way * long }, Radius = { thick * 0.7, thick, thick * 0.6 }, Sides = Pick(level, 5, 4, 3),
			Own = Chance(seed, piece, 6), Open = { 0.85, 0.95 }, Tip = { 0.85, 1 }, Lift = 1.2,
		})
	end
	return b
end

return Stony
