--!strict
-- A black frigatebird that hangs high over the coast on long bent wings and hardly ever beats them. The male has a red
-- throat, the female a white breast.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local soft = require(script.Parent.Tone).Soft

local c = Color3.new

local Frigatebird: Kinds.Species = {
	Name = "Shore Frigatebird",
	Rig = "Bird",
	Way = "Circle",
	PerKm2 = 5,
	Count = { 2, 5 },
	Spread = 45,
	Roam = 140,
	Length = 0.56,
	Size = { 0.95, 1.1 },
	Speed = { 0.2, 0.5, 1 },
	Stride = { 0.15, 0.25, 0.4 },
	Lift = 0.03,
	Lie = 0.08,
	Shy = 0,
	Reach = 650,
	Air = { Height = { 38, 80 }, Speed = 7.8, Beat = 1.6 },
	Variants = { { Share = 0.5 }, { Share = 0.5, Size = 1.08 } },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.05,
		PatternColour = c(0.045, 0.045, 0.055),
		Roughness = 0.6,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local black = c(0.014, 0.014, 0.019)
			if part == "Horn" then
				return c(0.30, 0.27, 0.27)
			elseif part == "Pouch" then
				return c(0.55, 0.025, 0.012)
			elseif part == "Eye" then
				return c(0.01, 0.008, 0.008)
			elseif part == "Leg" then
				return c(0.16, 0.05, 0.05)
			elseif part == "Wing" then
				-- A brown bar over the coverts of the female.
				local bar = if variant == 2 and out.Y > 0 then soft(0.05, 0.02, math.abs(p.Z)) * soft(0.5, 0.35, math.abs(p.X)) else 0
				return black:Lerp(c(0.12, 0.09, 0.065), bar)
			end
			if variant == 2 and part == "Body" then
				return black:Lerp(c(0.62, 0.60, 0.56), soft(0.1, -0.35, out.Y) * soft(-0.215, -0.18, p.Z) * soft(0.09, 0.04, p.Z))
			end
			return black
		end,
		Marks = function(_p: Vector3, _out: Vector3, part: string): number
			return if part == "Wing" then 0.5 else 0
		end,
	},
	Build = function(body: any, level: number, variant: number)
		body.Spine({
			Rows = {
				{ -0.290, 0.243, 0.012, 0.012, 0.013 },
				{ -0.262, 0.250, 0.023, 0.023, 0.024 },
				{ -0.222, 0.252, 0.029, 0.028, 0.029 },
				{ -0.180, 0.240, 0.029, 0.029, 0.033 },
				{ -0.125, 0.222, 0.046, 0.045, 0.053 },
				{ -0.040, 0.210, 0.066, 0.058, 0.066 },
				{ 0.080, 0.206, 0.060, 0.050, 0.054 },
				{ 0.190, 0.206, 0.036, 0.028, 0.030 },
				{ 0.270, 0.206, 0.018, 0.012, 0.012 },
			},
			Head = 4,
			Neck = 6,
		})
		-- A long bill with a hook.
		body.Horn({ Rows = {
			{ 0, 0.245, -0.275, 0.0130, 0.014 },
			{ 0, 0.240, -0.340, 0.0085, 0.010 },
			{ 0, 0.237, -0.385, 0.0080, 0.010 },
			{ 0, 0.222, -0.404, 0.0030, 0.004 },
		} })
		if variant == 1 then
			body.Ball({ At = Vector3.new(0, 0.205, -0.205), Radius = Vector3.new(0.024, 0.024, 0.050), Part = "Pouch", Skin = 3 })
		end
		body.Eyes({ At = Vector3.new(0.0235, 0.258, -0.250), Radius = 0.0065 })
		body.Legs({
			Front = false,
			Knee = 2,
			Ankle = 3,
			Rows = {
				{ 0.180, 0.030, 0.018, 0.026, 0.026, 0.030 },
				{ 0.090, 0.045, 0.007, 0.008, 0.008, 0.030 },
				{ 0.018, 0.020, 0.005, 0.005, 0.005, 0.030 },
				{ 0.000, -0.020, 0.012, 0.003, 0.003, 0.030 },
			},
		})
		-- The deep fork of the tail, held half open.
		body.Horn({ Pair = true, Part = "Tail", Skin = 0, Rows = {
			{ 0.012, 0.207, 0.200, 0.026, 0.014 },
			{ 0.030, 0.206, 0.320, 0.026, 0.008 },
			{ 0.062, 0.204, 0.450, 0.018, 0.005 },
			{ 0.105, 0.202, 0.610, 0.003, 0.002 },
		} })
		-- Narrow all along, the wrist far ahead and the hand swept back to a point.
		body.Wings({
			Shoulder = Vector3.new(0.045, 0.232, -0.075),
			Elbow = { 0.300, 0.030 },
			Wrist = { 0.560, -0.170 },
			Tip = 1.16,
			Rows = {
				{ 0.0, -0.110, 0.070, 0.017 },
				{ 0.5, -0.060, 0.105, 0.018 },
				{ 1.0, -0.015, 0.130, 0.016 },
				{ 1.5, -0.120, 0.075, 0.013 },
				{ 2.0, -0.215, -0.030, 0.010 },
				{ 2.4, -0.130, 0.010, 0.007 },
				{ 2.8, 0.030, 0.105, 0.004 },
				{ 3.0, 0.150, 0.165, 0.002 },
			},
		})
	end,
}

return Frigatebird
