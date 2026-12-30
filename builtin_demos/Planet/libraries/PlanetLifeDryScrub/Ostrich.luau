--!strict
-- The ostrich: a bird taller than a man on bare legs, with a bare neck. The cock is black with white plumes in wing and
-- tail, the hens are grey-brown.

local Fur = require(script.Parent.Parent.PlanetLife.Fur)
local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)

local c, soft = Color3.new, Fur.Soft
local BLACK = c()

local SPINE = {
	{ -0.815, 2.262, 0.013, 0.007, 0.007 },
	{ -0.778, 2.270, 0.025, 0.013, 0.013 },
	{ -0.728, 2.290, 0.032, 0.025, 0.024 },
	{ -0.668, 2.312, 0.041, 0.038, 0.036 },
	{ -0.612, 2.292, 0.034, 0.036, 0.036 },
	{ -0.580, 2.200, 0.027, 0.028, 0.029 },
	{ -0.556, 1.950, 0.029, 0.031, 0.031 },
	{ -0.572, 1.690, 0.035, 0.038, 0.040 },
	{ -0.545, 1.490, 0.055, 0.058, 0.064 },
	{ -0.440, 1.345, 0.118, 0.110, 0.130 },
	{ -0.270, 1.265, 0.205, 0.190, 0.200 },
	{ -0.020, 1.240, 0.262, 0.240, 0.225 },
	{ 0.220, 1.245, 0.252, 0.225, 0.205 },
	{ 0.420, 1.245, 0.165, 0.150, 0.145 },
	{ 0.540, 1.250, 0.045, 0.045, 0.045 },
}

