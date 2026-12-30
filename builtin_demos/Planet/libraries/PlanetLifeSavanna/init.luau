--!strict
-- The animals of the biome Savanna. The antelope and the stork are the examples for all other biomes.

local Kinds = require(script.Parent.PlanetLife.Kinds)

local c = Color3.new

local function soft(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- A red-brown antelope as big as an eland, for the grass here is over a metre high and hides what is smaller. One in a
-- group is the ram, with ringed horns bent like a lyre.
local Kob: Kinds.Species = {
	Name = "Savanna Kob",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 7,
	Count = { 7, 18 },
	Spread = 20,
	Roam = 80,
	Length = 1.5,
	Size = { 1.25, 1.5 },
	Speed = { 1.15, 3.2, 12 },
	Stride = { 1.15, 2.1, 4.2 },
	Lift = 0.09,
	Feed = { 1.71, -0.65 },
	Lie = 0.42,
	Stay = 80,
	Feeding = 0.72,
	Lying = 0.22,
	Shy = 22,
	Reach = 420,
	Slope = 20,
	Variants = { { Share = 0.1 }, { Share = 0.72, Size = 0.92 }, { Share = 0.18, Size = 0.62 } },
	Coat = {
		Roughness = 0.72,
		Shag = 0.7,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Horn" then
				return c(0.05, 0.042, 0.035)
			elseif part == "Eye" then
				return c(0.012, 0.008, 0.005)
			end
			local back = if variant == 1 then c(0.27, 0.125, 0.045) else c(0.36, 0.18, 0.07)
			local pale = c(0.62, 0.54, 0.43)
			local colour = back
			if part == "Leg" then
				-- The coat of the trunk on the haunch, pale inside, dark down the front, a white band over the hoof, and the hoof black.
				colour = back:Lerp(pale, soft(0.1, -0.7, out.X * math.sign(p.X)) * 0.6)
				colour = colour:Lerp(c(0.05, 0.035, 0.025), soft(0.2, -0.75, out.Z) * soft(0.62, 0.42, p.Y) * 0.9)
				colour = colour:Lerp(pale, soft(0.05, 0.07, p.Y) * soft(0.15, 0.11, p.Y))
				return colour:Lerp(c(0.02, 0.017, 0.015), soft(0.055, 0.04, p.Y))
			elseif part == "Ear" then
				return back:Lerp(pale, soft(0.1, -0.5, out.Z) * 0.8)
			elseif part == "Tail" then
				return back:Lerp(c(0.03, 0.025, 0.02), soft(0.62, 0.52, p.Y))
			end
			-- White below, on the throat and round the eyes, darker along the back.
			local trunk = soft(-0.5, -0.3, p.Z)
			colour = colour:Lerp(back:Lerp(c(0.1, 0.05, 0.02), 0.5), soft(0.75, 1, out.Y) * trunk * 0.6)
			colour = colour:Lerp(pale, soft(-0.35, -0.8, out.Y) * (0.35 + 0.65 * trunk))
			colour = colour:Lerp(pale, soft(0.62, 0.68, p.Z) * 0.8)
			if p.Z < -0.7 and p.Y > 1.12 then
				local eye = (Vector3.new(math.abs(p.X), p.Y, p.Z) - Vector3.new(0.052, 1.285, -0.835)).Magnitude
				colour = colour:Lerp(pale, soft(0.05, 0.032, eye) * 0.8)
				colour = colour:Lerp(c(0.03, 0.022, 0.02), soft(-1.03, -1.055, p.Z))
			end
			return colour
		end,
	},
	Build = function(body: any, level: number, variant: number)
		body.Spine({
			Rows = {
				{ -1.075, 1.150, 0.022, 0.020, 0.022 },
				{ -1.020, 1.178, 0.036, 0.034, 0.040 },
				{ -0.920, 1.232, 0.046, 0.046, 0.058 },
				{ -0.820, 1.288, 0.060, 0.054, 0.076 },
				{ -0.735, 1.290, 0.056, 0.056, 0.080 },
				{ -0.665, 1.195, 0.060, 0.076, 0.088 },
				{ -0.585, 1.060, 0.078, 0.102, 0.122 },
				{ -0.455, 0.920, 0.112, 0.130, 0.175 },
				{ -0.290, 0.800, 0.145, 0.168, 0.205 },
				{ 0.000, 0.785, 0.168, 0.150, 0.215 },
				{ 0.250, 0.810, 0.155, 0.150, 0.180 },
				{ 0.420, 0.825, 0.140, 0.145, 0.170 },
				{ 0.550, 0.800, 0.092, 0.110, 0.130 },
				{ 0.605, 0.785, 0.030, 0.050, 0.060 },
			},
			Head = 5,
			Neck = 8,
			Pivot = { 0.78, -0.38 },
		})
		body.Legs({
			Front = true,
			Knee = 4,
			Ankle = 6,
			Rows = {
				{ 0.740, -0.335, 0.052, 0.090, 0.090, 0.088 },
				{ 0.600, -0.355, 0.042, 0.055, 0.060, 0.086 },
				{ 0.500, -0.375, 0.030, 0.034, 0.036, 0.082 },
				{ 0.400, -0.388, 0.027, 0.030, 0.027, 0.079 },
				{ 0.270, -0.375, 0.018, 0.018, 0.021, 0.077 },
				{ 0.135, -0.368, 0.019, 0.018, 0.023, 0.076 },
				{ 0.060, -0.392, 0.017, 0.020, 0.020, 0.076 },
				{ 0.000, -0.410, 0.026, 0.036, 0.026, 0.076 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 5,
			Ankle = 7,
			Rows = {
				{ 0.800, 0.360, 0.066, 0.135, 0.125, 0.080 },
				{ 0.660, 0.345, 0.060, 0.100, 0.105, 0.090 },
				{ 0.540, 0.375, 0.042, 0.060, 0.056, 0.090 },
				{ 0.450, 0.430, 0.028, 0.036, 0.032, 0.086 },
				{ 0.390, 0.470, 0.025, 0.028, 0.030, 0.083 },
				{ 0.260, 0.455, 0.018, 0.020, 0.021, 0.081 },
				{ 0.130, 0.440, 0.019, 0.019, 0.023, 0.080 },
				{ 0.060, 0.418, 0.017, 0.020, 0.020, 0.080 },
				{ 0.000, 0.398, 0.026, 0.036, 0.026, 0.080 },
			},
		})
		body.Tail({ Rows = {
			{ 0.575, 0.880, 0.024, 0.022, 0.022 },
			{ 0.625, 0.800, 0.018, 0.016, 0.016 },
			{ 0.640, 0.660, 0.014, 0.014, 0.014 },
			{ 0.645, 0.560, 0.022, 0.022, 0.022 },
			{ 0.650, 0.460, 0.004, 0.004, 0.004 },
		} })
		body.Ears({ Foot = Vector3.new(0.048, 1.325, -0.735), Tip = Vector3.new(0.205, 1.405, -0.690), Wide = 0.044 })
		body.Eyes({ At = Vector3.new(0.050, 1.296, -0.838), Radius = 0.0145 })
		if variant == 1 then
			body.Horn({ Pair = true, Rows = {
				{ 0.030, 1.325, -0.775, 0.021 },
				{ 0.052, 1.430, -0.735, 0.018 },
				{ 0.088, 1.550, -0.690, 0.015 },
				{ 0.098, 1.660, -0.690, 0.011 },
				{ 0.080, 1.750, -0.725, 0.004 },
			} })
		end
	end,
}

-- A tall white stork with black flight feathers. A small flock looks for frogs and mice, and flies on together.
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
	Stride = { 0.75, 1.1, 1.7 },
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

local ANIMALS: { Kinds.Species } = { Kob, Stork }

return ANIMALS
