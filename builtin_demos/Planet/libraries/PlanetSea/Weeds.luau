--!native
--!strict
--!optimize 2
-- The plants of the water that a coral reef has not: kelp, seagrass, weed on rocks, pondweed and lilies, and the sponges and
-- worms of the deep. Makers take a seed and a level, 0 for the finest, as those of `ReefForms` do.

local ReefForms = script.Parent.Parent.ReefForms
local Mesh = require(script.Parent.Parent.ReefKit.Mesh)
local Shapes = require(ReefForms.Shapes)

local Weeds = {}

local Chance = Mesh.Chance
local v3 = Vector3.new
local TAU = math.pi * 2

local function Pick(level: number, ...: number): number
	local list = { ... }
	return list[math.min(level + 1, #list)]
end

local function Round(turn: number): Vector3
	return v3(math.cos(turn), 0, math.sin(turn))
end

-- --- kelp --------------------------------------------------------------------

export type Kelp = {
	-- Metres from the holdfast to the surface.
	Tall: number,
	Stems: number,
	-- Blades for each metre of a stem, and how long and wide they are.
	Blades: number,
	Long: number,
	Wide: number,
	-- Metres of a stem that lie along the surface.
	Trail: number,
	-- 0 for blades all the way up, 1 for a bare stem with a crown.
	Crown: number,
}

-- A giant of the kelp woods: stems from one holdfast up to the surface, where their ends lie along it.
function Weeds.Kelp(form: Kelp, seed: number, level: number): Mesh.Builder
	local b = Mesh.New(6000)
	local tall = form.Tall
	local stems = if level >= 2 then math.min(form.Stems, 2) else form.Stems
	for stem = 1, stems do
		local round = stem * 2.4 + seed * 1.7
		local out = Round(round)
		local wander = 0.5 + 0.5 * Chance(seed, stem, 1)
		local whole = tall + form.Trail * (0.6 + 0.6 * Chance(seed, stem, 2))
		-- Along the stem: up with a slow curl, and then flat with the current.
		local function at(s: number): Vector3
			local up = math.min(s, tall)
			local t = up / tall
			local flat = math.max(s - tall, 0)
			local curl = v3(math.sin(t * 5 + round), 0, math.cos(t * 4.2 + round * 1.3)) * 0.35 * wander * t
			return out * (0.12 + 0.05 * tall * t * wander) + curl + v3(0.2, 0, 1).Unit * flat + v3(0, up - 0.02 * flat * flat - 0.1, 0)
		end
		local steps = math.max(math.floor(whole * Pick(level, 0.9, 0.5, 0.25)), 4)
		local points, radii = {}, {}
		for step = 0, steps do
			local s = whole * step / steps
			points[step + 1] = at(s)
			radii[step + 1] = Pick(level, 0.014, 0.017, 0.028) * (1 - 0.5 * s / whole)
		end
		-- As much as the water moves a stem at `s`: not at all at its foot.
		local function sway(s: number): number
			local t = math.min(s / tall, 1)
			return 0.075 * tall * t * t
		end
		-- One limb has one sway from foot to end, squared, so a stem is one limb and blades follow the same law.
		Shapes.Limb(b, {
			At = points, Radius = radii, Sides = Pick(level, 5, 3, 3), Open = { 0.35, 1 }, Tip = { 0, 0.3 }, Own = 0.5, Sway = { 0, sway(tall) },
			Phase = 0, Thin = 0.3,
		})
		local from = tall * form.Crown * 0.9 + 0.6
		local count = math.max(math.floor((whole - from) * form.Blades * Pick(level, 1, 0.5, 0.2)), 3)
		for blade = 1, count do
			local key = stem * 1000 + blade
			local s = from + (whole - from) * (blade - 0.6 * Chance(seed, key, 3)) / count
			local foot = at(s)
			local t = s / whole
			local turn = blade * 2.4 + round
			local high = s > tall
			-- Under water they hang out and down a little, on the surface they lie flat.
			local way = (Round(turn) + v3(0, if high then -0.05 else 0.35 - 0.5 * Chance(seed, key, 4), 0)).Unit
			local long = form.Long * (0.65 + 0.6 * Chance(seed, key, 5)) * Pick(level, 1, 1.15, 1.5)
			local wide = form.Wide * (0.8 + 0.4 * Chance(seed, key, 6)) * Pick(level, 1, 1.5, 2.8)
			local bends = Pick(level, 5, 3, 2)
			local line, widths = {}, {}
			for bend = 0, bends do
				local k = bend / bends
				line[bend + 1] = foot + way * long * k + v3(0, if high then 0 else -0.55 * long * k * k, 0) + Round(turn + 1.57) * 0.07 * long * math.sin(k * 5 + key)
				widths[bend + 1] = wide * math.sin(math.clamp(k * 0.86 + 0.1, 0, 1) * math.pi) ^ 0.6
			end
			local side = Round(turn + 1.57)
			if not high then
				side = (side + v3(0, 0.5 * (Chance(seed, key, 7) - 0.5), 0)).Unit
			end
			local lit = 0.45 + 0.55 * t
			local first = b.Count
			Shapes.Blade(b, line, widths, side, Chance(seed, key, 8), 0, 0, 0.035, 1, { lit * 0.85, lit }, { 0.1 * t, 0.35 + 0.4 * t })
			-- A blade goes where its stem goes, and a little further.
			for index = first, b.Count - 1 do
				local k = (index - first) % ((bends + 1) * 2) // 2 / bends
				Mesh.Row(b, 1, sway(s) + 0.12 * k * long, -0.25 * k, 0.03 * k, 1, index)
			end
			-- The float at its foot.
			if level == 0 then
				Shapes.Limb(b, {
					At = { foot, foot + way * 0.05, foot + way * 0.11 }, Radius = { 0.008, 0.028, 0.01 }, Sides = 5, Open = { lit, lit }, Tip = { 0.5, 0.5 },
					Own = 0.9, Sway = { sway(s), sway(s) }, Thin = 0.6,
				})
			end
		end
	end
	return b
end

-- What a kelp wood looks like from above and afar: its ends on the surface, some 8 m wide.
function Weeds.Raft(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(900)
	for strand = 1, Pick(level, 34, 20, 12) do
		local turn, out = strand * 2.4 + seed, math.sqrt(strand / 34) * 4.2
		local foot = Round(turn) * out
		local way = (v3(0.2, 0, 1) + Round(turn * 3.1) * 0.7).Unit
		local long, wide = 1.6 + 2.2 * Chance(seed, strand, 1), Pick(level, 0.3, 0.45, 0.7) * (0.7 + 0.6 * Chance(seed, strand, 2))
		local line, widths = {}, {}
		for bend = 0, 3 do
			local k = bend / 3
			line[bend + 1] = foot + way * long * (k - 0.5) + v3(-way.Z, 0, way.X) * 0.25 * math.sin(k * 5 + strand)
			widths[bend + 1] = wide * (1 - 0.7 * math.abs(k - 0.4))
		end
		Shapes.Blade(b, line, widths, v3(-way.Z, 0, way.X), Chance(seed, strand, 3), 0.2, 0, 0.05, 0.8, { 1, 1 }, { 0.4, 0.6 })
	end
	return b
end

-- --- grass -------------------------------------------------------------------

-- A tuft of long blades that bow with the current, `tall` metres high and `wide` across.
function Weeds.Tuft(tall: number, wide: number, blades: number, broad: number, seed: number, level: number): Mesh.Builder
	local b = Mesh.New(1200)
	for blade = 1, math.max(math.floor(blades * Pick(level, 1, 0.55, 0.3)), 4) do
		local out = Round(blade * 2.4 + seed) * math.sqrt(blade / blades) * wide * 0.5
		local lean = Round(Chance(seed, blade, 1) * TAU)
		local high = tall * (0.55 + 0.5 * Chance(seed, blade, 2))
		local steps = Pick(level, 4, 3, 2)
		local line, widths = {}, {}
		for step = 0, steps do
			local t = step / steps
			line[step + 1] = out + lean * high * 0.32 * t * t + v3(0, high * (t - 0.12 * t * t) - 0.03, 0)
			widths[step + 1] = broad * Pick(level, 1, 1.6, 2.8) * (1 - 0.75 * t ^ 4)
		end
		Shapes.Blade(b, line, widths, v3(-lean.Z, 0, lean.X), Chance(seed, blade, 3), 0.42 * high, Chance(seed, blade, 4) * 0.4, 0.012, 1, { 0.25, 1 }, { 0, 1 })
	end
	return b
end

-- The ground that a meadow or a reef makes, from above: a flat patch some 10 m wide whose rim `Mat`'s look frays.
function Weeds.Mat(_seed: number, _level: number): Mesh.Builder
	local b = Mesh.New(60)
	local middle = Mesh.Point(b, Vector3.zero, Vector3.yAxis, 0.5, 0.5)
	Mesh.Row(b, 0, 1, 0, 0, 0)
	for index = 0, 11 do
		local way = Round(index / 12 * TAU)
		Mesh.Point(b, way * 5, Vector3.yAxis, way.X * 0.5 + 0.5, way.Z * 0.5 + 0.5)
		Mesh.Row(b, 0, 0, 0, 0, 0)
	end
	for index = 0, 11 do
		Mesh.Triangle(b, middle, middle + 1 + (index + 1) % 12, middle + 1 + index)
	end
	return b
end

-- --- weed on stones ------------------------------------------------------------

-- A bush that forks and forks again, with floats: wrack, and the weed of sandy bays. About 0.5 m high.
function Weeds.Wrack(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(2400)
	local function fork(foot: Vector3, way: Vector3, long: number, deep: number, key: number, high: number)
		local tip = foot + way * long
		local side = way:Cross(v3(math.sin(key), 0.3, math.cos(key)))
		side = if side.Magnitude > 1e-3 then side.Unit else Vector3.xAxis
		local wide = Pick(level, 0.026, 0.036, 0.06)
		local open0, open1 = 0.25 + 0.75 * high, math.min(0.4 + 0.75 * high, 1)
		Shapes.Blade(b, { foot, foot:Lerp(tip, 0.5) + side * 0.01, tip }, { wide * 0.8, wide * 1.2, wide }, side, Chance(seed, key, 1), 0.10 + 0.1 * high, high * 0.4, 0.008, 0.8, { open0, open1 }, { high * 0.6, high })
		if deep == 0 then
			return
		end
		for half = -1, 1, 2 do
			local next = (way + side * half * 0.55 + v3(0, 0.25, 0) + Round(key * 1.9 + half) * 0.25).Unit
			fork(tip, next, long * 0.78, deep - 1, key * 2 + (half + 1) // 2, math.min(high + 0.25, 1))
		end
	end
	for stem = 1, Pick(level, 9, 7, 6) do
		fork(v3(0, -0.02, 0) + Round(stem * 2.4) * 0.03, (Round(stem * 2.4 + seed) * (0.35 + 0.6 * Chance(seed, stem, 2)) + v3(0, 0.9, 0)).Unit, 0.15, Pick(level, 3, 2, 1), stem * 31 + 1, 0)
	end
	return b
end

-- Thin green leaves with a wavy rim, as sea lettuce has. 0.4 m wide.
function Weeds.Lettuce(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(1600)
	for leaf = 1, Pick(level, 7, 5, 4) do
		local turn = leaf * 2.4 + seed
		local out, across = Round(turn), Round(turn + 1.57)
		local long, wide = 0.2 + 0.12 * Chance(seed, leaf, 1), 0.13 + 0.08 * Chance(seed, leaf, 2)
		local rise = 0.5 + 0.8 * Chance(seed, leaf, 3)
		Shapes.Sheet(b, Pick(level, 7, 4, 2), Pick(level, 5, 3, 2), 0.002, function(u, v)
			local x = (u - 0.5) * 2
			local spread = wide * math.sin(math.clamp(v * 0.8 + 0.12, 0, 1) * math.pi) ^ 0.5
			local wave = 0.03 * v * math.sin(x * 7 + leaf) + 0.02 * math.abs(x) * math.sin(v * 11 + leaf)
			return out * long * v + across * spread * x + v3(0, rise * long * v * (1 - 0.35 * v) + wave - 0.01, 0) - out * 0.03 * x * x
		end, function(u, v)
			return 0.35 + 0.65 * v, v * 0.7, Chance(seed, leaf, 4), 0, 0.09 * v * v, 0.3 * v, 0.01 * v, 1
		end)
	end
	return b
end

-- A cluster of mussels and limpets, 0.4 m wide.
function Weeds.Shells(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(2400)
	for shell = 1, Pick(level, 40, 26, 14) do
		local turn = shell * 2.4 + seed
		local foot = Round(turn) * math.sqrt(shell / 40) * 0.2
		local lean = (Round(Chance(seed, shell, 1) * TAU) * 0.5 + Vector3.yAxis).Unit
		local own = Chance(seed, shell, 2)
		-- Limpets are low cones, and mussels stand on their pointed ends.
		local limpet = own > 0.75
		local tall = if limpet then 0.022 else 0.05 + 0.025 * Chance(seed, shell, 3)
		local wide = Pick(level, 1, 1.15, 1.5) * (if limpet then 0.022 else 0.014)
		Shapes.Limb(b, {
			At = { foot - lean * 0.01, foot + lean * tall * 0.55, foot + lean * tall }, Radius = if limpet then { wide * 1.3, wide * 0.8, wide * 0.1 } else { wide * 0.4, wide, wide * 0.7 },
			Sides = Pick(level, 6, 5, 3), Open = { 0.35, 1 }, Tip = { 0, if limpet then 0.9 else 0.35 }, Own = own, Flat = if limpet then 1 else 1.7, Dome = not limpet,
		})
	end
	return b
end

-- --- fresh water ---------------------------------------------------------------

-- Pondweed: stems with leaves round them that nearly reach the surface. 1 m high, and drawn out to the depth.
function Weeds.Pondweed(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(2600)
	for stem = 1, Pick(level, 5, 4, 3) do
		local out = Round(stem * 2.4 + seed)
		local tall = 0.7 + 0.3 * Chance(seed, stem, 1)
		local function at(t: number): Vector3
			return out * (0.05 + 0.16 * t * t) + v3(math.sin(t * 5 + stem) * 0.04 * t, tall * t - 0.02, math.cos(t * 6 + stem) * 0.04 * t)
		end
		local points, radii = {}, {}
		for step = 0, 5 do
			points[step + 1], radii[step + 1] = at(step / 5), 0.006
		end
		Shapes.Limb(b, { At = points, Radius = radii, Sides = 3, Open = { 0.3, 1 }, Tip = { 0, 0.4 }, Own = 0.4, Sway = { 0, 0.22 }, Thin = 0.5 })
		local leaves = Pick(level, 16, 9, 5)
		for leaf = 1, leaves do
			local t = leaf / leaves
			local foot, turn = at(t), leaf * 2.4 + stem
			local way = (Round(turn) + v3(0, 0.35, 0)).Unit
			local long = 0.17 * Pick(level, 1, 1.2, 1.6) * (1.1 - 0.5 * t)
			local first = b.Count
			Shapes.Blade(b, { foot, foot + way * long * 0.5, foot + way * long - v3(0, long * 0.2, 0) }, { 0.012, 0.045 * Pick(level, 1, 1.3, 2), 0.008 }, Round(turn + 1.57), Chance(seed, leaf, 2), 0, 0, 0.01, 1, { 0.3 + 0.7 * t, 0.3 + 0.7 * t }, { 0.3 * t, t })
			for index = first, b.Count - 1 do
				Mesh.Row(b, 1, 0.22 * t * t, 0, 0.01, 1, index)
			end
		end
	end
	return b
end

-- Water lilies: round leaves on the surface, with a cut from the rim to the stalk, and one or two flowers. The stalks go down.
function Weeds.Lily(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(1600)
	for leaf = 1, 8 do
		local turn = leaf * 2.4 + seed
		local middle = Round(turn) * math.sqrt(leaf - 0.4) * 0.36 + v3(0, 0.012 + 0.004 * (leaf % 3), 0)
		local wide = 0.17 + 0.1 * Chance(seed, leaf, 1)
		local cut = Chance(seed, leaf, 2) * TAU
		local sides = Pick(level, 16, 9, 6)
		local own = Chance(seed, leaf, 3)
		for face = 1, -1, -2 do
			local heart = Mesh.Point(b, middle, v3(0, face, 0), 0.5, 0)
			Mesh.Row(b, 0, if face > 0 then 1 else 0.6, 0, own, 0)
			Mesh.Row(b, 1, 0, turn, 0.004, 0.8)
			local first = b.Count
			for index = 0, sides do
				local round = cut + 0.16 + (TAU - 0.32) * index / sides
				Mesh.Point(b, middle + Round(round) * wide + v3(0, 0.012, 0), v3(0, face, 0) + Round(round) * 0.12, index / sides, 1)
				Mesh.Row(b, 0, if face > 0 then 1 else 0.6, 0.35, own, 0)
				Mesh.Row(b, 1, 0, turn, 0.006, 0.8)
			end
			for index = first, first + sides - 1 do
				if face > 0 then
					Mesh.Triangle(b, heart, index + 1, index)
				else
					Mesh.Triangle(b, heart, index, index + 1)
				end
			end
		end
		if level < 2 then
			local down = middle * 0.25 - v3(0, 1.5, 0)
			Shapes.Limb(b, { At = { down, middle * 0.7 - v3(0, 0.6, 0), middle }, Radius = { 0.007, 0.006, 0.006 }, Sides = 3, Open = { 0.3, 0.7 }, Tip = { 0, 0 }, Own = own, Sway = { 0.05, 0 }, Thin = 0.5 })
		end
	end
	return b
end

-- The flower of a lily, open to the sky, 0.16 m wide.
function Weeds.Blossom(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(400)
	for ring = 0, Pick(level, 2, 1, 1) do
		for petal = 1, 7 do
			local turn = petal / 7 * TAU + ring * 0.45 + seed
			local out = Round(turn)
			local lift, long = 0.35 + ring * 0.55, 0.095 - ring * 0.018
			Shapes.Blade(b, { v3(0, 0.02, 0) + out * 0.008, v3(0, 0.02 + long * lift * 0.4, 0) + out * long * 0.6, v3(0, 0.02 + long * lift, 0) + out * long }, { 0.018, 0.036, 0.006 }, Round(turn + 1.57), 0.8, 0, 0, 0, 0.7, { 0.8, 1 }, { 0.6, 1 })
		end
	end
	return b
end

-- --- the deep --------------------------------------------------------------------

-- Tube worms: white tubes in a bundle, and a red plume out of each. 1.2 m high.
function Weeds.Worms(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(2600)
	for tube = 1, Pick(level, 14, 9, 6) do
		local out = Round(tube * 2.4 + seed)
		local far = math.sqrt(tube) * 0.07
		local tall = (0.45 + 0.75 * Chance(seed, tube, 1)) * (1.1 - far)
		local lean = out * (0.1 + 0.25 * Chance(seed, tube, 2))
		local top = out * far + lean * tall + v3(0, tall, 0)
		local way = (lean + Vector3.yAxis).Unit
		Shapes.Limb(b, { At = { out * far - v3(0, 0.05, 0), out * far + lean * tall * 0.4 + v3(0, tall * 0.5, 0), top }, Radius = { 0.018, 0.021, 0.026 }, Sides = Pick(level, 7, 5, 3), Open = { 0.3, 1 }, Tip = { 0, 0.1 }, Own = 0, Hollow = true })
		for feather = 1, Pick(level, 6, 4, 3) do
			local turn = feather * 2.4
			local bend = (way + Round(turn) * 0.45).Unit
			Shapes.Blade(b, { top - way * 0.02, top + bend * 0.09, top + bend * 0.19 }, { 0.02, 0.05, 0.012 }, Round(turn + 1.57), 1, 0.03, tube, 0.01, 1, { 0.7, 1 }, { 1, 1 })
		end
	end
	return b
end

-- A glass sponge: a stalk and a pale cup with a net in it. 0.9 m high.
function Weeds.Glass(seed: number, level: number): Mesh.Builder
	local b = Mesh.New(1200)
	local lean = Round(seed * 2.1) * 0.08
	Shapes.Limb(b, { At = { v3(0, -0.05, 0), lean * 0.4 + v3(0, 0.25, 0), lean + v3(0, 0.45, 0) }, Radius = { 0.02, 0.014, 0.03 }, Sides = Pick(level, 6, 4, 3), Open = { 0.5, 0.8 }, Tip = { 0, 0.2 }, Own = 0.5, Hollow = true })
	Shapes.Sheet(b, Pick(level, 18, 11, 7), Pick(level, 7, 4, 3), 0.012, function(u, v)
		local wide = 0.03 + 0.17 * math.sin(math.clamp(v * 0.62 + 0.05, 0, 1) * math.pi) ^ 0.8 * (1 + 0.08 * math.sin(u * TAU * 5))
		return lean + v3(0, 0.43 + 0.46 * v, 0) + Round(u * TAU) * wide
	end, function(_u, v, back)
		return if back then 0.5 else 0.6 + 0.4 * v, v, 0.5, 0, 0.01 * v, 0, 0, 1
	end)
	return b
end

return Weeds
