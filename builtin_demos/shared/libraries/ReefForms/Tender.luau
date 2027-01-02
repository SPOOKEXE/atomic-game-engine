--!native
--!strict
--!optimize 2
-- What gives way to the current: soft corals, sea fans, whips, anemones and grass. And the animals that sit on a
-- reef and do not swim. Makers take a seed and a level as those of `Stony` do.

local Mesh = require(script.Parent.Parent.ReefKit.Mesh)
local Shapes = require(script.Parent.Shapes)

local Tender = {}

local Chance = Mesh.Chance
local TAU, GOLDEN = math.pi * 2, 2.399963
local v3 = Vector3.new
local noise = math.noise

-- `speck` is for what is a few pixels large, and as `far` where nothing is given.
local function Pick<T>(level: number, near: T, middle: T, far: T, speck: T?): T
	if level == 0 then
		return near
	elseif level == 1 then
		return middle
	end
	return if level == 3 and speck ~= nil then speck else far
end

local function Turned(turn: number, high: number): Vector3
	local flat = math.sqrt(math.max(1 - high * high, 0))
	return v3(math.cos(turn) * flat, high, math.sin(turn) * flat)
end

-- Sea fans on one foot: bent sheets that stand across Z, 1 m high. What they look like is in the picture.
function Tender.Fan(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(900)
	local cells = Pick(level, 9, 5, 3)
	for fan = 1, 1 + seed % 3 do
		local size = if fan == 1 then 1 else 0.5 + 0.25 * Chance(seed, fan, 1)
		local lean = if fan == 1 then 0 else (if fan == 2 then -0.55 else 0.6)
		local turn = if fan == 1 then 0 else 0.5 * (Chance(seed, fan, 2) - 0.5) + lean * 0.4
		local own = Chance(seed, fan, 3)
		local mirrored = Chance(seed, fan, 4) > 0.5
		Shapes.Sheet(b, cells, cells, 0, function(u, v)
			local x, y = (u - 0.5) * size, v * size
			local bend = 0.16 * noise(u * 1.8 + seed, v * 1.8, fan) * v + 0.22 * (u - 0.5) ^ 2 * size
			local px, py = x * math.cos(lean) + y * math.sin(lean), y * math.cos(lean) - x * math.sin(lean)
			return v3(px * math.cos(turn) - bend * math.sin(turn), py - 0.05, px * math.sin(turn) + bend * math.cos(turn) + (fan - 1) * 0.05)
		end, function(_, v)
			return 0.5 + 0.5 * v, v, own, 0, 0.11 * v * v * size, own * 0.8, 0.012 * v, 1
		end)
		-- The foot of the picture is at the bottom of it, where V is 1.
		local first = b.Count - 2 * (cells + 1) * (cells + 1)
		for index = first, b.Count - 1 do
			local place = (index - first) % ((cells + 1) * (cells + 1))
			local u, v = place % (cells + 1) / cells, place // (cells + 1) / cells
			local offset = index * 80 + 24
			buffer.writef32(b.Points, offset, if mirrored then 1 - u else u)
			buffer.writef32(b.Points, offset + 4, 1 - v)
		end
	end
	return b
end

-- Long whips that curl. 1.3 m.
function Tender.Whips(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(2400)
	for whip = 1, 7 do
		local turn = whip * GOLDEN + seed
		local out = v3(math.cos(turn), 0, math.sin(turn))
		local tall = 0.65 + 0.7 * Chance(seed, whip, 1)
		local lean, curl = 0.1 + 0.42 * Chance(seed, whip, 2), 0.05 + 0.07 * Chance(seed, whip, 3)
		local steps = Pick(level, 12, 6, 3)
		local at, radius = {}, {}
		for step = 0, steps do
			local t = step / steps
			at[step + 1] = out * (0.05 + lean * tall * t * t)
				+ v3(math.sin(t * 7 + turn) * curl * t, tall * t - 0.06, math.cos(t * 6 + turn * 2) * curl * t)
			radius[step + 1] = Pick(level, 0.0115, 0.013, 0.018) * (1.15 - 0.5 * t)
		end
		Shapes.Limb(b, {
			At = at, Radius = radius, Sides = Pick(level, 5, 4, 3), Own = Chance(seed, whip, 4), Dome = level == 0,
			Open = { 0.3, 1 }, Tip = { 0, 0.8 }, Sway = { 0, 0.2 * tall }, Phase = Chance(seed, whip, 5) * 0.9, Tremble = 0.02, Thin = 0.6,
		})
	end
	return b
end

-- Feathers of the sea: stems with a comb of thin twigs down both sides. 0.9 m high.
function Tender.Plume(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(Pick(level, 9000, 3000, 700))
	local stems = Pick(level, 7, 6, 5, 4)
	for stem = 1, stems do
		local turn = stem * GOLDEN + seed
		local out = v3(math.cos(turn), 0, math.sin(turn))
		local tall = 0.5 + 0.45 * Chance(seed, stem, 1)
		local lean = 0.25 + 0.5 * Chance(seed, stem, 2)
		local own, phase = Chance(seed, stem, 3), Chance(seed, stem, 4) * 0.8
		local function place(t: number): Vector3
			return out * (0.03 + lean * tall * t * t) + v3(0, tall * (t - 0.12 * t * t) - 0.05, 0)
		end
		local at, radius = {}, {}
		local steps = Pick(level, 7, 4, 3)
		for step = 0, steps do
			at[step + 1], radius[step + 1] = place(step / steps), 0.0095 * (1.2 - step / steps)
		end
		local moved = 0.2 * tall
		Shapes.Limb(b, {
			At = at, Radius = radius, Sides = Pick(level, 5, 4, 3), Own = own, Open = { 0.25, 0.9 }, Tip = { 0, 0.4 },
			Sway = { 0, moved }, Phase = phase, Tremble = 0.012, Thin = 0.5,
		})
		local side = v3(-out.Z, 0, out.X)
		local twigs = Pick(level, 26, 13, 6, 3)
		for twig = 1, twigs do
			local t = 0.14 + 0.84 * twig / twigs
			local foot, way = place(t), (place(t + 0.02) - place(t)).Unit
			local long = tall * 0.24 * math.sin(math.min(t * 1.15, 1) * math.pi) ^ 0.7 * (0.8 + 0.4 * Chance(seed, twig, stem)) + 0.03
			for half = -1, 1, 2 do
				local toward = (side * half + way * 0.75).Unit
				local tip = foot + toward * long
				local droop = v3(0, -0.12 * long, 0)
				local first = b.Count
				-- The foot of a twig moves as the stem does there, or they part.
				local bend = moved * t * t
				Shapes.Limb(b, {
					At = if level == 0 then { foot, foot:Lerp(tip, 0.5) - droop * 0.8, tip + droop } else { foot, tip + droop },
					Radius = if level == 0 then { 0.0045, 0.006, 0.004 } else { Pick(level, 0.006, 0.0085, 0.014, 0.028), 0.004 },
					Sides = 3, Own = own, Open = { 0.35 + 0.4 * t, 1 }, Tip = { 0, 1 }, Phase = phase, Tremble = 0.012, Thin = 1,
				})
				for index = first, b.Count - 1 do
					local far = (Mesh.Place(b, index) - foot).Magnitude / long
					Mesh.Row(b, 1, bend * (1 + 0.25 * far), phase, 0.012 * (t + far), 1, index)
				end
			end
		end
	end
	return b
end

-- A tree of glassy flesh that ends in balls of polyps (Dendronephthya). 0.6 m high.
function Tender.Tree(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(Pick(level, 14000, 3600, 800))
	local salt = 0
	local function luck(): number
		salt += 1
		return Chance(seed, salt, 7)
	end
	-- A ball of polyps: small stars that point away from its middle.
	local function ball(at: Vector3, way: Vector3, size: number, moved: number, phase: number, open: number)
		local own = luck()
		local many = Pick(level, 11, 6, 1)
		if level >= 2 then
			Shapes.Limb(b, {
				At = { at - way * size * 0.55, at + way * size * 0.75 }, Radius = { size * 0.95, size * 0.4 }, Sides = Pick(level, 4, 4, 4, 3), Own = own, Dome = false,
				Open = { open * 0.5, open }, Tip = { 0.15, 1 }, Sway = { moved, moved }, Phase = phase, Tremble = 0.01, Thin = 1,
			})
			return
		end
		for polyp = 1, many do
			local toward = Turned(polyp * GOLDEN + own * 9, 1 - 1.5 * (polyp - 0.5) / many)
			local side = Shapes.Across(way)
			toward = (side * toward.X + way * (toward.Y + 0.15) + way:Cross(side) * toward.Z).Unit
			local long = size * (0.8 + 0.4 * luck())
			local first = b.Count
			Shapes.Limb(b, {
				At = if level == 0 then { at + toward * long * 0.25, at + toward * long * 0.72, at + toward * long } else { at, at + toward * long * 0.85 },
				Radius = if level == 0 then { size * 0.1, size * 0.17, size * 0.28 } else { size * 0.18, size * 0.36 },
				Sides = Pick(level, 4, 3, 3), Own = own, Open = { open * 0.4, open }, Tip = { 0.1, 1 }, Phase = phase, Thin = 1,
			})
			for index = first, b.Count - 1 do
				Mesh.Row(b, 1, moved, phase, 0.008, 1, index)
			end
		end
	end
	local function limb(from: Vector3, way: Vector3, long: number, thick: number, deep: number, moved: number, phase: number)
		local steps = Pick(level, 4, if deep == 0 then 3 else 1, if deep == 0 then 2 else 1)
		local at, radius = { from }, { thick }
		local here = from
		for step = 1, steps do
			way = (way + v3(luck() - 0.5, luck() * 0.3 - 0.08, luck() - 0.5) * 0.4).Unit
			here += way * long / steps
			at[step + 1], radius[step + 1] = here, thick * (1 - 0.45 * step / steps)
		end
		local after = moved + 0.09 * long
		local open = math.clamp(0.35 + here.Y * 0.7 + v3(here.X, 0, here.Z).Magnitude, 0.2, 1)
		-- Far away its ball hides a twig.
		if level < 3 or deep == 0 then
			local first = b.Count
			Shapes.Limb(b, {
				At = at, Radius = radius, Sides = Pick(level, 7, 4, 3), Own = 0.9, Extra = 1, Open = { open * 0.7, open }, Tip = { 0.45, 0.2 }, Thin = 1, Dome = level == 0,
			})
			for index = first, b.Count - 1 do
				local share = math.clamp((Mesh.Place(b, index) - from).Magnitude / long, 0, 1)
				Mesh.Row(b, 1, moved + (after - moved) * share, phase, 0.004, 1, index)
			end
		end
		if deep == 2 or level == 3 and deep == 1 then
			ball(here, way, (0.05 + 0.016 * luck()) * Pick(level, 1.05, 1.2, 1.1, 1.95), after, phase, open)
			return
		end
		local many = if deep == 0 then Pick(level, 11, 9, 6, 5) else Pick(level, 4, 2, 2)
		for child = 1, many do
			local t = if deep == 0 then 0.25 + 0.75 * child / many else 0.3 + 0.7 * child / many
			local index = math.min(math.floor(t * steps), steps - 1)
			local on = at[index + 1]:Lerp(at[index + 2], t * steps - index)
			local side = Shapes.Across(way)
			local turn = child * GOLDEN + phase * 5 + from.X * 30
			side = side * math.cos(turn) + way:Cross(side) * math.sin(turn)
			limb(on, (way * 0.5 + side).Unit, if deep == 0 then 0.2 - 0.07 * t else 0.06, thick * (if deep == 0 then 0.42 else 0.6), deep + 1, moved + (after - moved) * t, phase)
		end
	end
	limb(v3(0, -0.06, 0), v3(0.12, 1, 0.05).Unit, 0.46, 0.05, 0, 0, Chance(seed, 1, 8) * 0.6)
	return b
end

-- A leather coral: a stalk and a fleshy cap with folds, and on it the down of its open polyps. 0.6 m wide.
function Tender.Leather(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(Pick(level, 9000, 1800, 300))
	local folds = 5 + seed % 3
	local lift = 0.24
	local function cap(u: number, v: number): Vector3
		local round = u * TAU
		local far = (0.3 + 0.05 * noise(math.cos(round) * 1.4 + seed, math.sin(round) * 1.4)) * v
		local fold = v * v * (0.085 * math.sin(round * folds + seed) + 0.05 * noise(math.cos(round) * 3, math.sin(round) * 3, seed))
		far *= 1 - 0.18 * v * math.cos(round * folds + seed)
		return v3(math.cos(round) * far, lift + 0.07 * v - 0.09 * v * v + fold, -math.sin(round) * far)
	end
	local function moved(v: number): number
		return 0.022 + 0.02 * v
	end
	Shapes.Sheet(b, Pick(level, 52, 26, 14, 9), Pick(level, 8, 4, 3, 1), 0.03, function(u, v)
		return cap(u, 0.06 + 0.94 * v)
	end, function(_, v, back)
		return if back then 0.2 + 0.25 * v else 0.75, if back then 0.2 else v ^ 6 * 0.7, 0.5, 0, moved(v), 0.3, 0.003, if back then 0.4 else 0.7
	end)
	Shapes.Limb(b, {
		At = { v3(0, -0.08, 0), v3(0.01, 0.08, 0), v3(0, lift + 0.01, 0) }, Radius = { 0.12, 0.085, 0.13 }, Sides = Pick(level, 12, 7, 4), Own = 0.35,
		Open = { 0.2, 0.2 }, Tip = { 0, 0 }, Sway = { 0, moved(0) }, Phase = 0.3, Thin = 0.3,
	})
	-- The down: a stalk each, and a star on it.
	for polyp = 1, Pick(level, 520, 0, 0) do
		local v = math.sqrt((polyp - 0.5) / 520)
		local u = (polyp * GOLDEN / TAU) % 1
		local at = cap(u, 0.06 + 0.93 * v)
		local out = v3(math.cos(u * TAU), 0, -math.sin(u * TAU))
		local way = (Vector3.yAxis + out * (0.2 + 0.7 * v ^ 4) + v3(Chance(seed, polyp, 1) - 0.5, 0, Chance(seed, polyp, 2) - 0.5) * 0.6).Unit
		local first = b.Count
		local long = 0.022 + 0.014 * Chance(seed, polyp, 3)
		Shapes.Limb(b, {
			At = { at + way * 0.01, at + way * (0.01 + long * 0.75), at + way * (0.013 + long) }, Radius = { 0.0022, 0.003, 0.0085 }, Sides = 3, Own = 0.8,
			Open = { 0.6, 1 }, Tip = { 0.2, 1 }, Thin = 1,
		})
		for index = first, b.Count - 1 do
			Mesh.Row(b, 1, moved(v), 0.3, 0.004, 1, index)
		end
	end
	return b
end

-- An anemone: a skirt of flesh and a crown of fingers over it, 1 m wide. `Tender.Crown` is how high it is.
Tender.Crown = 0.27
function Tender.Anemone(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(Pick(level, 34000, 6000, 1000))
	local folds = 7
	local function disc(u: number, v: number): Vector3
		local round = u * TAU
		local far = 0.36 * v * (1 + 0.1 * noise(math.cos(round) * 1.5 + seed, math.sin(round) * 1.5))
		local fold = v ^ 3 * 0.045 * math.sin(round * folds + seed)
		return v3(math.cos(round) * far, 0.13 + 0.03 * v - 0.08 * v ^ 3 + fold, -math.sin(round) * far)
	end
	-- The disc inside, dark between the fingers.
	Shapes.Sheet(b, Pick(level, 44, 22, 12), Pick(level, 6, 3, 2), 0.014, function(u, v)
		return disc(u, 0.03 + 0.97 * v)
	end, function(_, v, back)
		return if back then 0.5 else 0.3, if back then 0.25 else 0, 0.2, if back then 1 else 0, 0.01, 0.3, 0.002, if back then 0.8 else 0.3
	end)
	-- The column, that spreads up to the skirt.
	Shapes.Limb(b, {
		At = { v3(0, -0.12, 0), v3(0, 0, 0), v3(0, 0.07, 0), v3(0, 0.125, 0) }, Radius = { 0.2, 0.19, 0.23, 0.31 }, Sides = Pick(level, 22, 12, 6), Own = 0.1, Extra = 1,
		Open = { 0.25, 0.4 }, Tip = { 0.1, 0.1 }, Sway = { 0, 0.01 }, Phase = 0.3, Thin = 0.6,
	})
	local many = Pick(level, 620, 230, 70, 26)
	local steps = Pick(level, 6, 3, 2)
	for finger = 1, many do
		local v = math.sqrt((finger - 0.4) / many)
		local u = (finger * GOLDEN / TAU) % 1
		local foot = disc(u, 0.1 + 0.88 * v)
		local out = v3(math.cos(u * TAU), 0, -math.sin(u * TAU))
		local a, c = Chance(seed, finger, 1) - 0.5, Chance(seed, finger, 2) - 0.5
		local way = (Vector3.yAxis * (1 - 0.75 * v ^ 3) + out * (0.12 + 1.05 * v ^ 2.5) + v3(a, 0, c) * 0.75).Unit
		local long = (0.125 + 0.06 * Chance(seed, finger, 3)) * (1 - 0.15 * v)
		local own = Chance(seed, finger, 4)
		-- Neighbours lean together: the phase comes from the place, with a little of its own.
		local phase = foot.X * 1.6 + foot.Z * 2.4 + 0.35 * own
		local at, radius = {}, {}
		local here = foot
		for step = 0, steps do
			local t = step / steps
			at[step + 1] = here
			-- Fingers that end in a small bulb.
			radius[step + 1] = Pick(level, 0.0092, 0.014, 0.026, 0.05) * (1 - 0.3 * t + 0.42 * math.exp(-((t - 0.9) / 0.13) ^ 2))
			way = (way + v3(math.sin(own * 40 + t * 3), 0.25 - 0.35 * v, math.cos(own * 30 + t * 4)) * (0.95 / steps)).Unit
			here += way * long / steps
		end
		local first = b.Count
		Shapes.Limb(b, {
			At = at, Radius = radius, Sides = Pick(level, 6, 4, 3), Own = own, Open = { 0.22, 1 }, Tip = { 0, 1 }, Dome = level == 0, Thin = 1,
		})
		for index = first, b.Count - 1 do
			local far = math.clamp((Mesh.Place(b, index) - foot).Magnitude / long, 0, 1)
			Mesh.Row(b, 1, 0.01 + 0.055 * far * far, phase, 0.011 * far, 1, index)
		end
	end
	return b
end

-- The two shells of a giant clam, open upward along X. 0.7 m long. `Tender.Mantle` is the flesh between them.
local function ClamLip(t: number, side: number): Vector3
	-- The mouth winds, and both sides fit into one another.
	local wave = math.sin(t * math.pi * 5) * 0.055 * math.sin(t * math.pi)
	local bow = math.sin(t * math.pi) ^ 0.6
	return v3((t - 0.5) * 0.7, 0.13 + 0.17 * bow, side * 0.09 * bow + wave)
end

function Tender.Clam(_seed: number, level: number): Mesh.Builder
	local b = Mesh.New(2600)
	for side = -1, 1, 2 do
		Shapes.Sheet(b, Pick(level, 50, 26, 12), Pick(level, 14, 6, 3), 0.02, function(u, v)
			local lip = ClamLip(u, side)
			local belly = math.sin(v * math.pi * 0.5)
			local rib = 0.018 * math.cos(u * math.pi * 10) * belly
			-- Plates stand off the ribs, one over the other.
			local scale = 0.016 * ((v * 5) % 1) * math.max(math.cos(u * math.pi * 10), 0) * belly
			local out = 0.13 * math.sin(v * math.pi * 0.78) + rib + scale
			return v3(lip.X * (0.45 + 0.55 * v ^ 0.6), -0.1 + (lip.Y + 0.1) * v, side * (0.02 + out) * math.sin(u * math.pi) ^ 0.45 + (lip.Z - side * 0.05) * v * v)
		end, function(u, v)
			return 0.3 + 0.6 * v, v ^ 4, 0.4 + 0.3 * math.cos(u * math.pi * 10), 0, 0, 0, 0, 0
		end)
	end
	return b
end

function Tender.Mantle(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(2000)
	for side = -1, 1, 2 do
		Shapes.Sheet(b, Pick(level, 72, 30, 14), Pick(level, 8, 4, 2), 0.012, function(u, v)
			local t = if side == 1 then u else 1 - u
			local lip = ClamLip(t, side)
			local bow = math.sin(t * math.pi) ^ 0.5
			-- From the slit in the middle over the lip of the shell, where it hangs in folds.
			local middle = v3((t - 0.5) * 0.6, 0.15 + 0.11 * bow, lip.Z * 0.45 + side * 0.012)
			local over = lip + v3((t - 0.5) * 0.09, 0.012 - 0.035 * v * v, side * 0.075 * bow)
			local swell = v3(0, 0.055 * math.sin(v * math.pi) * bow, 0)
			local frill = v * v * v3(0, 0.02 * math.sin(t * 58 + seed) * bow, side * 0.016 * math.cos(t * 41 + seed))
			return middle:Lerp(over, v) + swell + frill
		end, function(_, v)
			return 0.35 + 0.65 * math.min(v * 1.6, 1), v, 0.5, 0, 0.004 * v, 0.2, 0.0035 * v, 1
		end)
	end
	return b
end

-- A long-spined urchin, 0.5 m from tip to tip.
function Tender.Urchin(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(2600)
	Shapes.Lump(b, v3(0, 0.05, 0), Pick(level, 16, 10, 6), Pick(level, 8, 5, 3), math.pi, 0.4, function(way)
		return 0.06 * (1 - 0.2 * math.abs(way.Y)), 0.3, 0
	end)
	local many = Pick(level, 190, 90, 40, 18)
	for spine = 1, many do
		local way = Turned(spine * GOLDEN + seed, 1 - 1.45 * (spine - 0.5) / many)
		way = (way + v3(Chance(seed, spine, 1) - 0.5, Chance(seed, spine, 2) - 0.5, Chance(seed, spine, 3) - 0.5) * 0.35).Unit
		local long = 0.13 + 0.12 * Chance(seed, spine, 4) * math.max(way.Y + 0.6, 0.3)
		Shapes.Limb(b, {
			At = { v3(0, 0.05, 0) + way * 0.05, v3(0, 0.05, 0) + way * (0.05 + long) }, Radius = { Pick(level, 0.0026, 0.004, 0.006), 0.0006 }, Sides = 3,
			Own = Chance(seed, spine, 5), Open = { 0.4, 1 }, Tip = { 0, 0.5 },
		})
	end
	return b
end

-- A starfish that lies on what is under it. 0.3 m wide.
function Tender.Star(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(700)
	for arm = 1, 5 do
		local turn = arm / 5 * TAU + seed + (Chance(seed, arm, 1) - 0.5) * 0.25
		local at, radius = {}, {}
		local steps = Pick(level, 6, 4, 2)
		for step = 0, steps do
			local t = step / steps
			local round = turn + (Chance(seed, arm, 2) - 0.5) * 1.3 * t * t
			at[step + 1] = v3(math.cos(round) * 0.165 * t, 0.016 - 0.012 * t * t, math.sin(round) * 0.165 * t)
			radius[step + 1] = 0.021 * (1 - 0.45 * t)
		end
		Shapes.Limb(b, { At = at, Radius = radius, Sides = Pick(level, 8, 6, 4), Own = 0.5, Open = { 0.8, 0.8 }, Tip = { 0, 0.4 }, Dome = true, Flat = 1.25, Wide = v3(-math.sin(turn), 0, math.cos(turn)) })
	end
	return b
end

-- A feather star that holds on to the top of something, with its arms spread. 0.4 m wide.
function Tender.Feathers(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(Pick(level, 9000, 3000, 600))
	local arms = Pick(level, 22, 16, 9)
	for arm = 1, arms do
		local turn = arm / arms * TAU + 0.3 * Chance(seed, arm, 1)
		local out = v3(math.cos(turn), 0, math.sin(turn))
		local side = v3(-out.Z, 0, out.X)
		local long = 0.2 + 0.08 * Chance(seed, arm, 2)
		local up = if arm % 2 == 0 then 1.2 else 0.65
		local own, phase = Chance(seed, arm, 3), Chance(seed, arm, 4) * 1.2
		local steps = Pick(level, 9, 5, 3)
		local at, wide, radius = {}, {}, {}
		for step = 0, steps do
			local t = step / steps
			-- The ends curl in.
			at[step + 1] = out * long * (t - 0.3 * t ^ 4) * 0.85 + v3(0, long * up * (t ^ 1.4 - 0.45 * t ^ 5) + 0.02, 0)
			wide[step + 1] = Pick(level, 0.045, 0.045, 0.06) * math.sin(math.min(t * 1.05 + 0.12, 1) * math.pi) ^ 0.6
			radius[step + 1] = 0.0042 * (1.1 - 0.7 * t)
		end
		if level >= 2 then
			Shapes.Blade(b, at, wide, side, own, 0.05, phase, 0.01, 1, { 0.4, 1 }, { 0.2, 1 })
			continue
		end
		Shapes.Limb(b, { At = at, Radius = radius, Sides = 3, Own = own, Open = { 0.3, 0.9 }, Tip = { 0, 0.3 }, Sway = { 0, 0.05 }, Phase = phase, Tremble = 0.01, Thin = 0.5 })
		-- The barbs: slim triangles down both sides, and seen from both.
		local barbs = Pick(level, 24, 12, 0)
		for barb = 1, barbs do
			local t = 0.06 + 0.92 * barb / barbs
			local index = math.min(math.floor(t * steps), steps - 1)
			local on = at[index + 1]:Lerp(at[index + 2], t * steps - index)
			local way = (at[index + 2] - at[index + 1]).Unit
			local reach = 0.028 * math.sin(math.min(t * 1.05 + 0.12, 1) * math.pi) ^ 0.6 + 0.004
			for half = -1, 1, 2 do
				local toward = (side * half + way * 0.5).Unit
				local tip = on + toward * reach
				local normal = toward:Cross(way) * half
				local width = way * Pick(level, 0.0022, 0.004, 0)
				for face = 1, -1, -2 do
					local first = Mesh.Point(b, on - width, normal * face, 0, t)
					Mesh.Point(b, on + width, normal * face, 1, t)
					Mesh.Point(b, tip, normal * face, 0.5, t)
					for corner = 0, 2 do
						Mesh.Row(b, 0, if corner == 2 then 1 else 0.6, if corner == 2 then 1 else 0.3, own, 0, first + corner)
						Mesh.Row(b, 1, 0.05 * t * t, phase, 0.01 * t, 1, first + corner)
					end
					if face * half == 1 then
						Mesh.Triangle(b, first, first + 2, first + 1)
					else
						Mesh.Triangle(b, first, first + 1, first + 2)
					end
				end
			end
		end
	end
	return b
end

-- A tuft of seagrass, 0.5 m wide and 0.35 m high.
function Tender.Grass(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(1400)
	for blade = 1, Pick(level, 46, 30, 14, 8) do
		local turn, share = blade * GOLDEN + seed, math.sqrt(blade / 46)
		local foot = v3(math.cos(turn), 0, math.sin(turn)) * share * 0.24 - v3(0, 0.03, 0)
		local lie = Chance(seed, blade, 1) * TAU
		local lean = v3(math.cos(lie), 0, math.sin(lie))
		local tall = 0.17 + 0.2 * Chance(seed, blade, 2)
		local steps = Pick(level, 5, 3, 2)
		local at, wide = {}, {}
		for step = 0, steps do
			local t = step / steps
			at[step + 1] = foot + lean * tall * 0.45 * t * t + v3(0, tall * (t - 0.15 * t * t), 0)
			wide[step + 1] = Pick(level, 0.011, 0.014, 0.024, 0.04) * (1 - 0.6 * t ^ 4)
		end
		Shapes.Blade(b, at, wide, v3(-lean.Z, 0, lean.X), Chance(seed, blade, 3), 0.12 * tall / 0.3, Chance(seed, blade, 4), 0.01, 1, { 0.35, 1 }, { 0, 1 })
	end
	return b
end

return Tender
