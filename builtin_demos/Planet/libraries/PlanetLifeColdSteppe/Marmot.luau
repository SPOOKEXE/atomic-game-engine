--!strict
-- The bobak marmot of the steppe: fat, short-legged, sand-coloured, with a dark crown and a dark end to its tail. Part of
-- a colony stands upright at the holes and keeps watch, and all are gone when somebody comes near.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Fur = require(script.Parent.Parent.PlanetLife.Fur)

local c, soft = Color3.new, Fur.Soft

-- On all fours, from the nose to the rump.
local FLAT = {
	{ -0.306, 0.168, 0.014, 0.013, 0.014 },
	{ -0.294, 0.178, 0.029, 0.026, 0.030 },
	{ -0.252, 0.194, 0.044, 0.038, 0.048 },
	{ -0.202, 0.192, 0.060, 0.046, 0.062 },
	{ -0.150, 0.172, 0.076, 0.066, 0.076 },
	{ -0.070, 0.156, 0.104, 0.090, 0.098 },
	{ 0.045, 0.148, 0.128, 0.104, 0.108 },
	{ 0.155, 0.142, 0.122, 0.096, 0.104 },
	{ 0.222, 0.132, 0.078, 0.064, 0.070 },
	{ 0.255, 0.122, 0.024, 0.022, 0.024 },
}
-- Upright: the head as above, and the trunk down from it to the haunches it sits on.
local UPRIGHT = {
	{ -0.156, 0.484, 0.014, 0.013, 0.014 },
	{ -0.144, 0.494, 0.029, 0.026, 0.030 },
	{ -0.102, 0.510, 0.044, 0.038, 0.048 },
	{ -0.052, 0.500, 0.060, 0.048, 0.060 },
	{ -0.018, 0.440, 0.072, 0.060, 0.066 },
	{ 0.000, 0.345, 0.096, 0.082, 0.086 },
	{ 0.018, 0.230, 0.122, 0.106, 0.110 },
	{ 0.045, 0.125, 0.126, 0.110, 0.106 },
	{ 0.085, 0.052, 0.074, 0.060, 0.046 },
	-- The tail, on the ground behind it.
	{ 0.150, 0.033, 0.036, 0.028, 0.028 },
	{ 0.215, 0.028, 0.034, 0.026, 0.026 },
	{ 0.270, 0.024, 0.026, 0.021, 0.021 },
	{ 0.295, 0.022, 0.008, 0.008, 0.008 },
}

-- From the head of the one to that of the other.
local LIFTED = Vector3.new(0, 0.316, 0.150)

