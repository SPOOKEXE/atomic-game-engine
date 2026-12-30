--!strict
-- The saiga: a sand-coloured antelope hardly taller than a sheep, on thin legs, with a swollen nose that hangs over its
-- mouth. Here they are as large as they get, or the grass would hide them. The buck has ringed horns of clear amber. They
-- live in large herds.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Fur = require(script.Parent.Parent.PlanetLife.Fur)

local c, soft = Color3.new, Fur.Soft

local SPINE = {
	{ -0.655, 0.578, 0.036, 0.034, 0.040 },
	{ -0.645, 0.594, 0.046, 0.050, 0.050 },
	{ -0.612, 0.640, 0.050, 0.064, 0.054 },
	{ -0.565, 0.692, 0.045, 0.060, 0.056 },
	{ -0.505, 0.738, 0.053, 0.050, 0.070 },
	{ -0.440, 0.755, 0.049, 0.044, 0.076 },
	{ -0.365, 0.702, 0.052, 0.062, 0.082 },
	{ -0.275, 0.630, 0.072, 0.086, 0.112 },
	{ -0.165, 0.575, 0.104, 0.130, 0.160 },
	{ 0.000, 0.545, 0.132, 0.148, 0.178 },
	{ 0.180, 0.548, 0.136, 0.150, 0.166 },
	{ 0.310, 0.562, 0.118, 0.142, 0.144 },
	{ 0.390, 0.556, 0.084, 0.110, 0.112 },
	{ 0.432, 0.545, 0.030, 0.045, 0.050 },
}