local Ostrich: Kinds.Species = {
	Name = "Scrub Ostrich",
	Rig = "Bird",
	Way = "Herd",
	PerKm2 = 20,
	Count = { 4, 9 },
	Spread = 16,
	Roam = 80,
	Length = 1.2,
	Size = { 1.08, 1.2 },
	Speed = { 1.35, 4.5, 13 },
	Stride = { 1.5, 2.5, 4.4 },
	Lift = 0.13,
	Feed = { 2.2, -0.75, 0.55 },
	Lie = 0.72,
	Stay = 70,
	Feeding = 0.4,
	Lying = 0.12,
	Shy = 24,
	Reach = 320,
	Slope = 22,
	Variants = { { Share = 0.34 }, { Share = 0.66, Size = 0.95 } },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.075,
		PatternColour = c(0.300, 0.235, 0.170),
		Roughness = 0.94,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local cock = variant == 1
			if part == "Eye" then
				return c(0.02, 0.011, 0.006)
			end
			local plume = if cock then c(0.017, 0.016, 0.018) else c(0.140, 0.102, 0.070)
			local white = if cock then c(0.66, 0.63, 0.57) else c(0.36, 0.30, 0.235)
			local bare = if cock then c(0.42, 0.265, 0.205) else c(0.33, 0.245, 0.190)
			if part == "PlumeRoot" then
				return BLACK:Lerp(white, 0.62)
			elseif part == "PlumeLock" then
				return white
			elseif part == "Leg" then
				local colour = Fur.Worn(bare, p, 0.1, 0.16)
				-- Scales down the front of the shank, darker feet.
				colour = colour:Lerp(if cock then c(0.44, 0.20, 0.145) else c(0.24, 0.185, 0.145), soft(0.60, 0.50, p.Y) * soft(0.2, -0.5, out.Z) * 0.8)
				return colour:Lerp(c(0.12, 0.092, 0.075), soft(0.07, 0.02, p.Y) * 0.7)
			end
			if part == "Lock" then
				return if cock then c(0.028, 0.026, 0.029) else c(0.165, 0.118, 0.080)
			elseif part == "Root" then
				return BLACK:Lerp(plume, 0.62)
			end
			local colour = Fur.Worn(plume, p, 0.12, 0.35)
			-- The neck is bare with thin down on it, and the feathers begin at its foot with a ragged edge.
			local edge = 1.53 + 0.05 * math.noise(p.X * 30, p.Z * 30, 1.7)
			local neck = bare:Lerp(c(0.30, 0.25, 0.21), 0.55)
			neck = Fur.Worn(neck, p, 0.05, 0.2)
			colour = colour:Lerp(neck, soft(edge - 0.02, edge + 0.03, p.Y))
			if cock then
				-- A white ring where the two meet.
				colour = colour:Lerp(white, soft(0.030, 0.015, math.abs(p.Y - edge - 0.02)) * 0.8)
			end
			if p.Y > 2.15 then
				-- A dark cap of bristles, pale round the eye, a horn-coloured beak.
				colour = colour:Lerp(c(0.10, 0.075, 0.058), soft(0.35, 0.8, out.Y) * soft(-0.70, -0.66, p.Z))
				local eye = (Vector3.new(math.abs(p.X), p.Y, p.Z) - Vector3.new(0.037, 2.318, -0.688)).Magnitude
				colour = colour:Lerp(c(0.40, 0.34, 0.29), soft(0.034, 0.022, eye) * 0.7)
				colour = colour:Lerp(if cock then c(0.46, 0.27, 0.18) else c(0.27, 0.21, 0.155), soft(-0.728, -0.752, p.Z))
				colour = colour:Lerp(c(0.06, 0.04, 0.032), soft(0.005, 0.002, math.abs(p.Y - 2.266 - (p.Z + 0.80) * 0.12)) * soft(-0.70, -0.73, p.Z) * 0.8)
			end
			return colour
		end,
		Marks = function(p: Vector3, _out: Vector3, part: string, variant: number): number
			return if part == "Body" then soft(1.55, 1.46, p.Y) * (if variant == 1 then 0.10 else 0.55) else 0
		end,
	},
	Build = function(body: any, level: number)
		body.Spine({ Rows = SPINE, Head = 5, Neck = 9, Pivot = { 1.36, -0.45 } })
		-- Thigh, drumstick, the joint that bends back, a long shank and two toes.
		body.Legs({ Front = false, Knee = 5, Ankle = 7, Rows = {
			{ 1.130, 0.075, 0.075, 0.130, 0.130, 0.090 },
			{ 0.990, 0.045, 0.092, 0.140, 0.135, 0.140 },
			{ 0.830, 0.050, 0.066, 0.092, 0.092, 0.135 },
			{ 0.690, 0.092, 0.036, 0.046, 0.050, 0.125 },
			{ 0.570, 0.135, 0.035, 0.036, 0.043, 0.120 },
			{ 0.430, 0.110, 0.0215, 0.024, 0.026, 0.115 },
			{ 0.080, 0.045, 0.0240, 0.025, 0.027, 0.110 },
			{ 0.030, 0.000, 0.0330, 0.026, 0.026, 0.110 },
			{ 0.012, -0.080, 0.0300, 0.012, 0.012, 0.106 },
			{ 0.000, -0.160, 0.0120, 0.005, 0.005, 0.102 },
		} })
		-- Loose feathers that hang over one another, down over the root of the thigh.
		Fur.Cover(body, SPINE, { Many = { 480, 170, 0 }, From = 9.6, To = 14.6, Low = -0.72, High = 0.98, Long = 0.150, Wide = 0.042, Lift = 0.016, Out = 0.004, Fall = 0.55, Seed = 11 })
		-- The wing is a pad on the flank, and long plumes fall from its hind edge.
		body.Horn({ Pair = true, Skin = 0, Part = "Body", Sides = ({ 9, 7, 4 })[level], Rows = {
			{ 0.196, 1.270, -0.240, 0.020, 0.050 },
			{ 0.224, 1.282, -0.100, 0.044, 0.118 },
			{ 0.226, 1.285, 0.060, 0.054, 0.148 },
			{ 0.206, 1.275, 0.220, 0.048, 0.122 },
			{ 0.168, 1.262, 0.350, 0.018, 0.045 },
		} })
		local random = Random.new(5)
		local many = ({ 46, 22, 9 })[level]
		local wide = 0.058 * math.sqrt(46 / many)
		for side = -1, 1, 2 do
			-- Coverts, so that the pad has no edge.
			for index = 1, ({ 66, 18, 0 })[level] do
				local along, high = ((index * 0.7549) % 1) * 1.9 - 1, ((index * 0.5698) % 1) * 1.7 - 0.85
				local round = math.sqrt(math.max(1 - along * along - high * high, 0.02))
				local root = Vector3.new(side * (0.206 + 0.066 * round), 1.285 + 0.150 * high, 0.060 + 0.290 * along)
				local way = Vector3.new(side * 0.10, -0.42, 1).Unit
				Fur.Lock(body, root, root + way * 0.15 * random:NextNumber(0.8, 1.2), Vector3.new(side, 0.25 + 0.4 * high, 0.1).Unit, if level == 1 then 0.050 else 0.095)
			end
			for index = 1, many do
				local t = (index - 0.5) / many
				local row = index % 3
				local root = Vector3.new(side * (0.262 - 0.075 * t), 1.180 - 0.028 * row + 0.115 * t, 0.030 + 0.330 * t - 0.03 * row)
				local long = (0.27 + 0.05 * row) * random:NextNumber(0.85, 1.15)
				local way = Vector3.new(side * random:NextNumber(-0.05, 0.10), -0.95 + 0.55 * t + random:NextNumber(-0.1, 0.1), 0.45 + 0.75 * t).Unit
				Fur.Lock(body, root, root + way * long, Vector3.new(side, 0.12, 0.15).Unit, wide, true, "Plume")
			end
		end
		-- The tail: a drooping bunch.
		many = ({ 34, 18, 8 })[level]
		wide = 0.075 * math.sqrt(34 / many)
		for index = 1, many do
			local across = ((index * 0.618) % 1) * 2 - 1
			local up = ((index * 0.382 + 0.2) % 1)
			local root = Vector3.new(across * 0.085, 1.235 + 0.060 * up, 0.455 + 0.03 * up)
			local way = Vector3.new(across * 0.45, -0.75 + 1.0 * up, 0.85).Unit
			Fur.Lock(body, root, root + way * (0.30 + 0.07 * random:NextNumber()), Vector3.new(across * 0.9, 0.7, 0.3).Unit, wide, true, "Plume")
		end
		body.Eyes({ At = Vector3.new(0.0345, 2.3185, -0.690), Radius = 0.0125 })
	end,
}

return Ostrich
