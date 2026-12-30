--!strict
-- Peccaries: bristly grizzled pigs on thin legs, with a great wedge of a head, white lips and a pale collar. They go in
-- close bands. A little larger than the real ones, or the ferns would hide them.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local soft = require(script.Parent.Tones).Soft

local c = Color3.new

local Peccary: Kinds.Species = {
	Name = "Rain Forest Peccary",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 28,
	Count = { 8, 18 },
	Spread = 10,
	Roam = 70,
	Length = 0.95,
	Size = { 1.25, 1.45 },
	Speed = { 0.8, 2.4, 8 },
	Stride = { 0.62, 1.15, 2.2 },
	Lift = 0.05,
	Feed = { 0.62, -0.25, 0.12 },
	Lie = 0.2,
	Stay = 55,
	Feeding = 0.75,
	Lying = 0.1,
	Shy = 10,
	Reach = 140,
	Slope = 26,
	Wade = 0.2,
	Variants = { { Share = 0.8 }, { Share = 0.2, Size = 0.5 } },
	Coat = {
		Roughness = 0.95,
		Shag = 2.6,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Eye" then
				return c(0.012, 0.009, 0.007)
			elseif part == "Horn" then
				return c(0.55, 0.48, 0.36)
			end
			-- The young are russet.
			local dark = if variant == 2 then c(0.115, 0.055, 0.026) else c(0.17, 0.135, 0.10)
			if part == "Mane" then
				return dark:Lerp(c(0.012, 0.010, 0.009), 0.85)
			elseif part == "Ear" then
				return dark:Lerp(c(0.2, 0.15, 0.11), soft(0.1, -0.5, out.Z) * 0.5)
			elseif part == "Leg" then
				return dark:Lerp(c(0.012, 0.010, 0.009), soft(0.30, 0.14, p.Y))
			end
			local colour = dark:Lerp(c(0.024, 0.019, 0.016), soft(0.35, 0.95, out.Y))
			-- Grizzled, with a pale half collar before the shoulder.
			colour = colour:Lerp(c(0.30, 0.25, 0.19), soft(-0.1, 0.5, math.noise(p.X * 11, p.Y * 13, p.Z * 6)) * 0.5)
			if variant == 1 then
				colour = colour:Lerp(c(0.62, 0.55, 0.43), soft(0.045, 0.020, math.abs(p.Z + 0.135 + (p.Y - 0.42) * 0.35)) * soft(0.75, 0.35, out.Y) * 0.75)
			end
			colour = colour:Lerp(c(0.18, 0.13, 0.09), soft(-0.2, -0.8, out.Y) * 0.6)
			-- White lips and cheeks, run out down the throat, and a bare pink nose.
			local lip = soft(-0.15, -0.55, out.Y) * soft(-0.24, -0.33, p.Z)
			colour = colour:Lerp(c(0.66, 0.60, 0.50), lip)
			return colour:Lerp(c(0.20, 0.10, 0.075), soft(-0.478, -0.495, p.Z))
		end,
	},
	Build = function(body: any, level: number, variant: number)
		body.Spine({
			Rows = {
				{ -0.508, 0.326, 0.032, 0.030, 0.028 },
				{ -0.498, 0.328, 0.042, 0.040, 0.036 },
				{ -0.445, 0.346, 0.041, 0.046, 0.052 },
				{ -0.375, 0.380, 0.060, 0.068, 0.084 },
				{ -0.305, 0.412, 0.082, 0.092, 0.116 },
				{ -0.235, 0.426, 0.092, 0.110, 0.132 },
				{ -0.150, 0.420, 0.101, 0.130, 0.146 },
				{ -0.050, 0.404, 0.113, 0.146, 0.158 },
				{ 0.090, 0.394, 0.122, 0.142, 0.150 },
				{ 0.225, 0.392, 0.120, 0.138, 0.138 },
				{ 0.340, 0.378, 0.100, 0.128, 0.122 },
				{ 0.415, 0.350, 0.060, 0.086, 0.090 },
				{ 0.442, 0.335, 0.018, 0.026, 0.026 },
			},
			Head = 6,
			Neck = 8,
			Pivot = { 0.37, -0.09 },
		})
		body.Legs({
			Front = true,
			Knee = 5,
			Ankle = 7,
			Rows = {
				{ 0.430, -0.145, 0.022, 0.066, 0.066, 0.052 },
				{ 0.340, -0.158, 0.040, 0.080, 0.080, 0.060 },
				{ 0.260, -0.172, 0.035, 0.050, 0.054, 0.064 },
				{ 0.205, -0.180, 0.023, 0.027, 0.030, 0.065 },
				{ 0.158, -0.186, 0.019, 0.022, 0.020, 0.063 },
				{ 0.100, -0.180, 0.0125, 0.014, 0.016, 0.062 },
				{ 0.050, -0.177, 0.0135, 0.014, 0.018, 0.061 },
				{ 0.022, -0.187, 0.0135, 0.016, 0.016, 0.061 },
				{ 0.000, -0.196, 0.0180, 0.025, 0.018, 0.061 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 6,
			Ankle = 8,
			Rows = {
				{ 0.440, 0.235, 0.026, 0.090, 0.086, 0.048 },
				{ 0.360, 0.228, 0.048, 0.110, 0.104, 0.056 },
				{ 0.278, 0.216, 0.045, 0.078, 0.082, 0.062 },
				{ 0.215, 0.228, 0.031, 0.043, 0.043, 0.066 },
				{ 0.168, 0.257, 0.020, 0.026, 0.026, 0.064 },
				{ 0.142, 0.270, 0.018, 0.020, 0.023, 0.063 },
				{ 0.090, 0.262, 0.0125, 0.014, 0.016, 0.062 },
				{ 0.045, 0.255, 0.0135, 0.014, 0.018, 0.061 },
				{ 0.020, 0.243, 0.0135, 0.016, 0.016, 0.061 },
				{ 0.000, 0.234, 0.0180, 0.025, 0.018, 0.061 },
			},
		})
		if level < 3 then
			-- Bristles that stand up from the crown to the rump.
			body.Blade({ Part = "Mane", Thick = 0.030, Rows = {
				{ -0.330, 0.480, 0.500, -0.315 },
				{ -0.250, 0.518, 0.575, -0.215 },
				{ -0.150, 0.532, 0.612, -0.105 },
				{ -0.030, 0.532, 0.606, 0.020 },
				{ 0.120, 0.520, 0.572, 0.170 },
				{ 0.300, 0.500, 0.518, 0.340 },
			} })
		end
		body.Ears({ Foot = Vector3.new(0.062, 0.505, -0.255), Tip = Vector3.new(0.104, 0.588, -0.245), Wide = 0.031 })
		body.Eyes({ At = Vector3.new(0.063, 0.448, -0.345), Radius = 0.0085 })
		if variant == 1 and level == 1 then
			body.Horn({ Pair = true, Rows = {
				{ 0.042, 0.318, -0.428, 0.007 },
				{ 0.050, 0.338, -0.434, 0.005 },
				{ 0.052, 0.356, -0.429, 0.001 },
			} })
		end
	end,
}

return Peccary
