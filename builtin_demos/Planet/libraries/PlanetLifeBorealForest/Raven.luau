--!strict
-- Ravens over the tops of the trees: all black with a blue shine, a heavy bill, long hands and a tail that ends in a
-- wedge, by which they are known from crows. They only ever fly here, so the body is built level, as it lies in the air.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tools = require(script.Parent.Tools)

local c, soft = Color3.new, Tools.Soft

local Raven: Kinds.Species = {
	Name = "Boreal Raven",
	Rig = "Bird",
	Way = "Circle",
	PerKm2 = 14,
	Count = { 2, 5 },
	Spread = 34,
	Roam = 120,
	Length = 0.5,
	Size = { 0.95, 1.1 },
	Speed = { 0.4, 1.0, 2.2 },
	Stride = { 0.28, 0.45, 0.8 },
	Shy = 0,
	Reach = 420,
	Air = { Height = { 16, 34 }, Speed = 9.5, Beat = 2.6 },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.028,
		PatternColour = c(0.026, 0.030, 0.044),
		Roughness = 0.42,
		Marks = function(p: Vector3, _out: Vector3, part: string): number
			return if part == "Leg" then 0 elseif part == "Body" then (if p.Z < -0.10 then 0 else 0.3) else 0.75
		end,
		Paint = function(_p: Vector3, out: Vector3, part: string): Color3
			if part == "Horn" then
				return c(0.020, 0.019, 0.019)
			elseif part == "Eye" then
				return c(0.012, 0.008, 0.006)
			elseif part == "Leg" then
				return c(0.018, 0.016, 0.015)
			end
			return c(0.013, 0.012, 0.013):Lerp(c(0.017, 0.020, 0.032), soft(-0.2, 0.8, out.Y))
		end,
	},
	Build = function(body: any)
		body.Spine({
			Rows = {
				{ -0.212, 0.226, 0.015, 0.016, 0.018 },
				{ -0.185, 0.232, 0.030, 0.028, 0.032 },
				{ -0.140, 0.232, 0.038, 0.034, 0.044 },
				{ -0.095, 0.224, 0.046, 0.040, 0.056 },
				{ -0.040, 0.217, 0.060, 0.048, 0.062 },
				{ 0.035, 0.214, 0.066, 0.050, 0.060 },
				{ 0.115, 0.214, 0.050, 0.038, 0.044 },
				{ 0.180, 0.216, 0.028, 0.018, 0.022 },
				{ 0.215, 0.217, 0.008, 0.006, 0.006 },
			},
			Head = 3,
			Neck = 5,
		})
		body.Horn({ Rows = {
			{ 0, 0.229, -0.192, 0.015, 0.021 },
			{ 0, 0.231, -0.232, 0.011, 0.017 },
			{ 0, 0.227, -0.264, 0.007, 0.012 },
			{ 0, 0.219, -0.286, 0.002, 0.003 },
		} })
		body.Eyes({ At = Vector3.new(0.027, 0.240, -0.172), Radius = 0.006 })
		body.Legs({
			Front = false,
			Knee = 3,
			Ankle = 4,
			Rows = {
				{ 0.185, 0.020, 0.018, 0.030, 0.030, 0.026 },
				{ 0.130, 0.035, 0.014, 0.017, 0.017, 0.028 },
				{ 0.085, 0.045, 0.006, 0.007, 0.007, 0.028 },
				{ 0.014, 0.020, 0.006, 0.006, 0.006, 0.028 },
				{ 0.000, -0.030, 0.018, 0.004, 0.004, 0.028 },
			},
		})
		body.Tail({ Sway = 0.15, Lift = 0, Rows = {
			{ 0.150, 0.217, 0.026, 0.013, 0.013 },
			{ 0.230, 0.217, 0.047, 0.006, 0.006 },
			{ 0.310, 0.215, 0.066, 0.004, 0.004 },
			{ 0.365, 0.213, 0.046, 0.003, 0.003 },
			{ 0.405, 0.212, 0.005, 0.002, 0.002 },
		} })
		body.Wings({
			Shoulder = Vector3.new(0.040, 0.236, -0.050),
			Elbow = { 0.165, 0.000 },
			Wrist = { 0.310, -0.075 },
			Tip = 0.640,
			Rows = {
				{ 0.0, -0.085, 0.080, 0.016 },
				{ 0.5, -0.080, 0.130, 0.015 },
				{ 1.0, -0.076, 0.146, 0.013 },
				{ 1.5, -0.092, 0.136, 0.011 },
				{ 2.0, -0.112, 0.112, 0.009 },
				{ 2.35, -0.098, 0.088, 0.006 },
				{ 2.7, -0.062, 0.066, 0.004 },
				{ 2.9, -0.024, 0.052, 0.003 },
				{ 3.0, 0.010, 0.040, 0.001 },
			},
		})
	end,
}

return Raven