local Saiga: Kinds.Species = {
	Name = "Steppe Saiga",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 6,
	Count = { 14, 30 },
	Spread = 26,
	Roam = 130,
	Length = 1.08,
	Size = { 1.18, 1.34 },
	Speed = { 1.0, 3.2, 14 },
	Stride = { 0.86, 1.6, 3.4 },
	Lift = 0.06,
	Feed = { 1.42, -0.40 },
	Lie = 0.27,
	Stay = 70,
	Feeding = 0.55,
	Lying = 0.14,
	Shy = 30,
	Reach = 380,
	Slope = 22,
	Variants = { { Share = 0.2, Size = 1.08 }, { Share = 0.6 }, { Share = 0.2, Size = 0.66 } },
	Coat = {
		Roughness = 0.9,
		Shag = 1.1,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Eye" then
				return c(0.012, 0.008, 0.005)
			elseif part == "Horn" then
				-- Clear wax with dark tips.
				return c(0.40, 0.235, 0.10):Lerp(c(0.05, 0.035, 0.025), soft(0.97, 1.04, p.Y))
			elseif part == "Nostril" then
				return c(0.030, 0.020, 0.017)
			end
			-- Between the brown coat of summer, lost in the shade, and the white one of winter, lost among the sagebrush.
			local back = if variant == 3 then c(0.45, 0.33, 0.21) else c(0.400, 0.275, 0.165)
			local pale = c(0.63, 0.56, 0.46)
			local colour = Fur.Worn(back, p, 0.13, 0.24)
			if part == "Leg" then
				colour = colour:Lerp(pale, soft(0.1, -0.6, out.X * math.sign(p.X)) * soft(0.25, 0.4, p.Y) * 0.8)
				colour = colour:Lerp(c(0.38, 0.27, 0.165), soft(0.40, 0.15, p.Y) * 0.7)
				local under = 1 - 0.2 * soft(0.36, 0.46, p.Y)
				colour = c(colour.R * under, colour.G * under, colour.B * under)
				return colour:Lerp(c(0.030, 0.024, 0.020), soft(0.036, 0.024, p.Y))
			elseif part == "Tail" then
				return colour:Lerp(pale, soft(0.2, -0.4, out.Y))
			elseif part == "Ear" then
				return colour:Lerp(pale, soft(0.0, -0.6, out.Z) * 0.5)
			end
			-- The belly, breast and throat are white, with an even edge along the flank.
			local trunk = soft(-0.42, -0.24, p.Z)
			local edge = 0.475 + 0.03 * math.noise(p.Z * 6, 3.3)
			colour = colour:Lerp(pale, soft(edge + 0.03, edge - 0.035, p.Y) * trunk)
			colour = colour:Lerp(pale, soft(-0.25, -0.75, out.Y) * soft(-0.52, -0.42, p.Z) * (1 - trunk) * 0.7)
			-- A dark saddle over the loins, and a pale patch round the tail.
			colour = colour:Lerp(c(back.R * 0.5, back.G * 0.48, back.B * 0.46), soft(0.64, 0.69, p.Y) * trunk * 0.75)
			colour = colour:Lerp(pale, soft(0.2, 0.9, out.Z) * soft(0.30, 0.40, p.Z) * soft(0.67, 0.58, p.Y) * 0.6)
			-- The nose is greyer, dark along its ridge, with pale lips.
			local nose = soft(-0.54, -0.60, p.Z)
			colour = colour:Lerp(c(0.27, 0.185, 0.115), nose * 0.7)
			colour = colour:Lerp(c(0.115, 0.075, 0.048), soft(0.35, 0.8, out.Y) * soft(-0.50, -0.58, p.Z) * 0.75)
			colour = colour:Lerp(pale, soft(0.036, 0.022, (p - Vector3.new(math.sign(p.X) * 0.05, 0.752, -0.522)).Magnitude) * 0.5)
			return colour:Lerp(pale, soft(0.600, 0.565, p.Y) * nose * 0.6)
		end,
	},
	Build = function(body: any, level: number, variant: number)
		body.Spine({ Rows = SPINE, Head = 6, Neck = 9, Pivot = { 0.52, -0.15 } })
		body.Legs({ Front = true, Knee = 5, Ankle = 7, Rows = {
			{ 0.600, -0.175, 0.032, 0.060, 0.058, 0.044 },
			{ 0.490, -0.200, 0.038, 0.074, 0.070, 0.064 },
			{ 0.385, -0.215, 0.030, 0.045, 0.047, 0.070 },
			{ 0.305, -0.226, 0.018, 0.023, 0.024, 0.068 },
			{ 0.240, -0.232, 0.0165, 0.020, 0.018, 0.066 },
			{ 0.170, -0.222, 0.0092, 0.010, 0.013, 0.064 },
			{ 0.070, -0.224, 0.0140, 0.014, 0.018, 0.063 },
			{ 0.034, -0.240, 0.0130, 0.015, 0.015, 0.063 },
			{ 0.000, -0.250, 0.0190, 0.025, 0.019, 0.063 },
		} })
		body.Legs({ Front = false, Knee = 5, Ankle = 7, Rows = {
			{ 0.600, 0.220, 0.036, 0.070, 0.066, 0.052 },
			{ 0.490, 0.222, 0.048, 0.108, 0.100, 0.074 },
			{ 0.395, 0.228, 0.043, 0.082, 0.080, 0.074 },
			{ 0.325, 0.258, 0.026, 0.042, 0.040, 0.070 },
			{ 0.268, 0.303, 0.0165, 0.023, 0.024, 0.066 },
			{ 0.180, 0.292, 0.0098, 0.011, 0.014, 0.065 },
			{ 0.070, 0.280, 0.0140, 0.014, 0.018, 0.064 },
			{ 0.034, 0.264, 0.0130, 0.015, 0.015, 0.064 },
			{ 0.000, 0.254, 0.0190, 0.025, 0.019, 0.064 },
		} })
		body.Tail({ Sway = 0.6, Rows = {
			{ 0.405, 0.615, 0.022, 0.016, 0.016 },
			{ 0.440, 0.565, 0.020, 0.014, 0.014 },
			{ 0.455, 0.500, 0.005, 0.004, 0.004 },
		} })
		body.Ears({ Foot = Vector3.new(0.043, 0.775, -0.440), Tip = Vector3.new(0.112, 0.825, -0.425), Wide = 0.026 })
		body.Eyes({ At = Vector3.new(0.0480, 0.752, -0.522), Radius = 0.0115 })
		if level == 1 then
			-- The nostrils, wide and side by side, look down and forward.
			Fur.Spots(body, Vector3.new(0.019, 0.583, -0.660), Vector3.new(0.15, -0.55, -0.8), 0.013, "Nostril")
		end
		if variant == 1 then
			body.Horn({ Pair = true, Rows = {
				{ 0.026, 0.780, -0.490, 0.0165 },
				{ 0.048, 0.840, -0.468, 0.0150 },
				{ 0.070, 0.910, -0.440, 0.0125 },
				{ 0.064, 0.980, -0.425, 0.0090 },
				{ 0.052, 1.040, -0.435, 0.0025 },
			} })
		end
	end,
}

return Saiga
