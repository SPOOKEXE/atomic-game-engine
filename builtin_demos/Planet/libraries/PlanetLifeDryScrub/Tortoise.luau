--!strict
-- A leopard tortoise: a high dome of humped plates, buff with dark blotches, on legs like posts. It goes about alone,
-- slowly, and does not run from anybody.

local Fur = require(script.Parent.Parent.PlanetLife.Fur)
local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)

local c, soft = Color3.new, Fur.Soft

-- The shell: its middle, and half its size to the side, up and along.
local MIDDLE, HALF = Vector3.new(0, 0.128, 0.020), Vector3.new(0.190, 0.182, 0.262)

-- The middle of each plate on the dome: five along the back, four on each flank, and a row round the rim.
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
			plate(-0.50 + index * 0.33, side * 0.60)
		end
		for index = 0, 8 do
			local turn = (index + 0.5) / 9 * math.pi
			table.insert(PLATES, Vector3.new(side * math.sin(turn) * 0.985, 0.13, -math.cos(turn) * 0.985))
		end
	end
end

-- How far a way out of the shell's middle is from its plate's middle, and by how much that is nearer than the next.
local function plates(way: Vector3): (number, number)
	local best, second = 9, 9
	for _, one in PLATES do
		local far = (one - way).Magnitude
		if far < best then
			best, second = far, best
		elseif far < second then
			second = far
		end
	end
	return best, second - best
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
			if part ~= "Shell" then
				return skin:Lerp(c(0.09, 0.07, 0.05), part == "Leg" and soft(0.022, 0.006, p.Y) * 0.7 or 0)
			end
			local buff, dark = c(0.42, 0.285, 0.130), c(0.050, 0.034, 0.024)
			local best, edge = plates(((p - MIDDLE) / HALF).Unit)
			-- Blotches all over a plate, thicker towards its seam; the middle is clean and pale.
			local blotch = math.noise(p.X * 34 + 5.1, p.Y * 34, p.Z * 34 + 2.2) + 0.55 * math.noise(p.X * 70, p.Y * 70 + 3.3, p.Z * 70)
			local colour = Fur.Worn(buff, p, 0.06, 0.18):Lerp(dark, soft(0.02, 0.16, blotch) * soft(0.05, 0.16, best) * 0.92)
			return colour:Lerp(dark, soft(0.050, 0.012, edge) * 0.9)
		end,
		Marks = function(_p: Vector3, _out: Vector3, part: string): number
			return if part == "Leg" or part == "Body" then 0.6 else 0
		end,
	},
	Build = function(body: any, level: number)
		-- The trunk is under the shell from the fifth row on.
		body.Spine({ Head = 3, Neck = 5, Rows = {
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
		-- The dome is laid ring by ring from the rim to its top, with a hump for each plate and a flared rim.
		local rings, sides = ({ 15, 8, 4 })[level], ({ 44, 22, 10 })[level]
		local places: { { Vector3 } } = {}
		for ring = 0, rings do
			places[ring] = {}
			-- Ring 0 is drawn in under the rim.
			local rise = if ring == 0 then -0.16 else (ring - 1) / (rings - 1) * math.pi / 2
			for side = 0, sides - 1 do
				local turn = side / sides * 2 * math.pi
				local way = Vector3.new(math.cos(rise) * math.sin(turn), math.sin(rise), math.cos(rise) * math.cos(turn))
				local best = plates(way)
				local much = if ring == 0 then 0.86 else 1 + 0.075 * soft(0.26, 0.0, best) + 0.06 * soft(0.34, 0.0, rise)
				local at = MIDDLE + way * HALF * much
				-- Nicked over the neck and drawn down over the tail.
				local front = soft(-0.86, -0.99, way.Z)
				places[ring][side] = at + Vector3.new(0, front * 0.032 - soft(0.80, 1, way.Z) * 0.020 - (if ring <= 1 then 0.022 else 0), front * 0.012)
			end
		end
		local first: { { number } } = {}
		for ring = 0, rings do
			first[ring] = {}
			for side = 0, sides - 1 do
				local here = places[ring]
				local turn = here[(side + 1) % sides] - here[(side - 1) % sides]
				local along = places[math.min(ring + 1, rings)][side] - places[math.max(ring - 1, 0)][side]
				local normal = turn:Cross(along)
				normal = if ring == rings or normal.Magnitude < 1e-9 then Vector3.yAxis else normal.Unit
				if normal:Dot(here[side] - MIDDLE) < 0 then
					normal = -normal
				end
				first[ring][side] = body.Point(here[side], normal, "Shell")
			end
		end
		for ring = 0, rings - 1 do
			for side = 0, sides - 1 do
				local next = (side + 1) % sides
				local a, b, d, e = first[ring][side], first[ring][next], first[ring + 1][side], first[ring + 1][next]
				body.Triangle(a, b, e)
				if ring < rings - 1 then
					body.Triangle(a, e, d)
				end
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
