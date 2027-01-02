--!strict
-- A tall white stork with black flight feathers. A small flock looks for frogs and mice, and flies on together.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tones = require(script.Parent.Tones)

local c, soft = Color3.new, Tones.Soft

local Stork: Kinds.Species = {
	Name = "Savanna Stork",
	Rig = "Bird",
	Way = "Flock",
	PerKm2 = 4,
	Count = { 4, 9 },
	Spread = 14,
	Roam = 130,
	Length = 0.9,
	Size = { 0.92, 1.08 },
	Speed = { 0.7, 1.4, 3 },
	Stride = { 0.62, 1.1, 1.7 },
	Lift = 0.11,
	Feed = { 1.03, -0.5, 0.77 },
	Lie = 0.3,
	Stay = 75,
	Feeding = 0.6,
	Shy = 26,
	Reach = 380,
	Slope = 22,
	Air = { Height = { 14, 26 }, Speed = 9, Beat = 1.9, Neck = 1.25 },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.045,
		PatternColour = c(0.30, 0.29, 0.27),
		Roughness = 0.8,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			local white, black = c(0.66, 0.64, 0.58), c(0.018, 0.019, 0.024)
			if part == "Horn" then
				return c(0.50, 0.075, 0.03)
			elseif part == "Eye" then
				return c(0.01, 0.008, 0.008)
			elseif part == "Leg" then
				return white:Lerp(c(0.42, 0.07, 0.035), soft(0.5, 0.45, p.Y))
			elseif part == "Wing" then
				-- The flight feathers behind and at the tip are black.
				local outer = soft(0.44, 0.56, math.abs(p.X))
				return white:Lerp(black, math.max(soft(0.02, 0.05, p.Z) * soft(0.1, 0.2, math.abs(p.X)), outer))
			elseif part == "Tail" then
				return white
			end
			-- Bare red skin round the eye, and smooth down on head and neck.
			local face = soft(-0.355, -0.385, p.Z) * soft(0.98, 1.02, p.Y)
			return white:Lerp(c(0.35, 0.05, 0.03), face)
		end,
		Marks = function(p: Vector3, _out: Vector3, part: string): number
			return if part == "Body" then soft(0.95, 0.75, p.Y) * 0.55 elseif part == "Leg" then 0 else 0.55
		end,
	},
	Build = function(body: any, level: number)
		body.Spine({
			Rows = {
				{ -0.405, 1.068, 0.014, 0.014, 0.014 },
				{ -0.375, 1.078, 0.030, 0.030, 0.027 },
				{ -0.315, 1.086, 0.036, 0.036, 0.034 },
				{ -0.262, 1.060, 0.029, 0.029, 0.031 },
				{ -0.232, 0.975, 0.024, 0.026, 0.028 },
				{ -0.222, 0.860, 0.028, 0.030, 0.034 },
				{ -0.215, 0.765, 0.046, 0.040, 0.058 },
				{ -0.140, 0.690, 0.084, 0.070, 0.100 },
				{ 0.010, 0.645, 0.106, 0.086, 0.106 },
				{ 0.170, 0.622, 0.088, 0.072, 0.080 },
				{ 0.310, 0.602, 0.046, 0.040, 0.040 },
				{ 0.390, 0.590, 0.014, 0.012, 0.012 },
			},
			Head = 4,
			Neck = 7,
			Pivot = { 0.70, -0.16 },
		})
		body.Horn({ Rows = {
			{ 0, 1.066, -0.390, 0.018, 0.017 },
			{ 0, 1.050, -0.480, 0.013, 0.015 },
			{ 0, 1.030, -0.580, 0.009, 0.010 },
			{ 0, 1.014, -0.660, 0.002, 0.002 },
		} })
		body.Eyes({ At = Vector3.new(0.031, 1.086, -0.350), Radius = 0.0075 })
		body.Legs({
			Front = false,
			Knee = 4,
			Ankle = 6,
			Rows = {
				{ 0.610, 0.015, 0.036, 0.052, 0.050, 0.050 },
				{ 0.500, 0.030, 0.024, 0.030, 0.030, 0.050 },
				{ 0.420, 0.045, 0.0095, 0.011, 0.011, 0.050 },
				{ 0.320, 0.062, 0.0125, 0.013, 0.013, 0.050 },
				{ 0.190, 0.045, 0.0080, 0.009, 0.009, 0.050 },
				{ 0.035, 0.018, 0.0100, 0.010, 0.010, 0.050 },
				{ 0.012, -0.020, 0.0200, 0.007, 0.010, 0.050 },
				{ 0.000, -0.085, 0.0280, 0.004, 0.004, 0.050 },
			},
		})
		body.Tail({ Sway = 0.3, Rows = {
			{ 0.300, 0.612, 0.042, 0.022, 0.022 },
			{ 0.400, 0.594, 0.056, 0.010, 0.010 },
			{ 0.520, 0.576, 0.064, 0.003, 0.003 },
		} })
		body.Wings({
			Shoulder = Vector3.new(0.070, 0.715, -0.100),
			Elbow = { 0.300, 0.010 },
			Wrist = { 0.500, -0.085 },
			Tip = 1.05,
			Rows = {
				{ 0.0, -0.140, 0.120, 0.022 },
				{ 0.5, -0.100, 0.170, 0.024 },
				{ 1.0, -0.045, 0.205, 0.021 },
				{ 1.5, -0.090, 0.200, 0.017 },
				{ 2.0, -0.135, 0.170, 0.013 },
				{ 2.4, -0.105, 0.155, 0.009 },
				{ 2.8, -0.030, 0.135, 0.006 },
				{ 3.0, 0.060, 0.120, 0.002 },
			},
		})
	end,
}

return Stork
