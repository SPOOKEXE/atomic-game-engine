--!strict
-- A green sea turtle that has come up the beach: a shell of a metre, and long flippers that row it over the sand.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local soft = require(script.Parent.Tone).Soft

local c = Color3.new

local Turtle: Kinds.Species = {
	Name = "Shore Sea Turtle",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 30,
	Count = { 1, 2 },
	Spread = 9,
	Roam = 30,
	Length = 1.2,
	Size = { 0.9, 1.08 },
	Speed = { 0.12, 0.2, 0.4 },
	Stride = { 0.34, 0.42, 0.5 },
	Lift = 0.05,
	Feed = { 0.2, 0 },
	Lie = 0.035,
	Stay = 60,
	Feeding = 0,
	Lying = 0.5,
	Shy = 4,
	Reach = 160,
	Slope = 14,
	Wade = 0.15,
	Shore = 1.8,
	Coat = {
		Pattern = "Patches",
		PatternSize = 0.23,
		PatternColour = c(0.066, 0.048, 0.022),
		Roughness = 0.42,
		Shag = 0,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			local cream, skin = c(0.50, 0.42, 0.25), c(0.105, 0.100, 0.066)
			if part == "Eye" then
				return c(0.008, 0.007, 0.006)
			elseif part == "Shell" then
				-- What shows between the plates, a pale rim, and the yellow belly.
				local rim = soft(0.35, 0.05, math.abs(out.Y))
				return c(0.185, 0.135, 0.056):Lerp(cream, rim * 0.4):Lerp(cream, soft(-0.15, -0.5, out.Y))
			elseif part == "Leg" then
				-- Pale along the edges of a dark flipper, pale below.
				return skin:Lerp(cream, soft(0.45, 0.9, math.abs(out.Z)) * 0.45):Lerp(cream, soft(0.1, -0.5, out.Y) * 0.8)
			end
			return skin:Lerp(cream, soft(0.1, -0.5, out.Y) * 0.9)
		end,
		Marks = function(_p: Vector3, out: Vector3, part: string): number
			return if part == "Shell" then soft(-0.05, 0.15, out.Y) else 0
		end,
	},
	Build = function(body: any)
		body.Spine({
			Rows = {
				{ -0.755, 0.150, 0.020, 0.022, 0.022 },
				{ -0.725, 0.165, 0.050, 0.046, 0.046 },
				{ -0.655, 0.180, 0.072, 0.066, 0.062 },
				{ -0.570, 0.172, 0.066, 0.058, 0.058 },
				{ -0.500, 0.155, 0.072, 0.056, 0.060 },
				{ -0.400, 0.150, 0.150, 0.066, 0.090 },
				{ -0.120, 0.140, 0.260, 0.080, 0.110 },
				{ 0.250, 0.125, 0.200, 0.060, 0.100 },
				{ 0.440, 0.105, 0.060, 0.030, 0.050 },
			},
			Head = 4,
			Neck = 6,
		})
		-- The shell is a lens, widest behind the shoulders and drawn to a point at the tail.
		body.Horn({ Part = "Shell", Skin = 3, Sides = ({ 20, 12, 8 })[body.Level], Rows = {
			{ 0, 0.130, 0.570, 0.020, 0.010 },
			{ 0, 0.145, 0.500, 0.130, 0.042 },
			{ 0, 0.172, 0.360, 0.270, 0.098 },
			{ 0, 0.200, 0.120, 0.385, 0.158 },
			{ 0, 0.206, -0.120, 0.415, 0.172 },
			{ 0, 0.196, -0.310, 0.345, 0.140 },
			{ 0, 0.186, -0.420, 0.210, 0.078 },
			{ 0, 0.182, -0.455, 0.080, 0.026 },
		} })
		body.Legs({ Front = true, Knee = 3, Ankle = 4, Sprawl = 1, Rows = {
			{ 0.145, -0.270, 0.042, 0.075, 0.075, 0.260 },
			{ 0.140, -0.315, 0.034, 0.088, 0.082, 0.400 },
			{ 0.110, -0.270, 0.024, 0.090, 0.076, 0.530 },
			{ 0.050, -0.140, 0.015, 0.070, 0.056, 0.665 },
			{ 0.000, 0.020, 0.005, 0.016, 0.016, 0.750 },
		} })
		body.Legs({ Front = false, Knee = 2, Ankle = 3, Sprawl = 1, Rows = {
			{ 0.115, 0.350, 0.036, 0.060, 0.060, 0.170 },
			{ 0.090, 0.390, 0.024, 0.066, 0.062, 0.275 },
			{ 0.030, 0.420, 0.012, 0.068, 0.062, 0.350 },
			{ 0.000, 0.440, 0.005, 0.040, 0.040, 0.410 },
		} })
		body.Tail({ Sway = 0.2, Lift = 0, Rows = {
			{ 0.480, 0.115, 0.030, 0.020, 0.020 },
			{ 0.600, 0.080, 0.012, 0.012, 0.012 },
			{ 0.650, 0.060, 0.003, 0.003, 0.003 },
		} })
		body.Eyes({ At = Vector3.new(0.0560, 0.190, -0.695), Radius = 0.0125 })
	end,
}

return Turtle
