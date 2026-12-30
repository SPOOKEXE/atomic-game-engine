--!strict
-- A scimitar-horned oryx: a white antelope with a rusty neck, whose horns bend back over its shoulders and are nearly
-- as long as it is tall. Bulls and cows look alike.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tone = require(script.Parent.Tone)

local c, soft = Color3.new, Tone.Soft

local CALF = 2

local Oryx: Kinds.Species = {
	Name = "Desert Oryx",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 4,
	Count = { 6, 13 },
	Spread = 22,
	Roam = 110,
	Length = 1.75,
	Size = { 0.95, 1.08 },
	Speed = { 1.15, 3.2, 13 },
	Stride = { 1.3, 2.2, 4.6 },
	Lift = 0.09,
	Feed = { 1.56, -0.6 },
	Lie = 0.52,
	Stay = 80,
	Feeding = 0.68,
	Lying = 0.25,
	Shy = 28,
	Reach = 460,
	Slope = 24,
	Variants = { { Share = 0.8 }, { Share = 0.2, Size = 0.62 } },
	Coat = {
		Roughness = 0.86,
		Shag = 1.7,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Horn" then
				return c(0.055, 0.045, 0.038):Lerp(c(0.02, 0.018, 0.016), soft(1.75, 2.0, p.Y))
			elseif part == "Eye" then
				return c(0.012, 0.008, 0.005)
			end
			local calf = variant == CALF
			local white = if calf then c(0.52, 0.38, 0.23) else c(0.64, 0.585, 0.5)
			local rust = if calf then c(0.42, 0.25, 0.12) else c(0.33, 0.14, 0.055)
			local colour = white
			if part == "Leg" then
				-- Rust comes down the fore legs and fades on the haunch.
				colour = white:Lerp(rust, soft(0.95, 0.6, p.Y) * soft(0.3, -0.7, out.Z) * (if p.Z < 0 then 0.65 else 0.25))
				-- A wash of it over the haunch, as on the flank.
				colour = colour:Lerp(rust, soft(0.14, 0.04, math.abs(p.Y - 0.74)) * soft(0, 0.2, p.Z) * 0.18)
				colour = colour:Lerp(rust, soft(0.05, 0.02, math.abs(p.Y - 0.42)) * soft(0, -0.6, out.Z) * 0.4)
				colour = colour:Lerp(c(0.02, 0.017, 0.015), soft(0.062, 0.045, p.Y))
				return Tone.Uneven(colour, p, 0.16, 0.12)
			elseif part == "Ear" then
				return white:Lerp(rust, soft(0.3, -0.4, out.Z) * 0.35)
			elseif part == "Tail" then
				return white:Lerp(c(0.06, 0.032, 0.02), soft(0.66, 0.52, p.Y))
			end
			-- Rust on neck and breast, washed out over the shoulder and along the flank.
			local ragged = 0.16 * math.noise(p.X * 9, p.Y * 9, p.Z * 9)
			local neck = soft(-0.12, -0.5, p.Z + 0.45 * (p.Y - 0.93) + ragged) * soft(-0.86, -0.78, p.Z)
			colour = colour:Lerp(rust, neck * 0.95)
			colour = colour:Lerp(rust, soft(0.11, 0.02, math.abs(p.Y - 0.79 + ragged * 0.4)) * soft(-0.35, -0.1, p.Z) * soft(0.5, 0.2, p.Z) * 0.28)
			colour = colour:Lerp(rust, soft(0.1, 0.6, math.noise(p.X * 5, p.Y * 5, p.Z * 5 + 4)) * 0.12)
			if p.Z < -0.76 and p.Y > 1.2 then
				-- A brown blaze from the horns to the nose, and one through each eye.
				local across = math.abs(p.X)
				colour = colour:Lerp(rust, soft(0.034, 0.016, across) * soft(0.2, 0.7, out.Y) * soft(-1.14, -1.08, p.Z) * 0.9)
				local line = math.abs((p.Y - 1.425) - (p.Z + 0.90) * 0.75)
				colour = colour:Lerp(rust, soft(0.028, 0.012, line) * soft(0.02, 0.04, across) * 0.85)
				colour = colour:Lerp(c(0.04, 0.026, 0.02), soft(-1.165, -1.185, p.Z))
			end
			return Tone.Uneven(colour, p, 0.24, 0.12)
		end,
	},
	Build = function(body: any, level: number, variant: number)
		body.Spine({
			Rows = {
				{ -1.205, 1.262, 0.026, 0.024, 0.026 },
				{ -1.160, 1.280, 0.044, 0.040, 0.050 },
				{ -1.030, 1.342, 0.049, 0.050, 0.070 },
				{ -0.905, 1.405, 0.067, 0.064, 0.092 },
				{ -0.815, 1.410, 0.062, 0.068, 0.092 },
				{ -0.730, 1.310, 0.066, 0.092, 0.105 },
				{ -0.620, 1.165, 0.086, 0.130, 0.150 },
				{ -0.480, 1.020, 0.128, 0.170, 0.215 },
				{ -0.310, 0.925, 0.168, 0.285, 0.290 },
				{ -0.120, 0.905, 0.192, 0.262, 0.275 },
				{ 0.080, 0.900, 0.202, 0.222, 0.250 },
				{ 0.280, 0.918, 0.186, 0.218, 0.215 },
				{ 0.440, 0.930, 0.160, 0.212, 0.180 },
				{ 0.570, 0.900, 0.106, 0.160, 0.140 },
				{ 0.630, 0.865, 0.034, 0.060, 0.060 },
			},
			Head = 5,
			Neck = 9,
			Pivot = { 0.86, -0.38 },
		})
		body.Legs({
			Front = true,
			Knee = 4,
			Ankle = 6,
			Rows = {
				{ 0.880, -0.300, 0.058, 0.140, 0.120, 0.106 },
				{ 0.720, -0.340, 0.050, 0.092, 0.098, 0.090 },
				{ 0.590, -0.372, 0.037, 0.050, 0.054, 0.094 },
				{ 0.430, -0.395, 0.034, 0.037, 0.033, 0.096 },
				{ 0.280, -0.382, 0.021, 0.022, 0.024, 0.094 },
				{ 0.135, -0.375, 0.024, 0.022, 0.029, 0.092 },
				{ 0.060, -0.398, 0.025, 0.027, 0.028, 0.092 },
				{ 0.000, -0.420, 0.031, 0.043, 0.032, 0.092 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 5,
			Ankle = 7,
			Rows = {
				{ 0.900, 0.380, 0.074, 0.170, 0.155, 0.092 },
				{ 0.740, 0.355, 0.069, 0.132, 0.130, 0.092 },
				{ 0.600, 0.380, 0.049, 0.070, 0.068, 0.100 },
				{ 0.500, 0.440, 0.033, 0.042, 0.038, 0.096 },
				{ 0.435, 0.482, 0.030, 0.033, 0.036, 0.094 },
				{ 0.285, 0.462, 0.021, 0.023, 0.025, 0.092 },
				{ 0.135, 0.445, 0.023, 0.022, 0.028, 0.090 },
				{ 0.060, 0.422, 0.025, 0.027, 0.028, 0.090 },
				{ 0.000, 0.400, 0.030, 0.042, 0.031, 0.090 },
			},
		})
		body.Tail({ Rows = {
			{ 0.590, 0.980, 0.026, 0.024, 0.024 },
			{ 0.645, 0.880, 0.018, 0.017, 0.017 },
			{ 0.662, 0.680, 0.014, 0.014, 0.014 },
			{ 0.668, 0.500, 0.036, 0.034, 0.034 },
			{ 0.672, 0.330, 0.005, 0.005, 0.005 },
		} })
		body.Ears({ Foot = Vector3.new(0.054, 1.445, -0.815), Tip = Vector3.new(0.185, 1.500, -0.775), Wide = 0.038 })
		body.Eyes({ At = Vector3.new(0.057, 1.420, -0.915), Radius = 0.017 })
		if variant == CALF then
			body.Horn({ Pair = true, Rows = {
				{ 0.036, 1.455, -0.862, 0.017 },
				{ 0.044, 1.560, -0.835, 0.012 },
				{ 0.052, 1.650, -0.795, 0.004 },
			} })
		else
			body.Horn({ Pair = true, Rows = {
				{ 0.034, 1.455, -0.868, 0.022 },
				{ 0.046, 1.630, -0.815, 0.020 },
				{ 0.070, 1.810, -0.700, 0.017 },
				{ 0.098, 1.945, -0.510, 0.014 },
				{ 0.118, 2.010, -0.280, 0.010 },
				{ 0.122, 2.005, -0.080, 0.004 },
			} })
		end
	end,
}

return Oryx
