--!strict
-- Gaur, the largest of all wild cattle: near black, with a high ridge on the shoulders that ends halfway down the back,
-- white stockings, a grey brow and pale horns with black tips. A bull or two, browner cows, and calves of a light brown.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tones = require(script.Parent.Tones)

local c, soft, uneven, times, far = Color3.new, Tones.Soft, Tones.Uneven, Tones.Times, Tones.Far

local Gaur: Kinds.Species = {
	Name = "Dry Forest Gaur",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 5,
	Count = { 6, 12 },
	Spread = 26,
	Roam = 100,
	Length = 2.75,
	Size = { 0.96, 1.06 },
	Speed = { 1.1, 2.8, 9 },
	Stride = { 1.65, 2.6, 4.2 },
	Lift = 0.1,
	Feed = { 0.93, -0.35, 0.1 },
	Lie = 0.68,
	Stay = 90,
	Feeding = 0.5,
	Lying = 0.15,
	Shy = 16,
	Reach = 420,
	Slope = 26,
	Wade = 0.6,
	Variants = { { Share = 0.2, Size = 1.04 }, { Share = 0.58, Size = 0.88 }, { Share = 0.22, Size = 0.52 } },
	Coat = {
		Roughness = 0.78,
		Shag = 0.7,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local black = c(0.012, 0.010, 0.009)
			if part == "Eye" then
				return c(0.010, 0.007, 0.006)
			elseif part == "Horn" then
				-- Dark at the foot, yellow along the bend, black at the tip.
				local pale = c(0.46, 0.40, 0.24):Lerp(c(0.16, 0.135, 0.085), soft(0.21, 0.13, math.abs(p.X)))
				return pale:Lerp(c(0.02, 0.017, 0.014), soft(1.76, 1.83, p.Y))
			end
			local calf = variant == 3
			local coat = if variant == 1 then c(0.023, 0.018, 0.015) elseif calf then c(0.225, 0.125, 0.062) else c(0.052, 0.031, 0.021)
			local brown = if variant == 1 then c(0.062, 0.038, 0.024) elseif calf then c(0.29, 0.175, 0.095) else c(0.115, 0.066, 0.037)
			local colour = coat:Lerp(brown, uneven(p, 0.34) * 0.55)
			-- Lighter where the sun has bleached the ridge, dark along flank and shoulder.
			colour = colour:Lerp(brown, soft(0.55, 0.95, out.Y) * soft(-0.8, -0.4, p.Z) * 0.6)
			if part == "Leg" then
				-- The stockings end above knee and hock with an uneven edge, buff at the top and white below.
				local edge = p.Y + 0.05 * math.noise(p.X * 14, p.Y * 5, p.Z * 14)
				local top = if p.Z < 0 then 0.60 else 0.68
				local white = c(0.43, 0.36, 0.25):Lerp(c(0.33, 0.235, 0.135), soft(0.30, 0.62, p.Y))
				colour = colour:Lerp(if calf then c(0.40, 0.29, 0.18) else white, soft(top, top - 0.07, edge) * (0.80 + 0.2 * uneven(p, 0.1)))
				-- Buff runs up the inner side.
				colour = colour:Lerp(c(0.22, 0.135, 0.072), soft(0, -0.7, out.X * math.sign(p.X)) * soft(1.1, 0.7, p.Y) * 0.6)
				return colour:Lerp(black, soft(0.105, 0.085, p.Y))
			elseif part == "Ear" then
				return coat:Lerp(c(0.30, 0.21, 0.14), soft(0.1, -0.5, out.Z) * 0.65)
			elseif part == "Tail" then
				return colour:Lerp(black, soft(0.86, 0.72, p.Y))
			end
			if p.Z < -1.12 and part ~= "Dewlap" then
				-- An ash-grey brow and poll, a dark face, and a pale ring round the muzzle.
				colour = colour:Lerp(if calf then brown else c(0.175, 0.145, 0.105), soft(0.15, 0.65, out.Y) * soft(1.34, 1.46, p.Y) * 0.85)
				colour = colour:Lerp(coat, soft(0.09, 0.05, far(p, 0.130, 1.395, -1.435)) * 0.7)
				local along = p.Z + 0.35 * (p.Y - 1.15)
				colour = colour:Lerp(c(0.42, 0.35, 0.26), soft(-1.60, -1.66, along) * 0.85)
				colour = colour:Lerp(c(0.030, 0.023, 0.021), soft(-1.705, -1.735, along) * soft(-0.98, -0.85, out.Y))
			else
				-- Buff between the hind legs and low on the belly.
				colour = colour:Lerp(c(0.16, 0.095, 0.050), soft(-0.7, -0.95, out.Y) * soft(0.0, 0.5, p.Z) * 0.7)
			end
			return if part == "Dewlap" then times(colour, 0.9) else colour
		end,
	},
	Build = function(body: any, level: number, variant: number)
		local calf = variant == 3
		-- The ridge of a bull, and the light trunk, long head and small ridge of a calf.
		local ridge = if variant == 1 then 1 elseif calf then 0.74 else 0.88
		local neck = if variant == 1 then 1.06 elseif calf then 0.84 else 0.94
		local deep = if calf then 0.80 elseif variant == 1 then 1 else 0.96
		body.Spine({
			Rows = {
				{ -1.772, 1.040, 0.056, 0.044, 0.046 },
				{ -1.748, 1.066, 0.102, 0.082, 0.090 },
				{ -1.660, 1.155, 0.102, 0.092, 0.118 },
				{ -1.545, 1.275, 0.108, 0.104, 0.155 },
				{ -1.430, 1.385, 0.136, 0.120, 0.185 },
				{ -1.315, 1.460, 0.148, 0.130, 0.205 },
				{ -1.190, 1.475, 0.130 * neck, 0.142, 0.205 },
				{ -1.010, 1.435, 0.158 * neck, 0.215 * ridge, 0.300 * neck },
				{ -0.810, 1.385, 0.215 * neck, 0.330 * ridge, 0.410 * neck },
				{ -0.590, 1.340, 0.288 * deep, 0.440 * ridge, 0.500 * deep },
				{ -0.320, 1.305, 0.336 * deep, 0.505 * ridge, 0.525 * deep },
				{ -0.040, 1.285, 0.352 * deep, 0.465 * ridge, 0.500 * deep },
				{ 0.200, 1.275, 0.350 * deep, 0.352, 0.470 * deep },
				{ 0.480, 1.265, 0.326 * deep, 0.305, 0.400 * deep },
				{ 0.740, 1.265, 0.272, 0.285, 0.330 },
				{ 0.920, 1.215, 0.165, 0.215, 0.250 },
				{ 0.985, 1.175, 0.045, 0.070, 0.090 },
			},
			Head = 7,
			Neck = 10,
			Pivot = { 1.15, -0.65 },
			Sides = ({ 12, 8, 5 })[level],
		})
		body.Legs({ Front = true, Knee = 5, Ankle = 7, Rows = {
			{ 1.360, -0.490, 0.050, 0.120, 0.120, 0.150 },
			{ 1.090, -0.545, 0.092, 0.240, 0.235, 0.184 },
			{ 0.850, -0.605, 0.094, 0.168, 0.170, 0.196 },
			{ 0.680, -0.645, 0.080, 0.095, 0.102, 0.218 },
			{ 0.510, -0.675, 0.064, 0.072, 0.064, 0.210 },
			{ 0.340, -0.655, 0.043, 0.045, 0.051, 0.204 },
			{ 0.170, -0.648, 0.049, 0.049, 0.060, 0.200 },
			{ 0.080, -0.680, 0.049, 0.060, 0.052, 0.200 },
			{ 0.000, -0.702, 0.066, 0.094, 0.066, 0.200 },
		} })
		body.Legs({ Front = false, Knee = 5, Ankle = 7, Rows = {
			{ 1.380, 0.690, 0.056, 0.140, 0.120, 0.140 },
			{ 1.120, 0.640, 0.106, 0.300, 0.268, 0.172 },
			{ 0.890, 0.600, 0.108, 0.230, 0.230, 0.196 },
			{ 0.720, 0.640, 0.088, 0.130, 0.130, 0.214 },
			{ 0.560, 0.745, 0.056, 0.070, 0.074, 0.206 },
			{ 0.350, 0.728, 0.042, 0.045, 0.052, 0.200 },
			{ 0.170, 0.712, 0.048, 0.047, 0.060, 0.196 },
			{ 0.080, 0.682, 0.048, 0.060, 0.052, 0.196 },
			{ 0.000, 0.660, 0.064, 0.092, 0.064, 0.196 },
		} })
		body.Tail({ Sway = 0.8, Lift = 0.7, Rows = {
			{ 0.945, 1.360, 0.044, 0.040, 0.040 },
			{ 1.015, 1.200, 0.030, 0.028, 0.028 },
			{ 1.030, 0.900, 0.021, 0.021, 0.021 },
			{ 1.030, 0.760, 0.040, 0.042, 0.042 },
			{ 1.030, 0.560, 0.006, 0.006, 0.006 },
		} })
		body.Ears({ Foot = Vector3.new(0.115, 1.500, -1.235), Tip = Vector3.new(0.350, 1.475, -1.165), Wide = 0.075 })
		body.Eyes({ At = Vector3.new(0.126, 1.400, -1.445), Radius = 0.024 })
		if level < 3 and not calf then
			-- A fold of skin that hangs from the chin to the chest.
			body.Blade({ Part = "Dewlap", Thick = 0.030, Rows = {
				{ -1.250, 1.310, 1.270, -1.250 },
				{ -1.150, 1.270, 1.130, -1.140 },
				{ -0.990, 1.130, 1.010, -0.985 },
				{ -0.800, 0.980, 0.860, -0.800 },
				{ -0.600, 0.850, 0.790, -0.610 },
				{ -0.470, 0.800, 0.790, -0.470 },
			} })
		end
		if not calf then
			-- The brow stands up between the horns.
			body.Horn({ Skin = 0, Part = "Body", Sides = 6, Rows = {
				{ -0.130, 1.550, -1.290, 0.030, 0.030 },
				{ 0, 1.560, -1.290, 0.070, 0.080 },
				{ 0.130, 1.550, -1.290, 0.030, 0.030 },
			} })
			local thick, wide = if variant == 1 then 1 else 0.74, if variant == 1 then 1 else 0.88
			body.Horn({ Pair = true, Sides = ({ 6, 5, 3 })[level], Rows = {
				{ 0.080, 1.545, -1.290, 0.054 * thick, 0.062 * thick },
				{ 0.215 * wide, 1.560, -1.285, 0.053 * thick, 0.058 * thick },
				{ 0.365 * wide, 1.615, -1.295, 0.045 * thick, 0.047 * thick },
				{ 0.445 * wide, 1.725, -1.330, 0.034 * thick, 0.034 * thick },
				{ 0.430 * wide, 1.835, -1.365, 0.020 * thick, 0.020 * thick },
				{ 0.365 * wide, 1.905, -1.370, 0.004, 0.004 },
			} })
		end
	end,
}

return Gaur
