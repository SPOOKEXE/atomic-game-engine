--!strict
-- A leopard tortoise: a high dome of humped plates, buff with dark blotches, on legs like posts. It goes about alone,
-- slowly, and does not run from anybody.

local Fur = require(script.Parent.Parent.PlanetLife.Fur)
local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)

local c, soft = Color3.new, Fur.Soft

-- The shell: its middle, and half its size to the side, up and along.
local MIDDLE, HALF = Vector3.new(0, 0.128, 0.020), Vector3.new(0.190, 0.182, 0.262)

-- The way from the shell's middle to that of each plate: five along the back, four on each flank, and a row round the rim.
local PLATES: { Vector3 } = {}
do
	local function plate(along: number, round: number)
		local a, r = along * math.pi / 2, round * math.pi / 2
		table.insert(PLATES, Vector3.new(math.cos(a) * math.sin(r), math.cos(a) * math.cos(r), math.sin(a)))
	end
	for index = -2, 2 do
		plate(index * 0.33, 0)
	end
	for side = -1, 1, 2 do
		for index = 0, 3 do
			plate(-0.50 + index * 0.33, side * 0.58)
		end
		for index = 0, 8 do
			local turn = (index + 0.5) / 9 * math.pi
			table.insert(PLATES, Vector3.new(side * math.sin(turn), 0.12, -math.cos(turn)).Unit)
		end
	end
end

-- How far a plate goes from its middle `from` along `way`: to where the next one is as near, or to the rim.
local function reach(from: Vector3, way: Vector3): number
	local best = if way.Y < -1e-4 then from.Y / -way.Y else 2
	for _, other in PLATES do
		local to = other - from
		local gains = way:Dot(to)
		if gains > 1e-4 then
			best = math.min(best, -from:Dot(to) / gains)
		end
	end
	return best
end

-- The place on the shell for a way out of its middle, `much` times as far as the plain dome.
local function shell(way: Vector3, much: number): Vector3
	local rim = 1 - soft(0, 0.32, way.Y)
	-- Nicked over the neck, and drawn down over the tail.
	local front, behind = soft(-0.86, -0.99, way.Z), soft(0.80, 1, way.Z)
	return MIDDLE + way * HALF * (much + 0.06 * rim) + Vector3.new(0, front * 0.030 - behind * 0.020 - rim * 0.016, front * 0.012)
end

