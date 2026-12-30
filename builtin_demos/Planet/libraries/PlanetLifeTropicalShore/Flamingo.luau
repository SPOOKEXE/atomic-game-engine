--!strict
-- A coral-red flamingo as tall as a man, for the bulrushes of these shores stand nearly two metres high. A dense flock
-- sieves the shallows and rests on the open sand behind them. One in seven is a grey young one.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local soft = require(script.Parent.Tone).Soft

local c = Color3.new

local Flamingo: Kinds.Species = {
	Name = "Shore Flamingo",
	Rig = "Bird",
	Way = "Flock",
	PerKm2 = 5,
	Count = { 12, 24 },
	Spread = 14,
	Roam = 90,
	Length = 0.68,
	Size = { 1.24, 1.42 },
	Speed = { 0.55, 1.2, 3 },
	Stride = { 0.68, 1.0, 1.6 },
	Lift = 0.12,
	Feed = { 1.75, -0.2, 0.8 },
	Lie = 0.34,
	Stay = 110,
	Feeding = 0.6,
	Lying = 0.05,
	Shy = 24,
	Reach = 420,
	Slope = 14,
	Wade = 0.7,
	Shore = 3,
	Air = { Height = { 14, 26 }, Speed = 10, Beat = 2.3, Neck = 1.35 },
	Variants = { { Share = 0.86 }, { Share = 0.14, Size = 0.82 } },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.05,
		PatternColour = c(0.47, 0.115, 0.08),
		Roughness = 0.85,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local young = variant == 2
			local black = c(0.016, 0.014, 0.016)
			if part == "Horn" then
				-- The beak is pale to its bend and black from there on.
				return c(0.62, 0.42, 0.34):Lerp(black, soft(1.182, 1.166, p.Y))
			elseif part == "Eye" then
				return c(0.42, 0.33, 0.09)
			elseif part == "Leg" then
				local bare = if young then c(0.10, 0.085, 0.08) else c(0.62, 0.17, 0.15)
				local joint = soft(0.05, 0.02, math.abs(p.Y - 0.37))
				return (if young then c(0.34, 0.27, 0.23) else c(0.76, 0.34, 0.27)):Lerp(bare:Lerp(c(0.05, 0.03, 0.03), joint * 0.4), soft(0.55, 0.5, p.Y))
			end
			local body = if young then c(0.40, 0.33, 0.28) else c(0.74, 0.245, 0.175)
			local deep = if young then c(0.30, 0.235, 0.20) else c(0.74, 0.135, 0.085)
			if part == "Wing" then
				-- The flight feathers are black and show as a seam above, and whole from below.
				local span = math.abs(p.X)
				local above = soft(-0.1, 0.4, out.Y)
				local behind = soft(0.045 + 0.035 * above, 0.07 + 0.04 * above, p.Z)
				local tip = soft(0.50 + 0.07 * above, 0.56 + 0.08 * above, span)
				local shoulder = soft(-0.02, -0.07, p.Z)
				return body:Lerp(deep, 0.35 + 0.65 * shoulder):Lerp(black, math.max(behind * soft(0.12, 0.2, span), tip))
			elseif part == "Tail" then
				return body:Lerp(deep, 0.4)
			end
			-- Deepest on the neck, paler on the back and under the belly, bare and pale at the face.
			local neck = soft(0.76, 0.9, p.Y)
			local colour = body:Lerp(deep, 0.25 + 0.7 * neck)
			colour = colour:Lerp(if young then c(0.52, 0.45, 0.40) else c(0.80, 0.42, 0.35), soft(-0.3, -0.9, out.Y) * (1 - neck) * 0.6)
			return colour:Lerp(c(0.60, 0.40, 0.33), soft(-0.312, -0.335, p.Z) * soft(1.1, 1.15, p.Y) * 0.8)
		end,
		Marks = function(p: Vector3, _out: Vector3, part: string): number
			return if part == "Body" then soft(0.86, 0.72, p.Y) * 0.8 elseif part == "Leg" then 0 else 0.75
		end,
	},
	Build = function(body: any, level: number)
		body.Spine({
			Rows = {
				{ -0.345, 1.206, 0.013, 0.014, 0.015 },
				{ -0.315, 1.222, 0.023, 0.024, 0.026 },
				{ -0.270, 1.232, 0.027, 0.027, 0.027 },
				{ -0.230, 1.212, 0.021, 0.021, 0.024 },
				{ -0.196, 1.160, 0.0165, 0.018, 0.019 },
				{ -0.180, 1.070, 0.0155, 0.018, 0.018 },
				{ -0.205, 0.965, 0.0160, 0.019, 0.019 },
				{ -0.262, 0.870, 0.0175, 0.021, 0.021 },
				{ -0.278, 0.775, 0.0210, 0.025, 0.026 },
				{ -0.225, 0.714, 0.0370, 0.038, 0.050 },
				{ -0.140, 0.716, 0.0740, 0.070, 0.092 },
				{ -0.030, 0.728, 0.1000, 0.092, 0.108 },
				{ 0.095, 0.720, 0.0980, 0.088, 0.096 },
				{ 0.205, 0.690, 0.0680, 0.062, 0.062 },
				{ 0.290, 0.660, 0.0310, 0.030, 0.028 },
				{ 0.330, 0.648, 0.0080, 0.008, 0.008 },
			},
			Head = 4,
			Neck = 11,
			Pivot = { 0.72, -0.20 },
		})
		-- Bent down in the middle, as no other beak is.
		body.Horn({ Rows = {
			{ 0, 1.208, -0.330, 0.0165, 0.019 },
			{ 0, 1.200, -0.375, 0.0150, 0.021 },
			{ 0, 1.172, -0.410, 0.0125, 0.020 },
			{ 0, 1.136, -0.424, 0.0080, 0.012 },
			{ 0, 1.112, -0.424, 0.0020, 0.003 },
		} })
		body.Eyes({ At = Vector3.new(0.0235, 1.234, -0.300), Radius = 0.0060 })
		body.Legs({
			Front = false,
			Knee = 4,
			Ankle = 6,
			Rows = {
				{ 0.690, 0.015, 0.036, 0.055, 0.052, 0.044 },
				{ 0.585, 0.028, 0.020, 0.027, 0.027, 0.044 },
				{ 0.510, 0.042, 0.0085, 0.010, 0.010, 0.044 },
				{ 0.370, 0.062, 0.0130, 0.0135, 0.0135, 0.044 },
				{ 0.220, 0.044, 0.0072, 0.008, 0.008, 0.044 },
				{ 0.035, 0.016, 0.0090, 0.009, 0.009, 0.044 },
				{ 0.012, -0.020, 0.0220, 0.006, 0.009, 0.044 },
				{ 0.000, -0.078, 0.0330, 0.003, 0.003, 0.044 },
			},
		})
		body.Tail({ Sway = 0.25, Rows = {
			{ 0.260, 0.670, 0.038, 0.024, 0.024 },
			{ 0.330, 0.644, 0.042, 0.012, 0.012 },
			{ 0.395, 0.616, 0.030, 0.003, 0.003 },
		} })
		body.Wings({
			Shoulder = Vector3.new(0.070, 0.780, -0.090),
			Elbow = { 0.230, 0.005 },
			Wrist = { 0.400, -0.075 },
			Tip = 0.76,
			Rows = {
				{ 0.0, -0.120, 0.095, 0.019 },
				{ 0.5, -0.085, 0.130, 0.020 },
				{ 1.0, -0.040, 0.150, 0.018 },
				{ 1.5, -0.080, 0.145, 0.014 },
				{ 2.0, -0.118, 0.125, 0.011 },
				{ 2.4, -0.092, 0.105, 0.008 },
				{ 2.8, -0.025, 0.080, 0.005 },
				{ 3.0, 0.035, 0.065, 0.002 },
			},
		})
	end,
}

return Flamingo
