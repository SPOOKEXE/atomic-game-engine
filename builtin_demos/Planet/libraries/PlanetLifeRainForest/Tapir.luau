--!strict
-- A tapir: a heavy, dark browser with a short trunk, higher at the rump than at the shoulder. Alone, or a cow with her
-- spotted calf.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local soft = require(script.Parent.Tones).Soft

local c = Color3.new

local Tapir: Kinds.Species = {
	Name = "Rain Forest Tapir",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 26,
	Count = { 1, 3 },
	Spread = 6,
	Roam = 60,
	Length = 1.9,
	Size = { 1.05, 1.2 },
	Speed = { 0.95, 2.6, 8 },
	Stride = { 1.0, 1.75, 3.0 },
	Lift = 0.08,
	Feed = { 0.80, -0.30, 0.10 },
	Lie = 0.36,
	Stay = 90,
	Feeding = 0.6,
	Lying = 0.12,
	Shy = 11,
	Reach = 260,
	Slope = 26,
	Wade = 0.5,
	Variants = { { Share = 0.64 }, { Share = 0.36, Size = 0.55 } },
	Coat = {
		Roughness = 0.94,
		Shag = 1.3,
		-- Only the calf has spots.
		Pattern = "Spots",
		PatternSize = 0.085,
		PatternColour = c(0.52, 0.42, 0.28),
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Eye" then
				return c(0.012, 0.009, 0.007)
			end
			local back = if variant == 2 then c(0.10, 0.048, 0.022) else c(0.075, 0.046, 0.030)
			local ash = c(0.24, 0.185, 0.135)
			if part == "Ear" then
				return back:Lerp(c(0.6, 0.56, 0.48), soft(1.030, 1.050, p.Y))
			elseif part == "Mane" then
				return c(0.018, 0.013, 0.010)
			elseif part == "Leg" then
				local colour = back:Lerp(c(0.024, 0.018, 0.015), soft(0.55, 0.30, p.Y))
				return colour:Lerp(c(0.05, 0.043, 0.037), soft(0.05, 0.03, p.Y))
			end
			-- Darker along the back, paler on the flank and below, and an ash throat and cheek.
			local colour = back:Lerp(c(0.030, 0.020, 0.015), soft(0.45, 0.95, out.Y))
			colour = colour:Lerp(c(0.115, 0.075, 0.048), soft(-0.1, -0.7, out.Y) * 0.7)
			local throat = soft(-0.38, -0.60, p.Z) * soft(0.25, -0.55, out.Y)
			colour = colour:Lerp(ash, throat * 0.85)
			colour = colour:Lerp(c(0.05, 0.035, 0.028), soft(-0.99, -1.07, p.Z))
			-- Worn and muddy in places.
			return colour:Lerp(c(0.135, 0.092, 0.060), soft(0.05, 0.45, math.noise(p.X * 5, p.Y * 6, p.Z * 3.3)) * 0.45)
		end,
		Marks = function(p: Vector3, out: Vector3, part: string, variant: number): number
			return if variant == 2 and part == "Body" and p.Z > -0.6 then soft(-0.75, -0.3, out.Y) * soft(1, 0.8, out.Y) elseif variant == 2 and part == "Leg" then soft(0.35, 0.5, p.Y) else 0
		end,
	},
	Build = function(body: any, level: number)
		body.Spine({
			Rows = {
				{ -1.085, 0.572, 0.020, 0.020, 0.020 },
				{ -1.075, 0.592, 0.034, 0.034, 0.032 },
				{ -1.035, 0.660, 0.045, 0.050, 0.044 },
				{ -0.950, 0.722, 0.058, 0.062, 0.078 },
				{ -0.850, 0.772, 0.080, 0.086, 0.100 },
				{ -0.735, 0.812, 0.096, 0.104, 0.128 },
				{ -0.620, 0.835, 0.100, 0.116, 0.150 },
				{ -0.500, 0.815, 0.118, 0.140, 0.182 },
				{ -0.360, 0.760, 0.162, 0.186, 0.235 },
				{ -0.215, 0.712, 0.205, 0.222, 0.270 },
				{ 0.050, 0.690, 0.238, 0.238, 0.282 },
				{ 0.300, 0.712, 0.232, 0.262, 0.272 },
				{ 0.500, 0.730, 0.205, 0.266, 0.232 },
				{ 0.660, 0.695, 0.146, 0.216, 0.190 },
				{ 0.755, 0.650, 0.066, 0.112, 0.130 },
				{ 0.785, 0.630, 0.018, 0.030, 0.030 },
			},
			Head = 7,
			Neck = 10,
			Pivot = { 0.70, -0.28 },
		})
		body.Legs({
			Front = true,
			Knee = 5,
			Ankle = 7,
			Rows = {
				{ 0.780, -0.300, 0.040, 0.120, 0.120, 0.090 },
				{ 0.640, -0.325, 0.074, 0.150, 0.150, 0.112 },
				{ 0.500, -0.362, 0.070, 0.102, 0.112, 0.124 },
				{ 0.400, -0.385, 0.054, 0.062, 0.068, 0.128 },
				{ 0.310, -0.400, 0.047, 0.052, 0.048, 0.124 },
				{ 0.190, -0.388, 0.035, 0.037, 0.041, 0.121 },
				{ 0.090, -0.382, 0.036, 0.038, 0.042, 0.120 },
				{ 0.035, -0.402, 0.044, 0.050, 0.044, 0.120 },
				{ 0.000, -0.415, 0.052, 0.062, 0.048, 0.120 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 6,
			Ankle = 8,
			Rows = {
				{ 0.830, 0.480, 0.050, 0.170, 0.160, 0.090 },
				{ 0.690, 0.470, 0.094, 0.215, 0.200, 0.108 },
				{ 0.550, 0.450, 0.090, 0.156, 0.158, 0.118 },
				{ 0.430, 0.475, 0.064, 0.086, 0.086, 0.130 },
				{ 0.340, 0.530, 0.043, 0.053, 0.053, 0.125 },
				{ 0.285, 0.560, 0.038, 0.042, 0.047, 0.122 },
				{ 0.180, 0.542, 0.032, 0.034, 0.038, 0.120 },
				{ 0.085, 0.526, 0.034, 0.036, 0.040, 0.120 },
				{ 0.035, 0.502, 0.042, 0.048, 0.042, 0.120 },
				{ 0.000, 0.486, 0.050, 0.060, 0.048, 0.120 },
			},
		})
		body.Tail({ Sway = 0.3, Lift = 0.3, Rows = {
			{ 0.745, 0.745, 0.030, 0.030, 0.030 },
			{ 0.790, 0.690, 0.020, 0.020, 0.020 },
			{ 0.805, 0.650, 0.004, 0.004, 0.004 },
		} })
		if level < 3 then
			-- A low crest of bristles from the brow to the withers.
			body.Blade({ Part = "Mane", Thick = 0.022, Rows = {
				{ -0.700, 0.905, 0.918, -0.690 },
				{ -0.600, 0.935, 0.985, -0.585 },
				{ -0.480, 0.935, 0.995, -0.460 },
				{ -0.340, 0.925, 0.975, -0.315 },
				{ -0.180, 0.920, 0.935, -0.150 },
			} })
		end
		body.Ears({ Foot = Vector3.new(0.062, 0.915, -0.640), Tip = Vector3.new(0.122, 1.070, -0.620), Wide = 0.056 })
		body.Eyes({ At = Vector3.new(0.082, 0.838, -0.815), Radius = 0.0145 })
	end,
}

return Tapir