local Tortoise: Kinds.Species = {
	Name = "Scrub Tortoise",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 150,
	Count = { 1, 1 },
	Spread = 1,
	Roam = 14,
	Length = 0.55,
	Size = { 1.1, 1.5 },
	Speed = { 0.11, 0.18, 0.26 },
	Stride = { 0.15, 0.17, 0.19 },
	Lift = 0.018,
	Feed = { 0.95, -0.25 },
	Lie = 0.055,
	Stay = 40,
	Feeding = 0.5,
	Lying = 0.2,
	Shy = 0,
	Reach = 75,
	Slope = 22,
	Coat = {
		Pattern = "Scales",
		PatternSize = 0.016,
		PatternColour = c(0.10, 0.075, 0.05),
		Roughness = 0.6,
		Shag = 0,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			if part == "Eye" then
				return c(0.012, 0.009, 0.007)
			end
			local skin = Fur.Worn(c(0.300, 0.225, 0.135), p, 0.03, 0.25)
			if part == "Leg" then
				return skin:Lerp(c(0.09, 0.07, 0.05), soft(0.022, 0.006, p.Y) * 0.7)
			elseif part == "Body" or part == "Tail" then
				return skin
			end
			local buff, dark = Fur.Worn(c(0.44, 0.290, 0.125), p, 0.05, 0.2), c(0.034, 0.024, 0.018)
			if part == "Seam" then
				return dark
			elseif part == "Far" then
				return buff:Lerp(dark, 0.15 + 0.7 * soft(-0.1, 0.1, math.noise(p.X * 17 + 2.7, p.Y * 17, p.Z * 17)))
			end
			-- Blotches round a plain middle, nearly all of them towards the seam.
			local ink = math.noise(p.X * 41 + 5.1, p.Y * 41, p.Z * 41 + 2.2)
			return buff:Lerp(dark, if part == "Outer" then 0.25 + 0.7 * soft(-0.15, 0.05, ink) elseif part == "Inner" then soft(0.15, 0.3, ink) * 0.8 else 0)
		end,
		Marks = function(_p: Vector3, _out: Vector3, part: string): number
			return if part == "Leg" or part == "Body" then 0.6 else 0
		end,
	},
	Build = function(body: any, level: number)
		-- The trunk is under the shell from the fifth row on.
		body.Spine({ Sides = ({ 9, 7, 4 })[level], Head = 3, Neck = 5, Rows = {
			{ -0.372, 0.150, 0.0130, 0.0110, 0.0110 },
			{ -0.352, 0.156, 0.0270, 0.0220, 0.0210 },
			{ -0.312, 0.160, 0.0320, 0.0270, 0.0250 },
			{ -0.268, 0.146, 0.0265, 0.0240, 0.0250 },
			{ -0.215, 0.122, 0.0420, 0.0400, 0.0400 },
			{ -0.140, 0.112, 0.1200, 0.0400, 0.0560 },
			{ 0.020, 0.112, 0.1650, 0.0400, 0.0600 },
			{ 0.180, 0.112, 0.1300, 0.0400, 0.0560 },
			{ 0.262, 0.112, 0.0300, 0.0200, 0.0300 },
		} })
		-- A dark dome under the plates, which shows in the seams, and closes the shell below. Far off it is all there is.
		local rings, sides = ({ 5, 4, 6 })[level], ({ 18, 12, 14 })[level]
		local last: { number } = {}
		for ring = 0, rings do
			local rise = if ring == 0 then 0 else (ring - 1) / (rings - 1) * math.pi / 2
			local now: { number } = {}
			for side = 0, sides - 1 do
				local turn = side / sides * 2 * math.pi
				local way = Vector3.new(math.cos(rise) * math.sin(turn), math.sin(rise), math.cos(rise) * math.cos(turn))
				local at = if ring == 0 then shell(way, 0.80) - Vector3.yAxis * 0.012 else shell(way, if level == 3 then 1.02 else 0.955)
				now[side + 1] = body.Point(at, if ring == 0 then -Vector3.yAxis else way, if level == 3 and ring > 0 then "Far" else "Seam")
			end
			for side = 1, sides do
				if ring > 0 then
					local next = side % sides + 1
					body.Triangle(last[side], last[next], now[next])
					body.Triangle(last[side], now[next], now[side])
				end
			end
			last = now
		end
		-- Each plate: a hump of rings from its middle to its seam, as {share of the way, height, lean of its skin, part}.
		-- With few corners plates reach over their seams, or one sees through between them.
		local corners = ({ 10, 7, 5 })[level]
		local hump: { { any } } = if level == 1
			then { { 0.50, 1.052, 0.25, "Inner" }, { 0.88, 1.018, 0.55, "Outer" }, { 0.99, 0.975, 0.50, "Seam" } }
			else { { 0.80, 1.025, 0.40, "Outer" }, { 1.08, 0.972, 0.50, "Seam" } }
		for _, from in if level < 3 then PLATES else {} do
			local across = (if from.Y > 0.95 then Vector3.zAxis else Vector3.yAxis):Cross(from).Unit
			local up = from:Cross(across)
			local normal = (from / HALF).Unit
			local middle = body.Point(shell(from, 1.062), normal, "Middle")
			local inner: { number }? = nil
			local ways, far = {}, {}
			for corner = 1, corners do
				local turn = (corner - 0.5) / corners * 2 * math.pi
				ways[corner] = across * math.cos(turn) + up * math.sin(turn)
				far[corner] = reach(from, ways[corner])
			end
			for _, ring in hump do
				local now: { number } = {}
				for corner = 1, corners do
					local way = (from + ways[corner] * far[corner] * ring[1]).Unit
					now[corner] = body.Point(shell(way, ring[2]), ((way / HALF).Unit + ways[corner] * ring[3]).Unit, ring[4])
				end
				for corner = 1, corners do
					local next = corner % corners + 1
					if inner == nil then
						body.Triangle(middle, now[corner], now[next])
					else
						body.Triangle(inner[corner], now[corner], now[next])
						body.Triangle(inner[corner], now[next], inner[next])
					end
				end
				inner = now
			end
		end
		body.Legs({ Front = true, Knee = 2, Ankle = 4, Sprawl = 0.5, Rows = {
			{ 0.120, -0.120, 0.0280, 0.0340, 0.0340, 0.085 },
			{ 0.088, -0.166, 0.0300, 0.0360, 0.0340, 0.128 },
			{ 0.048, -0.172, 0.0260, 0.0290, 0.0290, 0.140 },
			{ 0.014, -0.170, 0.0270, 0.0310, 0.0290, 0.141 },
			{ 0.000, -0.176, 0.0250, 0.0310, 0.0260, 0.141 },
		} })
		body.Legs({ Front = false, Knee = 2, Ankle = 4, Sprawl = 0.5, Rows = {
			{ 0.115, 0.140, 0.0280, 0.0360, 0.0360, 0.075 },
			{ 0.085, 0.158, 0.0310, 0.0370, 0.0370, 0.116 },
			{ 0.046, 0.180, 0.0270, 0.0300, 0.0300, 0.128 },
			{ 0.014, 0.180, 0.0280, 0.0310, 0.0300, 0.130 },
			{ 0.000, 0.174, 0.0260, 0.0310, 0.0270, 0.130 },
		} })
		body.Tail({ Lift = 0, Sway = 0.3, Rows = {
			{ 0.245, 0.100, 0.0160, 0.0150, 0.0150 },
			{ 0.285, 0.080, 0.0100, 0.0100, 0.0100 },
			{ 0.305, 0.062, 0.0020, 0.0020, 0.0020 },
		} })
		body.Eyes({ At = Vector3.new(0.0255, 0.1660, -0.3400), Radius = 0.0058 })
	end,
}

return Tortoise
