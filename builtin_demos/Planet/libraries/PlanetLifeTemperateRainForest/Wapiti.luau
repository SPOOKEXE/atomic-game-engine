--!strict
-- Wapiti: a third heavier than a red deer, and of two colours. A tan trunk between a dark neck and dark legs, and a cream
-- rump, which are what one sees of them between dark trunks. The bull's antlers sweep back over its shoulders, with every
-- point on their front.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Fur = require(script.Parent.Parent.PlanetLife.Fur)
local Tones = require(script.Parent.Tones)

local c, soft, uneven, times, far = Color3.new, Tones.Soft, Tones.Uneven, Tones.Times, Tones.Far

local Wapiti: Kinds.Species = {
	Name = "Rainwood Wapiti",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 60,
	Count = { 6, 11 },
	Spread = 15,
	Roam = 70,
	Length = 2.25,
	Size = { 0.95, 1.06 },
	Speed = { 1.2, 3.4, 12 },
	Stride = { 1.5, 2.8, 5 },
	Lift = 0.13,
	Feed = { 1.52, -0.18 },
	Lie = 0.62,
	Stay = 80,
	Feeding = 0.45,
	Lying = 0.12,
	Shy = 16,
	Reach = 180,
	Slope = 30,
	Wade = 0.5,
	Variants = { { Share = 0.2, Size = 1.05 }, { Share = 0.58, Size = 0.9 }, { Share = 0.22, Size = 0.56 } },
	Coat = {
		Roughness = 0.92,
		Shag = 1.5,
		Pattern = "Spots",
		PatternSize = 0.15,
		PatternColour = c(0.62, 0.53, 0.40),
		Marks = function(p: Vector3, out: Vector3, part: string, variant: number): number
			-- Only a calf has spots, on back and flanks.
			return if variant == 3 and part ~= "Leg" then soft(-0.6, -0.4, p.Z) * soft(-0.25, 0.1, out.Y) * 0.7 else 0
		end,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local black, pale = c(0.014, 0.012, 0.011), c(0.40, 0.32, 0.22)
			if part == "Eye" then
				return c(0.012, 0.008, 0.006)
			elseif part == "Horn" then
				-- Dark brown beams with white ends.
				local tip = math.max(soft(-1.32, -1.46, p.Z), soft(2.50, 2.78, p.Y + 0.25 * math.max(-0.6 - p.Z, 0)))
				return c(0.135, 0.085, 0.048):Lerp(c(0.62, 0.54, 0.41), tip)
			end
			local tan = if variant == 1 then c(0.460, 0.330, 0.185) elseif variant == 2 then c(0.410, 0.275, 0.150) else c(0.40, 0.245, 0.120)
			local dark = if variant == 1 then c(0.085, 0.053, 0.033) elseif variant == 2 then c(0.145, 0.092, 0.054) else c(0.190, 0.115, 0.062)
			if part == "Ear" then
				return dark:Lerp(pale, soft(0.0, -0.5, out.Z) * 0.75)
			elseif part == "Tail" then
				return c(0.44, 0.31, 0.17)
			elseif part == "Leg" then
				-- Shoulder and haunch are the trunk's, and turn dark on the way down.
				local high = 0.94 + 0.10 * uneven(p, 0.12)
				local colour = tan:Lerp(times(tan, 0.55), 0.2 + uneven(p, 0.24) * 0.5):Lerp(dark, soft(high, high - 0.24, p.Y))
				colour = colour:Lerp(dark, soft(0.1, -0.7, out.X * math.sign(p.X)) * 0.6)
				colour = colour:Lerp(times(dark, 1.8), soft(0.50, 0.30, p.Y) * soft(-0.2, 0.7, out.Z))
				return colour:Lerp(black, soft(0.066, 0.050, p.Y))
			end
			local colour = tan:Lerp(times(tan, 0.55), uneven(p, 0.24) * 0.5)
			colour = colour:Lerp(times(tan, 1.3), soft(0.25, 0.75, out.Y) * soft(1.02, 0.9, out.Y) * 0.45)
			-- A dark line on the back and a dark belly.
			colour = colour:Lerp(dark, soft(0.93, 1, out.Y) * 0.4)
			colour = colour:Lerp(dark, soft(-0.35, -0.8, out.Y) * 0.9)
			-- The neck: dark from the withers on, slanted down to the breast.
			local cape = p.Z + 0.55 * (p.Y - 1.2) + 0.06 * uneven(p, 0.1)
			colour = colour:Lerp(dark, soft(-0.36, -0.56, cape) * (0.86 + 0.14 * soft(0.3, -0.4, out.Y)))
			-- The rump: cream, with a dark rim.
			local rump = p.Z + 0.16 * math.min(p.Y - 1.12, 0)
			colour = colour:Lerp(dark, soft(0.565, 0.60, rump) * 0.55)
			colour = colour:Lerp(c(0.72, 0.62, 0.44), soft(0.615, 0.65, rump))
			if part == "Lock" then
				-- The foot of a lock has the colour of the skin it grows from, so only its end is seen.
				colour = times(colour, 0.70 + 0.75 * uneven(p * 7, 0.3))
			end
			if p.Z < -1.0 and p.Y > 1.5 then
				-- A dark face, paler at the cheek and round the eye, light under the chin, and a black wet nose.
				local nose = if variant == 3 then p.Z - 0.07 else p.Z
				colour = colour:Lerp(times(dark, 1.9), soft(0.2, 0.8, math.abs(out.X)) * soft(-1.04, -1.12, p.Z) * soft(-1.36, -1.24, p.Z) * 0.6)
				colour = colour:Lerp(pale, soft(0.066, 0.030, far(p, 0.070, 1.790, -1.150)) * 0.7)
				colour = colour:Lerp(pale, soft(-0.3, -0.8, out.Y) * soft(-1.30, -1.40, nose) * 0.8)
				colour = colour:Lerp(black, soft(-1.430, -1.452, nose) * soft(-0.6, -0.1, out.Y))
			end
			return colour
		end,
	},
	Build = function(body: any, level: number, variant: number)
		-- A bull has a thick neck; a calf a shallow belly, a thin neck and a short face.
		local bull, calf = variant == 1, variant == 3
		local neck = if bull then 1.22 elseif calf then 0.84 else 0.92
		local belly = if calf then 0.80 else 1
		local short = if calf then 0.07 else 0
		local rows = {
			{ -1.470 + short, 1.622, 0.018, 0.015, 0.016 },
			{ -1.452 + short, 1.628, 0.053, 0.043, 0.053 },
			{ -1.345 + short * 0.6, 1.680, 0.056, 0.053, 0.072 },
			{ -1.220, 1.746, 0.067, 0.063, 0.090 },
			{ -1.110, 1.788, 0.084, 0.073, 0.114 },
			{ -1.010, 1.774, 0.078, 0.082, 0.118 },
			{ -0.915, 1.672, 0.084 * neck, 0.098 * neck, 0.125 * neck },
			{ -0.790, 1.505, 0.102 * neck, 0.122 * neck, 0.160 * neck },
			{ -0.650, 1.335, 0.136 * neck, 0.155, 0.215 * neck },
			{ -0.470, 1.190, 0.182, 0.225, 0.280 },
			{ -0.250, 1.120, 0.212, 0.292, 0.315 * belly },
			{ 0.050, 1.100, 0.236, 0.265, 0.320 * belly },
			{ 0.320, 1.110, 0.226, 0.258, 0.275 * belly },
			{ 0.540, 1.120, 0.200, 0.252, 0.225 },
			{ 0.700, 1.100, 0.146, 0.205, 0.190 },
			{ 0.785, 1.075, 0.040, 0.080, 0.090 },
		}
		body.Spine({ Rows = rows, Head = 7, Neck = 10, Pivot = { 1.12, -0.42 }, Sides = if level > 1 then nil elseif bull then 10 else 12 })
		body.Legs({ Front = true, Knee = 4, Ankle = 6, Rows = {
			{ 1.200, -0.385, 0.055, 0.195, 0.190, 0.112 },
			{ 0.970, -0.425, 0.074, 0.125, 0.135, 0.140 },
			{ 0.765, -0.475, 0.046, 0.058, 0.063, 0.136 },
			{ 0.460, -0.510, 0.038, 0.045, 0.038, 0.124 },
			{ 0.305, -0.495, 0.0235, 0.026, 0.030, 0.122 },
			{ 0.142, -0.486, 0.0290, 0.028, 0.037, 0.120 },
			{ 0.068, -0.516, 0.0255, 0.032, 0.028, 0.120 },
			{ 0.000, -0.540, 0.0390, 0.056, 0.038, 0.120 },
		} })
		body.Legs({ Front = false, Knee = 5, Ankle = 7, Rows = {
			{ 1.205, 0.545, 0.070, 0.210, 0.175, 0.108 },
			{ 0.990, 0.512, 0.096, 0.182, 0.175, 0.135 },
			{ 0.800, 0.545, 0.066, 0.100, 0.100, 0.140 },
			{ 0.645, 0.640, 0.041, 0.055, 0.052, 0.136 },
			{ 0.548, 0.702, 0.038, 0.044, 0.048, 0.132 },
			{ 0.340, 0.678, 0.0260, 0.029, 0.034, 0.128 },
			{ 0.142, 0.657, 0.0300, 0.028, 0.038, 0.126 },
			{ 0.068, 0.626, 0.0255, 0.032, 0.028, 0.126 },
			{ 0.000, 0.600, 0.0390, 0.056, 0.038, 0.126 },
		} })
		body.Tail({ Sway = 0.4, Lift = 1.4, Rows = {
			{ 0.755, 1.205, 0.030, 0.024, 0.024 },
			{ 0.800, 1.140, 0.032, 0.022, 0.022 },
			{ 0.812, 1.065, 0.007, 0.006, 0.006 },
		} })
		body.Ears({ Foot = Vector3.new(0.066, 1.835, -1.000), Tip = Vector3.new(0.235, 1.905, -0.930), Wide = 0.058 })
		body.Eyes({ At = Vector3.new(0.0690, 1.792, -1.165), Radius = 0.0225 })

		Fur.Cover(body, rows, { Many = { if bull then 90 else 560, 0, 0 }, From = if bull then 9.8 else 7, To = if bull then 13.4 else 14.3, Low = -0.75, High = 1, Long = 0.115, Wide = 0.032, Lift = 0.007, Out = 0.007, Fall = 0.35, Seed = 31 })
		if not bull then
			return
		end
		-- The mane hangs from the throat and stands off the neck.
		Fur.Cover(body, rows, { Many = { 190, 80, 0 }, From = 6.6, To = 9.9, Low = -1, High = 0.95, Long = 0.23, Wide = 0.056, Lift = 0.036, Fall = 0.4, Seed = 8 })

		-- Brow point and beam in one piece. What hangs on one foot turns as one, so each other point begins at its own tip: that
		-- is nearest to the head, and its end lies hidden in the beam.
		body.Horn({ Pair = true, Sides = if level == 1 then 5 else 3, Rows = {
			{ 0.165, 1.945, -1.500, 0.003 },
			{ 0.125, 1.845, -1.330, 0.013 },
			{ 0.055, 1.838, -1.060, 0.030 },
			{ 0.160, 2.000, -0.960, 0.027 },
			{ 0.330, 2.200, -0.840, 0.025 },
			{ 0.470, 2.400, -0.620, 0.022 },
			{ 0.520, 2.540, -0.340, 0.016 },
			{ 0.470, 2.620, -0.080, 0.004 },
		} })
		local points = {
			{ { 0.540, 2.790, -0.870, 0.003 }, { 0.500, 2.570, -0.745, 0.016 }, { 0.445, 2.360, -0.665, 0.017 } },
			{ { 0.420, 2.400, -1.250, 0.003 }, { 0.360, 2.240, -1.040, 0.014 }, { 0.270, 2.130, -0.885, 0.016 } },
			{ { 0.250, 2.070, -1.450, 0.003 }, { 0.210, 1.965, -1.220, 0.013 }, { 0.130, 1.955, -0.985, 0.016 } },
			{ { 0.510, 2.830, -0.460, 0.003 }, { 0.520, 2.670, -0.420, 0.012 }, { 0.510, 2.500, -0.430, 0.014 } },
		}
		for index = 1, if level == 3 then 2 else 4 do
			body.Horn({ Pair = true, Sides = 3, Rows = points[index] })
		end
	end,
}

return Wapiti
