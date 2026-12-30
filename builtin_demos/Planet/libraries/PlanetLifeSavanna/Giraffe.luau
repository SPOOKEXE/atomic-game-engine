--!strict
-- Giraffes, whose heads stand among the crowns of the thorn trees: the animal that is seen first. A bull is darker, with
-- heavier horns.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tones = require(script.Parent.Tones)

local c, soft = Color3.new, Tones.Soft

local Giraffe: Kinds.Species = {
	Name = "Savanna Giraffe",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 2.4,
	Count = { 3, 6 },
	Spread = 37,
	Roam = 120,
	Length = 3.0,
	Size = { 0.94, 1.06 },
	Speed = { 1.25, 3.4, 11 },
	Stride = { 1.95, 3.5, 5.6 },
	Lift = 0.18,
	-- It browses: the neck is laid a little forward and the muzzle works among leaves.
	Feed = { 0.30, -0.35 },
	Lie = 1.55,
	Stay = 95,
	Feeding = 0.6,
	Lying = 0.06,
	Shy = 18,
	Reach = 650,
	Slope = 20,
	Variants = { { Share = 0.25, Size = 1.08 }, { Share = 0.55, Size = 0.96 }, { Share = 0.2, Size = 0.6 } },
	Coat = {
		-- The paint is the pale net, the pattern the brown fields within it.
		Pattern = "Patches",
		PatternSize = 0.30,
		PatternColour = c(0.215, 0.092, 0.036),
		Roughness = 0.9,
		Shag = 0.6,
		Marks = function(p: Vector3, out: Vector3, part: string, variant: number): number
			local much = if variant == 1 then 0.98 elseif variant == 2 then 0.88 else 0.72
			-- The fields differ in depth, and go out down the legs, under the belly and on the face.
			much *= 0.88 + 0.3 * math.noise(p.X * 1.1, p.Y * 1.3, p.Z * 1.3)
			if part == "Leg" then
				return much * soft(0.95, 1.45, p.Y)
			elseif part == "Body" then
				return much * soft(-0.95, -0.55, out.Y) * soft(-1.80, -1.62, p.Z)
			end
			return 0
		end,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local net, brown, dark = c(0.50, 0.385, 0.235), c(0.24, 0.115, 0.050), c(0.030, 0.022, 0.018)
			if part == "Eye" then
				return c(0.012, 0.008, 0.005)
			elseif part == "Mane" then
				return c(0.17, 0.075, 0.030)
			elseif part == "Knob" then
				return brown:Lerp(dark, soft(4.98, 5.05, p.Y))
			elseif part == "Tail" then
				return net:Lerp(dark, soft(1.75, 1.60, p.Y))
			end
			local colour = Tones.Worn(net, p, 0.35, 0.26)
			if part == "Leg" then
				colour = colour:Lerp(c(0.46, 0.355, 0.235), soft(1.30, 0.70, p.Y) * 0.8)
				-- Dirt from the ground, knees rubbed dark, dark hooves.
				colour = colour:Lerp(c(0.30, 0.19, 0.10), soft(0.12, 0.0, math.abs(p.Y - 1.03)) * soft(0.2, -0.6, out.Z) * 0.5)
				return colour:Lerp(c(0.045, 0.034, 0.026), soft(0.125, 0.095, p.Y))
			elseif part == "Ear" then
				return colour:Lerp(c(0.62, 0.55, 0.44), soft(0.1, -0.5, out.Z) * 0.7)
			end
			-- A brown face, pale lips and cheeks.
			local face = soft(-1.80, -1.98, p.Z)
			colour = colour:Lerp(if variant == 1 then c(0.20, 0.095, 0.045) else brown, face * soft(-0.1, 0.7, out.Y) * 0.8)
			colour = colour:Lerp(c(0.36, 0.27, 0.19), soft(-2.22, -2.32, p.Z) * 0.8)
			return colour:Lerp(c(0.60, 0.52, 0.40), soft(-0.5, -0.95, out.Y) * soft(-0.8, -0.4, p.Z) * 0.6)
		end,
	},
	Build = function(body: any, level: number, variant: number)
		body.Spine({
			Rows = {
				{ -2.360, 4.500, 0.050, 0.042, 0.050 },
				{ -2.290, 4.535, 0.074, 0.060, 0.074 },
				{ -2.120, 4.625, 0.072, 0.070, 0.088 },
				{ -1.930, 4.740, 0.108, 0.092, 0.130 },
				{ -1.780, 4.790, 0.098, 0.100, 0.160 },
				{ -1.650, 4.600, 0.092, 0.120, 0.140 },
				{ -1.430, 4.150, 0.105, 0.155, 0.170 },
				{ -1.150, 3.560, 0.130, 0.205, 0.225 },
				{ -0.870, 3.050, 0.180, 0.280, 0.330 },
				{ -0.550, 2.680, 0.265, 0.340, 0.520 },
				{ -0.120, 2.480, 0.345, 0.350, 0.560 },
				{ 0.300, 2.360, 0.345, 0.350, 0.460 },
				{ 0.600, 2.290, 0.285, 0.310, 0.400 },
				{ 0.800, 2.210, 0.130, 0.180, 0.200 },
			},
			Head = 5,
			Neck = 10,
			Pivot = { 2.60, -0.55 },
		})
		body.Legs({
			Front = true,
			Knee = 5,
			Ankle = 8,
			Rows = {
				{ 2.880, -0.420, 0.090, 0.160, 0.160, 0.090 },
				{ 2.560, -0.480, 0.110, 0.220, 0.220, 0.168 },
				{ 2.100, -0.540, 0.112, 0.205, 0.215, 0.185 },
				{ 1.560, -0.610, 0.076, 0.100, 0.105, 0.205 },
				{ 1.030, -0.665, 0.072, 0.080, 0.072, 0.195 },
				{ 0.800, -0.635, 0.050, 0.054, 0.062, 0.190 },
				{ 0.320, -0.620, 0.046, 0.052, 0.062, 0.185 },
				{ 0.180, -0.640, 0.055, 0.058, 0.068, 0.185 },
				{ 0.075, -0.690, 0.058, 0.072, 0.064, 0.185 },
				{ 0.000, -0.715, 0.074, 0.100, 0.074, 0.185 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 6,
			Ankle = 8,
			Rows = {
				{ 2.600, 0.400, 0.100, 0.170, 0.150, 0.110 },
				{ 2.290, 0.420, 0.135, 0.270, 0.250, 0.188 },
				{ 2.000, 0.440, 0.130, 0.265, 0.270, 0.190 },
				{ 1.650, 0.480, 0.100, 0.175, 0.170, 0.200 },
				{ 1.300, 0.590, 0.066, 0.085, 0.078, 0.200 },
				{ 1.110, 0.660, 0.062, 0.068, 0.078, 0.195 },
				{ 0.700, 0.615, 0.047, 0.054, 0.062, 0.190 },
				{ 0.180, 0.565, 0.055, 0.058, 0.068, 0.185 },
				{ 0.075, 0.520, 0.058, 0.072, 0.064, 0.185 },
				{ 0.000, 0.500, 0.074, 0.100, 0.074, 0.185 },
			},
		})
		body.Tail({ Rows = {
			{ 0.760, 2.400, 0.045, 0.040, 0.040 },
			{ 0.880, 2.100, 0.030, 0.026, 0.026 },
			{ 0.900, 1.720, 0.020, 0.020, 0.020 },
			{ 0.910, 1.480, 0.040, 0.045, 0.045 },
			{ 0.920, 1.080, 0.008, 0.010, 0.010 },
		} })
		body.Blade({ Part = "Mane", Thick = 0.016, Rows = {
			{ -1.700, 4.830, 4.960, -1.660 },
			{ -1.540, 4.620, 4.690, -1.440 },
			{ -1.280, 4.090, 4.150, -1.170 },
			{ -1.000, 3.550, 3.600, -0.880 },
			{ -0.640, 3.060, 3.080, -0.560 },
		} })
		body.Ears({ Foot = Vector3.new(0.080, 4.860, -1.770), Tip = Vector3.new(0.310, 4.940, -1.700), Wide = 0.052 })
		body.Eyes({ At = Vector3.new(0.098, 4.770, -1.965), Radius = 0.026 })
		-- The two horns, blunt and set with hair.
		local thick = if variant == 1 then 1.3 else 1
		body.Horn({ Pair = true, Part = "Knob", Skin = 0, Rows = {
			{ 0.050, 4.850, -1.830, 0.030 * thick },
			{ 0.066, 4.990, -1.790, 0.021 * thick },
			{ 0.074, 5.080, -1.765, 0.030 * thick },
		} })
	end,
}

return Giraffe
