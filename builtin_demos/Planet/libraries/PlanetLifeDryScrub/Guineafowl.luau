--!strict
-- The helmeted guineafowl: a round slate-grey hen all over fine white dots, with a small bare blue head and a horn on
-- top of it. A dozen walk together with their heads low, and fly off low over the bushes when somebody comes near.

local Fur = require(script.Parent.Parent.PlanetLife.Fur)
local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)

local c, soft = Color3.new, Fur.Soft

local SPINE = {
	{ -0.236, 0.500, 0.0100, 0.0095, 0.0095 },
	{ -0.222, 0.506, 0.0180, 0.0170, 0.0170 },
	{ -0.196, 0.511, 0.0210, 0.0210, 0.0210 },
	{ -0.170, 0.494, 0.0160, 0.0175, 0.0180 },
	{ -0.156, 0.450, 0.0155, 0.0180, 0.0190 },
	{ -0.146, 0.405, 0.0300, 0.0320, 0.0360 },
	{ -0.105, 0.355, 0.0700, 0.0660, 0.0780 },
	{ -0.030, 0.318, 0.1050, 0.1000, 0.1020 },
	{ 0.060, 0.305, 0.1160, 0.1120, 0.0980 },
	{ 0.150, 0.288, 0.1000, 0.1000, 0.0820 },
	{ 0.225, 0.258, 0.0620, 0.0620, 0.0520 },
	{ 0.270, 0.230, 0.0180, 0.0200, 0.0180 },
}

