--!strict
-- Elephants of the open woods: cows with their calves, and now and then a bull with long tusks. The trunk is the
-- first part of the `Spine`, so it swings with the head; the ears are flat horns, for those may have any outline.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tones = require(script.Parent.Tones)

local c, soft = Color3.new, Tones.Soft

local Elephant: Kinds.Species = {
	Name = "Savanna Elephant",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 2,
	Count = { 4, 9 },
	Spread = 30,
	Roam = 110,
	Length = 3.9,
	Size = { 0.98, 1.08 },
	Speed = { 1.2, 2.4, 6 },
	Stride = { 2.05, 2.9, 3.7 },
	Lift = 0.13,
	-- It feeds with the trunk: the head only nods, and the tip gathers grass towards the feet.
	Feed = { 0.10, 0.16 },
	Lie = 0.9,
	Stay = 110,
	Feeding = 0.6,
	Lying = 0,
	Shy = 9,
	Reach = 600,
	Slope = 22,
	Wade = 0.9,
	Variants = { { Share = 0.14 }, { Share = 0.56, Size = 0.84 }, { Share = 0.3, Size = 0.46 } },
	Coat = {
		-- Cracked skin: the paint is what lies in the cracks, the pattern the dry skin between them.
		Pattern = "Patches",
		PatternSize = 0.055,
		PatternColour = c(0.205, 0.178, 0.150),
		Roughness = 0.93,
		Shag = 0,
		Marks = function(p: Vector3, _out: Vector3, part: string): number
			return if part == "Ear" then 0.25 elseif part == "Tail" then 0 else 0.45 + 0.4 * math.noise(p.X * 1.7, p.Y * 1.9, p.Z * 1.5)
		end,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Horn" then
				return c(0.62, 0.54, 0.40):Lerp(c(0.30, 0.22, 0.13), soft(-2.55, -2.25, p.Z))
			elseif part == "Eye" then
				return c(0.018, 0.010, 0.006)
			end
			local grey = if variant == 3 then c(0.125, 0.103, 0.086) else c(0.140, 0.119, 0.100)
			local colour = Tones.Worn(grey, p, 0.7, 0.45)
			-- Red dust thrown on the back, dried mud up the legs, and shade in the folds below.
			colour = colour:Lerp(c(0.24, 0.150, 0.090), soft(2.35, 2.95, p.Y + 0.5 * math.noise(p.Z * 1.6, p.X * 1.6, 0.3)) * 0.65)
			colour = colour:Lerp(c(0.20, 0.140, 0.095), soft(0.75, 0.15, p.Y + 0.6 * math.noise(p.Z * 2.3, p.X * 2.3, 4.3)) * 0.6)
			if part == "Ear" then
				-- Pinkish and thin at the edge.
				return colour:Lerp(c(0.21, 0.135, 0.105), soft(-1.25, -0.72, p.Z) * 0.6)
			elseif part == "Tail" then
				return colour:Lerp(c(0.018, 0.015, 0.013), soft(1.18, 1.05, p.Y))
			elseif part == "Leg" then
				-- Pale nails in front.
				return colour:Lerp(c(0.34, 0.29, 0.22), soft(0.10, 0.02, p.Y) * soft(-0.35, -0.8, out.Z) * 0.7)
			end
			return colour:Lerp(c(0.05, 0.042, 0.036), soft(-0.4, -0.95, out.Y) * soft(-1.4, -0.9, p.Z) * 0.6)
		end,
	},
	Build = function(body: any, level: number, variant: number)
		-- A bull's brow is broader. A calf has a smaller head for its ears and a rounder one.
		local brow = if variant == 1 then 1.05 else 1
		body.Spine({
			Rows = {
				{ -2.260, 0.120, 0.050, 0.055, 0.050 },
				{ -2.400, 0.200, 0.066, 0.066, 0.066 },
				{ -2.490, 0.560, 0.080, 0.080, 0.085 },
				{ -2.500, 1.060, 0.100, 0.100, 0.110 },
				{ -2.460, 1.560, 0.132, 0.130, 0.145 },
				{ -2.380, 2.000, 0.180, 0.175, 0.200 },
				{ -2.230, 2.380, 0.255 * brow, 0.250, 0.270 },
				{ -2.000, 2.640, 0.340 * brow, 0.360, 0.380 },
				{ -1.700, 2.720, 0.370 * brow, 0.440, 0.520 },
				{ -1.390, 2.610, 0.360, 0.390, 0.580 },
				{ -1.020, 2.420, 0.500, 0.560, 0.760 },
				{ -0.500, 2.270, 0.640, 0.610, 0.900 },
				{ 0.150, 2.230, 0.700, 0.580, 0.930 },
				{ 0.800, 2.270, 0.640, 0.610, 0.830 },
				{ 1.180, 2.230, 0.480, 0.500, 0.700 },
				{ 1.400, 2.060, 0.230, 0.320, 0.460 },
			},
			Head = 10,
			Neck = 11,
			Pivot = { 2.30, -0.90 },
		})
		body.Legs({
			Front = true,
			Knee = 5,
			Ankle = 7,
			Rows = {
				{ 2.700, -0.840, 0.150, 0.220, 0.220, 0.240 },
				{ 2.300, -0.900, 0.210, 0.350, 0.340, 0.335 },
				{ 1.750, -0.950, 0.215, 0.330, 0.330, 0.365 },
				{ 1.200, -0.985, 0.185, 0.230, 0.235, 0.390 },
				{ 0.800, -1.020, 0.160, 0.180, 0.180, 0.385 },
				{ 0.450, -0.985, 0.145, 0.155, 0.165, 0.380 },
				{ 0.170, -0.985, 0.165, 0.185, 0.185, 0.380 },
				{ 0.000, -1.000, 0.190, 0.230, 0.200, 0.380 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 4,
			Ankle = 7,
			Rows = {
				{ 2.600, 0.880, 0.180, 0.280, 0.240, 0.240 },
				{ 2.200, 0.930, 0.260, 0.460, 0.430, 0.325 },
				{ 1.700, 0.960, 0.260, 0.430, 0.420, 0.340 },
				{ 1.180, 0.920, 0.205, 0.290, 0.290, 0.370 },
				{ 0.800, 0.985, 0.155, 0.180, 0.185, 0.375 },
				{ 0.450, 1.060, 0.138, 0.150, 0.165, 0.370 },
				{ 0.160, 1.030, 0.155, 0.170, 0.180, 0.370 },
				{ 0.000, 1.005, 0.175, 0.215, 0.185, 0.370 },
			},
		})
		body.Tail({ Sway = 0.7, Lift = 0.5, Rows = {
			{ 1.390, 2.200, 0.075, 0.070, 0.070 },
			{ 1.520, 1.850, 0.050, 0.046, 0.046 },
			{ 1.560, 1.400, 0.030, 0.030, 0.030 },
			{ 1.570, 1.080, 0.040, 0.050, 0.050 },
			{ 1.570, 0.800, 0.010, 0.012, 0.012 },
		} })
		-- Sections of the ear from its root at the cheek back to the edge: the middle of each, half its thickness, half its height.
		body.Horn({ Pair = true, Part = "Ear", Skin = 0, Sides = if level == 3 then 4 else 8, Rows = {
			{ 0.330, 2.560, -1.740, 0.030, 0.260 },
			{ 0.450, 2.480, -1.580, 0.034, 0.560 },
			{ 0.600, 2.480, -1.330, 0.028, 0.680 },
			{ 0.740, 2.560, -1.020, 0.020, 0.560 },
			{ 0.830, 2.660, -0.760, 0.008, 0.300 },
		} })
		if level < 3 then
			-- The jaw, and the lower lip that hangs behind the trunk.
			body.Horn({ Skin = 0, Part = "Body", Sides = 6, Rows = {
				{ 0, 2.340, -1.560, 0.220, 0.200 },
				{ 0, 2.160, -1.950, 0.165, 0.165 },
				{ 0, 1.990, -2.230, 0.040, 0.060 },
			} })
		end
		body.Eyes({ At = Vector3.new(0.300 * brow, 2.560, -2.050), Radius = 0.036 })
		if variant < 3 then
			local long = if variant == 1 then 1 else 0.62
			body.Horn({ Pair = true, Sides = if level == 1 then 6 else nil, Rows = {
				{ 0.190, 2.120, -2.180, 0.064 * (0.6 + 0.4 * long) },
				{ 0.270, 1.900 - 0.26 * long, -2.180 - 0.52 * long, 0.050 * (0.6 + 0.4 * long) },
				{ 0.265, 1.900 - 0.34 * long, -2.180 - 0.84 * long, 0.034 * (0.6 + 0.4 * long) },
				{ 0.225, 1.900 - 0.24 * long, -2.180 - 1.12 * long, 0.008 },
			} })
		end
	end,
}

return Elephant
