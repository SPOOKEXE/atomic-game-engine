--!strict
-- Chital, the spotted deer: rufous with rows of white spots all life long, a white bib, and on the bucks tall antlers
-- of three points like a lyre. Large herds. They are half as large again as the real ones, for the grass here stands
-- 1.3 m high.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tones = require(script.Parent.Tones)

local c, soft, uneven, far = Color3.new, Tones.Soft, Tones.Uneven, Tones.Far

local Chital: Kinds.Species = {
	Name = "Dry Forest Chital",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 6,
	Count = { 11, 22 },
	Spread = 22,
	Roam = 85,
	Length = 1.45,
	Size = { 1.38, 1.52 },
	Speed = { 1.1, 3.2, 13 },
	Stride = { 1.0, 1.95, 4.0 },
	Lift = 0.09,
	Feed = { 1.44, -0.35, 0.12 },
	Lie = 0.44,
	Stay = 70,
	Feeding = 0.32,
	Lying = 0.08,
	Shy = 20,
	Reach = 360,
	Slope = 28,
	Wade = 0.3,
	Variants = { { Share = 0.24, Size = 1.06 }, { Share = 0.54, Size = 0.92 }, { Share = 0.22, Size = 0.6 } },
	Coat = {
		Roughness = 0.88,
		Shag = 1.1,
		Pattern = "Spots",
		PatternSize = 0.066,
		PatternColour = c(0.68, 0.60, 0.47),
		Marks = function(p: Vector3, out: Vector3, part: string): number
			if part == "Body" then
				-- On back and flanks, thinner up the neck.
				return soft(-0.62, -0.35, out.Y) * (0.35 + 0.65 * soft(-0.50, -0.28, p.Z)) * soft(-0.54, -0.46, p.Z)
			end
			return if part == "Leg" then soft(0.50, 0.60, p.Y) * soft(-0.2, 0.2, out.X * math.sign(p.X)) else 0
		end,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local black = c(0.016, 0.013, 0.012)
			if part == "Eye" then
				return c(0.012, 0.008, 0.006)
			elseif part == "Horn" then
				return c(0.115, 0.070, 0.040):Lerp(c(0.42, 0.34, 0.23), soft(1.65, 1.85, p.Y))
			end
			local red = if variant == 1 then c(0.205, 0.092, 0.040) elseif variant == 2 then c(0.265, 0.130, 0.060) else c(0.285, 0.145, 0.070)
			local dull, white = c(0.120, 0.060, 0.030), c(0.62, 0.55, 0.45)
			local colour = red:Lerp(dull, uneven(p, 0.14) * 0.6)
			if part == "Leg" then
				-- White within, and paler down to the hoof.
				colour = colour:Lerp(white, soft(0.05, -0.65, out.X * math.sign(p.X)) * 0.85)
				colour = colour:Lerp(c(0.36, 0.24, 0.14), soft(0.50, 0.25, p.Y) * 0.6)
				return colour:Lerp(black, soft(0.050, 0.038, p.Y))
			elseif part == "Ear" then
				return red:Lerp(dull, 0.4):Lerp(white, soft(0.0, -0.5, out.Z) * 0.75)
			elseif part == "Tail" then
				return red:Lerp(white, soft(0.15, -0.35, out.Z))
			end
			-- A dark line down the whole back, a white belly with an uneven edge.
			colour = colour:Lerp(c(0.055, 0.028, 0.016), soft(0.72, 0.95, out.Y) * soft(-0.52, -0.40, p.Z) * 0.85)
			local ragged = math.noise(p.Z * 9, p.X * 6, 2.7) * 0.2
			colour = colour:Lerp(white, soft(-0.55, -0.82, out.Y + ragged) * soft(-0.30, -0.12, p.Z))
			colour = colour:Lerp(white, soft(0.30, 0.75, out.Z) * soft(0.52, 0.58, p.Z) * soft(0.86, 0.80, p.Y) * 0.8)
			if p.Z < -0.44 and p.Y > 1.0 then
				-- The white bib of the throat, right up to the chin.
				colour = colour:Lerp(white, soft(0.12, 0.55, out.Z * -0.8 - out.Y * 0.8) * soft(1.225, 1.180, p.Y) * soft(-0.78, -0.72, p.Z))
				-- A dark brow, a dark band over the nose, white lips.
				colour = colour:Lerp(dull, soft(0.3, 0.8, out.Y) * soft(-0.60, -0.68, p.Z) * 0.7)
				colour = colour:Lerp(white, soft(0.050, 0.030, far(p, 0.046, 1.262, -0.672)) * 0.4)
				colour = colour:Lerp(white, soft(-0.805, -0.825, p.Z) * soft(0.3, -0.2, out.Y) * 0.9)
				colour = colour:Lerp(c(0.05, 0.026, 0.017), soft(-0.770, -0.795, p.Z) * soft(-0.828, -0.808, p.Z) * 0.75)
				colour = colour:Lerp(black, soft(-0.848, -0.858, p.Z) * soft(-0.95, -0.7, out.Y))
			else
				colour = colour:Lerp(white, soft(-0.25, -0.8, out.Z) * soft(0.92, 1.05, p.Y) * soft(-0.34, -0.42, p.Z) * 0.75)
			end
			return colour
		end,
	},
	Build = function(body: any, level: number, variant: number)
		local buck, fawn = variant == 1, variant == 3
		local neck = if buck then 1.20 elseif fawn then 0.92 else 1
		local belly = if fawn then 0.84 else 1
		-- A fawn's face is short.
		local short = if fawn then 0.05 else 0
		body.Spine({
			Rows = {
				{ -0.872 + short, 1.150, 0.012, 0.012, 0.012 },
				{ -0.858 + short, 1.153, 0.034, 0.031, 0.037 },
				{ -0.785 + short * 0.7, 1.190, 0.037, 0.036, 0.050 },
				{ -0.700, 1.235, 0.046, 0.044, 0.066 },
				{ -0.620, 1.262, 0.053, 0.048, 0.070 },
				{ -0.555, 1.240, 0.048, 0.052, 0.070 },
				{ -0.495, 1.155, 0.046 * neck, 0.057 * neck, 0.066 * neck },
				{ -0.415, 1.020, 0.055 * neck, 0.068 * neck, 0.084 * neck },
				{ -0.320, 0.890, 0.074 * neck, 0.090, 0.116 * neck },
				{ -0.205, 0.785, 0.106, 0.128, 0.170 },
				{ -0.060, 0.750, 0.122, 0.150, 0.186 * belly },
				{ 0.120, 0.740, 0.132, 0.150, 0.180 * belly },
				{ 0.300, 0.755, 0.127, 0.156, 0.152 * belly },
				{ 0.440, 0.758, 0.113, 0.154, 0.130 },
				{ 0.550, 0.740, 0.081, 0.122, 0.110 },
				{ 0.600, 0.722, 0.022, 0.045, 0.050 },
			},
			Head = 6,
			Neck = 10,
			Pivot = { 0.69, -0.27 },
			Sides = ({ 12, 8, 5 })[level],
		})
		body.Legs({ Front = true, Knee = 4, Ankle = 6, Rows = {
			{ 0.820, -0.185, 0.030, 0.090, 0.090, 0.058 },
			{ 0.670, -0.210, 0.042, 0.082, 0.086, 0.072 },
			{ 0.510, -0.245, 0.028, 0.036, 0.040, 0.076 },
			{ 0.325, -0.272, 0.0205, 0.024, 0.021, 0.070 },
			{ 0.205, -0.261, 0.0125, 0.014, 0.016, 0.068 },
			{ 0.092, -0.256, 0.0152, 0.015, 0.019, 0.067 },
			{ 0.045, -0.275, 0.0135, 0.017, 0.015, 0.067 },
			{ 0.000, -0.290, 0.0210, 0.031, 0.021, 0.067 },
		} })
		body.Legs({ Front = false, Knee = 5, Ankle = 7, Rows = {
			{ 0.820, 0.440, 0.036, 0.120, 0.095, 0.052 },
			{ 0.680, 0.420, 0.052, 0.124, 0.112, 0.068 },
			{ 0.545, 0.420, 0.040, 0.066, 0.068, 0.076 },
			{ 0.440, 0.475, 0.025, 0.034, 0.031, 0.075 },
			{ 0.375, 0.515, 0.021, 0.025, 0.027, 0.073 },
			{ 0.225, 0.500, 0.0140, 0.015, 0.018, 0.071 },
			{ 0.092, 0.486, 0.0156, 0.015, 0.020, 0.070 },
			{ 0.045, 0.466, 0.0135, 0.017, 0.015, 0.070 },
			{ 0.000, 0.450, 0.0205, 0.031, 0.021, 0.070 },
		} })
		body.Tail({ Sway = 0.7, Lift = 1.9, Rows = {
			{ 0.580, 0.815, 0.022, 0.018, 0.018 },
			{ 0.625, 0.735, 0.026, 0.017, 0.017 },
			{ 0.640, 0.640, 0.021, 0.014, 0.014 },
			{ 0.645, 0.570, 0.004, 0.004, 0.004 },
		} })
		body.Ears({ Foot = Vector3.new(0.040, 1.290, -0.565), Tip = Vector3.new(0.160, 1.355, -0.525), Wide = 0.037 })
		body.Eyes({ At = Vector3.new(0.0445, 1.262, -0.678), Radius = 0.0155 })
		if not buck then
			return
		end
		-- The beam goes back, out and in again. The brow point starts at the burr, and the fork inside the beam.
		body.Horn({ Pair = true, Sides = ({ 5, 3, 3 })[level], Rows = {
			{ 0.030, 1.290, -0.590, 0.017 },
			{ 0.055, 1.390, -0.545, 0.0145 },
			{ 0.145, 1.555, -0.455, 0.0130 },
			{ 0.210, 1.700, -0.430, 0.0120 },
			{ 0.205, 1.840, -0.470, 0.0090 },
			{ 0.165, 1.950, -0.530, 0.002 },
		} })
		body.Horn({ Pair = true, Sides = 3, Rows = {
			{ 0.034, 1.310, -0.580, 0.012 },
			{ 0.070, 1.385, -0.680, 0.0105 },
			{ 0.085, 1.520, -0.735, 0.002 },
		} })
		if level < 3 then
			body.Horn({ Pair = true, Sides = 3, Rows = {
				{ 0.030, 1.290, -0.590, 0.004 },
				{ 0.210, 1.700, -0.430, 0.0085 },
				{ 0.168, 1.785, -0.395, 0.0080 },
				{ 0.135, 1.865, -0.400, 0.002 },
			} })
		end
	end,
}

return Chital
