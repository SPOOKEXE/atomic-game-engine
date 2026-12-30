--!strict
-- The demoiselle crane, the smallest of the cranes: slate grey, with a black neck whose long feathers hang over the breast,
-- white tufts behind the eyes, and dark plumes that droop over the tail. A party walks the grass and flies on together.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Fur = require(script.Parent.Parent.PlanetLife.Fur)

local c, soft = Color3.new, Fur.Soft

local GREY, BLACK, WHITE = c(0.310, 0.335, 0.360), c(0.016, 0.017, 0.020), c(0.66, 0.66, 0.64)

local Crane: Kinds.Species = {
	Name = "Steppe Demoiselle Crane",
	Rig = "Bird",
	Way = "Flock",
	PerKm2 = 8,
	Count = { 5, 11 },
	Spread = 14,
	Roam = 120,
	Length = 0.72,
	Size = { 1.0, 1.12 },
	Speed = { 0.7, 1.5, 3.4 },
	Stride = { 0.54, 0.95, 1.5 },
	Lift = 0.10,
	Feed = { 1.32, -0.50, 0.90 },
	Lie = 0.25,
	Stay = 75,
	Feeding = 0.45,
	Shy = 22,
	Reach = 360,
	Slope = 22,
	Air = { Height = { 14, 28 }, Speed = 10, Beat = 2.0, Neck = 1.3 },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.036,
		PatternColour = c(0.16, 0.175, 0.195),
		Roughness = 0.75,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			if part == "Horn" then
				return c(0.20, 0.19, 0.13):Lerp(c(0.42, 0.13, 0.04), soft(-0.318, -0.350, p.Z))
			elseif part == "Eye" then
				return c(0.32, 0.035, 0.012)
			elseif part == "Leg" then
				return GREY:Lerp(BLACK, soft(0.40, 0.36, p.Y))
			elseif part == "Tuft" then
				return WHITE
			elseif part == "Bib" then
				return BLACK
			elseif part == "Plume" then
				return GREY:Lerp(c(0.040, 0.043, 0.050), soft(0.24, 0.40, p.Z))
			elseif part == "Tail" then
				return GREY:Lerp(c(0.06, 0.065, 0.075), soft(0.36, 0.44, p.Z))
			elseif part == "Wing" then
				-- The flight feathers behind and in the hand are black.
				local far = math.abs(p.X)
				return GREY:Lerp(BLACK, math.max(soft(0.055, 0.095, p.Z) * soft(0.10, 0.18, far), soft(0.38, 0.46, far)))
			end
			local colour = Fur.Worn(GREY, p, 0.06, 0.12):Lerp(c(0.40, 0.42, 0.44), soft(0, -0.8, out.Y) * 0.5)
			-- Black from the face down the front of the neck, with a grey crown and nape.
			local nape = soft(0.55, 0.95, out.Z) * soft(0.88, 0.84, p.Y) + soft(0.3, 0.8, out.Y) * soft(0.88, 0.91, p.Y)
			return colour:Lerp(BLACK, soft(-0.10, -0.135, p.Z) * soft(0.56, 0.62, p.Y) * (1 - 0.8 * math.clamp(nape, 0, 1)))
		end,
		Marks = function(p: Vector3, _out: Vector3, part: string): number
			return if part == "Body" then soft(0.72, 0.60, p.Y) * 0.5 elseif part == "Wing" then 0.5 elseif part == "Tail" or part == "Plume" then 0.4 else 0
		end,
	},
	Build = function(body: any, level: number)
		body.Spine({
			Rows = {
				{ -0.296, 0.902, 0.009, 0.009, 0.009 },
				{ -0.278, 0.908, 0.020, 0.020, 0.019 },
				{ -0.235, 0.914, 0.026, 0.026, 0.024 },
				{ -0.194, 0.895, 0.021, 0.021, 0.024 },
				{ -0.172, 0.820, 0.017, 0.018, 0.019 },
				{ -0.166, 0.720, 0.020, 0.021, 0.024 },
				{ -0.160, 0.640, 0.036, 0.032, 0.046 },
				{ -0.100, 0.570, 0.068, 0.057, 0.082 },
				{ 0.020, 0.530, 0.088, 0.072, 0.090 },
				{ 0.150, 0.512, 0.074, 0.061, 0.068 },
				{ 0.260, 0.500, 0.038, 0.034, 0.036 },
				{ 0.320, 0.492, 0.010, 0.010, 0.010 },
			},
			Head = 4,
			Neck = 7,
			Pivot = { 0.58, -0.12 },
		})
		body.Horn({ Rows = {
			{ 0, 0.902, -0.284, 0.011, 0.012 },
			{ 0, 0.896, -0.325, 0.007, 0.008 },
			{ 0, 0.888, -0.362, 0.0015, 0.002 },
		} })
		body.Eyes({ At = Vector3.new(0.0225, 0.914, -0.256), Radius = 0.0065 })
		if level < 3 then
			body.Horn({ Pair = true, Skin = 0, Part = "Tuft", Sides = 4, Rows = {
				{ 0.022, 0.910, -0.242, 0.005, 0.007 },
				{ 0.033, 0.902, -0.185, 0.007, 0.010 },
				{ 0.034, 0.872, -0.130, 0.006, 0.009 },
				{ 0.030, 0.835, -0.105, 0.001, 0.001 },
			} })
			body.Horn({ Skin = 0, Part = "Bib", Sides = 5, Rows = {
				{ 0, 0.700, -0.184, 0.013 },
				{ 0, 0.610, -0.214, 0.022, 0.014 },
				{ 0, 0.530, -0.206, 0.016, 0.010 },
				{ 0, 0.440, -0.186, 0.002, 0.002 },
			} })
		end
		body.Legs({
			Front = false,
			Knee = 4,
			Ankle = 6,
			Rows = {
				{ 0.505, 0.012, 0.032, 0.045, 0.043, 0.042 },
				{ 0.415, 0.025, 0.021, 0.027, 0.027, 0.042 },
				{ 0.345, 0.037, 0.0080, 0.0090, 0.0090, 0.042 },
				{ 0.262, 0.052, 0.0105, 0.0110, 0.0110, 0.042 },
				{ 0.156, 0.038, 0.0066, 0.0074, 0.0074, 0.042 },
				{ 0.030, 0.015, 0.0084, 0.0084, 0.0084, 0.042 },
				{ 0.010, -0.016, 0.0165, 0.0060, 0.0080, 0.042 },
				{ 0.000, -0.066, 0.0220, 0.0035, 0.0035, 0.042 },
			},
		})
		body.Tail({ Sway = 0.3, Rows = {
			{ 0.250, 0.502, 0.034, 0.018, 0.018 },
			{ 0.340, 0.488, 0.050, 0.008, 0.008 },
			{ 0.440, 0.470, 0.056, 0.0025, 0.0025 },
		} })
		-- The plumes of the arm, which lie over the tail and hang down behind it.
		body.Tail({ Part = "Plume", Sway = 0.4, Rows = {
			{ 0.120, 0.565, 0.040, 0.012, 0.030 },
			{ 0.280, 0.535, 0.046, 0.018, 0.022 },
			{ 0.420, 0.470, 0.032, 0.014, 0.014 },
			{ 0.530, 0.375, 0.004, 0.003, 0.003 },
		} })
		body.Wings({
			Shoulder = Vector3.new(0.058, 0.592, -0.080),
			Elbow = { 0.240, 0.010 },
			Wrist = { 0.405, -0.070 },
			Tip = 0.835,
			Rows = {
				{ 0.0, -0.112, 0.100, 0.018 },
				{ 0.5, -0.080, 0.145, 0.019 },
				{ 1.0, -0.036, 0.175, 0.017 },
				{ 1.5, -0.074, 0.168, 0.014 },
				{ 2.0, -0.110, 0.138, 0.011 },
				{ 2.4, -0.088, 0.120, 0.007 },
				{ 2.8, -0.030, 0.098, 0.005 },
				{ 3.0, 0.040, 0.085, 0.002 },
			},
		})
	end,
}

return Crane