local Guineafowl: Kinds.Species = {
	Name = "Scrub Guineafowl",
	Rig = "Bird",
	Way = "Herd",
	PerKm2 = 34,
	Count = { 9, 16 },
	Spread = 9,
	Roam = 60,
	Length = 0.5,
	Size = { 1.05, 1.25 },
	Speed = { 0.6, 2.4, 4.5 },
	Stride = { 0.36, 0.62, 0.9 },
	Lift = 0.05,
	Feed = { 1.4, -0.4, 0.76 },
	Lie = 0.115,
	Stay = 26,
	Feeding = 0.55,
	Lying = 0.06,
	Shy = 9,
	Reach = 135,
	Slope = 26,
	Air = { Height = { 1.8, 3.4 }, Speed = 8, Beat = 5.5, Wedge = false },
	Coat = {
		Pattern = "Spots",
		PatternSize = 0.017,
		PatternColour = c(0.62, 0.62, 0.60),
		Roughness = 0.8,
		Shag = 0.4,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			local slate = Fur.Worn(c(0.062, 0.062, 0.074), p, 0.07, 0.3)
			if part == "Eye" then
				return c(0.05, 0.022, 0.010)
			elseif part == "Horn" then
				return if p.Z < -0.232 then c(0.36, 0.24, 0.12) else c(0.33, 0.185, 0.085)
			elseif part == "Wattle" then
				return c(0.44, 0.035, 0.022)
			elseif part == "Leg" then
				return slate:Lerp(c(0.055, 0.050, 0.047), soft(0.16, 0.12, p.Y))
			elseif part ~= "Body" then
				return slate
			end
			-- Bare blue skin on head and neck with a black line down behind, red at the beak, and a violet collar.
			local front = soft(-0.085, -0.115, p.Z)
			local bare = soft(0.405, 0.435, p.Y) * front
			local blue = c(0.115, 0.290, 0.430):Lerp(c(0.40, 0.52, 0.56), soft(0.505, 0.490, p.Y) * soft(-0.18, -0.21, p.Z) * 0.6)
			blue = blue:Lerp(c(0.030, 0.028, 0.034), soft(0.3, 0.8, out.Z) * 0.9)
			blue = blue:Lerp(c(0.42, 0.055, 0.035), soft(-0.222, -0.230, p.Z))
			return slate:Lerp(c(0.105, 0.080, 0.125), soft(0.375, 0.405, p.Y) * front):Lerp(blue, bare)
		end,
		Marks = function(p: Vector3, _out: Vector3, part: string): number
			if part == "Body" then
				return 0.9 * (1 - soft(0.355, 0.385, p.Y) * soft(-0.085, -0.115, p.Z))
			end
			return if part == "Wing" or part == "Tail" then 0.9 elseif part == "Leg" then soft(0.17, 0.20, p.Y) * 0.8 else 0
		end,
	},
	Build = function(body: any, level: number)
		body.Spine({ Rows = SPINE, Head = 4, Neck = 6, Pivot = { 0.340, -0.140 } })
		body.Horn({ Rows = {
			{ 0, 0.502, -0.228, 0.0105, 0.0110 },
			{ 0, 0.496, -0.246, 0.0080, 0.0085 },
			{ 0, 0.484, -0.260, 0.0015, 0.0020 },
		} })
		-- The helmet leans back.
		body.Horn({ Rows = {
			{ 0, 0.522, -0.205, 0.0110, 0.0150 },
			{ 0, 0.550, -0.196, 0.0080, 0.0115 },
			{ 0, 0.570, -0.180, 0.0020, 0.0030 },
		} })
		if level < 3 then
			body.Horn({ Pair = true, Skin = 3, Part = "Wattle", Rows = {
				{ 0.0120, 0.494, -0.224, 0.0040, 0.0060 },
				{ 0.0150, 0.480, -0.222, 0.0040, 0.0085 },
				{ 0.0160, 0.464, -0.218, 0.0020, 0.0040 },
			} })
		end
		body.Eyes({ At = Vector3.new(0.0185, 0.514, -0.204), Radius = 0.0045 })
		body.Legs({ Front = false, Knee = 3, Ankle = 5, Rows = {
			{ 0.265, 0.020, 0.0360, 0.0480, 0.0480, 0.050 },
			{ 0.205, 0.022, 0.0230, 0.0290, 0.0290, 0.055 },
			{ 0.135, 0.050, 0.0095, 0.0110, 0.0120, 0.055 },
			{ 0.080, 0.036, 0.0070, 0.0075, 0.0080, 0.054 },
			{ 0.016, 0.016, 0.0080, 0.0080, 0.0085, 0.053 },
			{ 0.007, -0.016, 0.0160, 0.0045, 0.0050, 0.053 },
			{ 0.000, -0.052, 0.0200, 0.0025, 0.0025, 0.053 },
		} })
		-- Short, and it hangs.
		body.Tail({ Sway = 0.3, Lift = 0, Rows = {
			{ 0.215, 0.262, 0.0460, 0.0300, 0.0300 },
			{ 0.285, 0.205, 0.0420, 0.0160, 0.0160 },
			{ 0.325, 0.160, 0.0260, 0.0050, 0.0050 },
		} })
		body.Wings({
			Shoulder = Vector3.new(0.070, 0.370, -0.050),
			Elbow = { 0.180, 0.000 },
			Wrist = { 0.275, -0.040 },
			Tip = 0.46,
			Folded = 0.235,
			Rows = {
				{ 0.0, -0.080, 0.090, 0.012 },
				{ 0.5, -0.066, 0.118, 0.013 },
				{ 1.0, -0.044, 0.126, 0.011 },
				{ 1.5, -0.062, 0.118, 0.009 },
				{ 2.0, -0.080, 0.100, 0.007 },
				{ 2.5, -0.064, 0.086, 0.005 },
				{ 3.0, 0.004, 0.062, 0.002 },
			},
		})
		-- Loose feathers over breast and back.
		Fur.Cover(body, SPINE, { Many = { 90, 0, 0 }, From = 6.2, To = 8.6, Low = -0.7, High = 0.95, Long = 0.045, Wide = 0.018, Lift = 0.004, Fall = 0.5, Seed = 41 })
	end,
}

return Guineafowl