local Marmot: Kinds.Species = {
	Name = "Steppe Marmot",
	Rig = "Legs",
	Way = "Burrow",
	PerKm2 = 60,
	Count = { 5, 11 },
	Spread = 14,
	Roam = 0,
	Length = 0.55,
	Size = { 1.0, 1.2 },
	Speed = { 0.5, 1.2, 4 },
	Stride = { 0.24, 0.42, 0.75 },
	Lift = 0.025,
	-- It sits up with its food in its paws, or bites what stands before it: its head never goes to the ground.
	Feed = { 0.35, -0.12 },
	Lie = 0.03,
	Feeding = 0.45,
	Shy = 13,
	Reach = 120,
	Slope = 24,
	Variants = { { Share = 0.45 }, { Share = 0.4 }, { Share = 0.15, Size = 0.6 } },
	Coat = {
		Roughness = 0.95,
		Shag = 2.2,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Eye" then
				return c(0.012, 0.008, 0.006)
			elseif part == "Horn" then
				return c(0.42, 0.33, 0.18)
			end
			local upright = variant == 2
			local back, belly = c(0.225, 0.148, 0.074), c(0.255, 0.148, 0.064)
			-- Which way its belly looks.
			local under = if upright then -out.Z else -out.Y
			local colour = Fur.Worn(back:Lerp(belly, soft(0.2, 0.8, under)), p, 0.07, 0.2)
			local dark = c(0.040, 0.026, 0.017)
			if part == "Tail" then
				return colour:Lerp(dark, soft(0.32, 0.40, p.Z))
			elseif part == "Leg" or part == "Arm" then
				return colour:Lerp(c(0.12, 0.075, 0.042), soft(0.045, 0.01, p.Y) * (if part == "Leg" then 0.7 else 0))
			end
			if upright then
				colour = colour:Lerp(dark, soft(0.19, 0.27, p.Z))
			end
			-- The face: dark from the crown to the nose, pale cheeks and chin.
			local face = if upright then p - LIFTED else p
			local head = soft(-0.165, -0.24, face.Z) * soft(0.12, 0.17, face.Y)
			colour = colour:Lerp(c(0.33, 0.235, 0.135), head * 0.55)
			colour = colour:Lerp(c(0.085, 0.052, 0.030), head * soft(0.15, 0.7, out.Y) * 0.85)
			return colour:Lerp(c(0.020, 0.014, 0.012), soft(-0.297, -0.305, face.Z))
		end,
	},
	Build = function(body: any, level: number, variant: number)
		local upright = variant == 2
		local move = if upright then LIFTED else Vector3.zero
		if upright then
			body.Spine({ Rows = UPRIGHT, Head = 4, Neck = 6 })
			-- The arms hang on the breast.
			body.Horn({ Pair = true, Skin = 0, Part = "Arm", Rows = {
				{ 0.062, 0.405, -0.018, 0.010 },
				{ 0.078, 0.365, -0.042, 0.028 },
				{ 0.082, 0.322, -0.072, 0.024 },
				{ 0.058, 0.292, -0.110, 0.017 },
				{ 0.034, 0.284, -0.130, 0.015 },
				{ 0.026, 0.266, -0.134, 0.005 },
			} })
		else
			body.Spine({ Rows = FLAT, Head = 4, Neck = 6 })
			body.Legs({ Front = true, Knee = 3, Ankle = 4, Rows = {
				{ 0.158, -0.100, 0.012, 0.016, 0.016, 0.052 },
				{ 0.100, -0.084, 0.034, 0.044, 0.044, 0.072 },
				{ 0.054, -0.076, 0.024, 0.027, 0.027, 0.079 },
				{ 0.018, -0.094, 0.019, 0.020, 0.020, 0.077 },
				{ 0.000, -0.118, 0.022, 0.018, 0.010, 0.077 },
			} })
		end
		local shift = if upright then -0.105 else 0
		body.Legs({ Front = false, Knee = 3, Ankle = 4, Rows = {
			{ 0.150, 0.140 + shift, 0.014, 0.022, 0.022, 0.058 },
			{ 0.090, 0.128 + shift, 0.042, 0.062, 0.060, 0.084 },
			{ 0.048, 0.140 + shift, 0.026, 0.034, 0.034, 0.090 },
			{ 0.016, 0.148 + shift, 0.018, 0.018, 0.020, 0.088 },
			{ 0.000, 0.088 + shift, 0.022, 0.018, 0.012, 0.088 },
		} })
		if not upright then
			body.Tail({ Sway = 0.5, Lift = 0.3, Rows = {
				{ 0.225, 0.140, 0.028, 0.026, 0.026 },
				{ 0.310, 0.105, 0.033, 0.030, 0.030 },
				{ 0.385, 0.075, 0.030, 0.026, 0.026 },
				{ 0.435, 0.060, 0.008, 0.008, 0.008 },
			} })
		end
		body.Ears({ Foot = Vector3.new(0.044, 0.210, -0.204) + move, Tip = Vector3.new(0.054, 0.233, -0.198) + move, Wide = 0.012, Flick = 0.3 })
		body.Eyes({ At = Vector3.new(0.0385, 0.208, -0.254) + move, Radius = 0.0085 })
	end,
}

return Marmot
