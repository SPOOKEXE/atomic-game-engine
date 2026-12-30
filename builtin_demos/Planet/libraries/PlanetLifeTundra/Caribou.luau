--!strict
-- The caribou: a bull with a white neck and antlers that sweep back and then forward over his head, a cow with small
-- ones, and a calf. A long low head, broad hooves, dark legs under a pale belly. A third larger than
-- those of the Earth, for the birches here stand chest high and hide what is smaller.

local Fur = require(script.Parent.Parent.PlanetLife.Fur)
local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)

local c, soft = Color3.new, Fur.Soft

local Caribou: Kinds.Species = {
	Name = "Tundra Caribou",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 7,
	Count = { 9, 22 },
	Spread = 27,
	Roam = 120,
	Length = 1.95,
	Size = { 1.36, 1.54 },
	Speed = { 1.2, 3.4, 13 },
	Stride = { 1.35, 2.5, 4.6 },
	Lift = 0.13,
	Feed = { 1.2, -0.3, 0.1 },
	Lie = 0.5,
	Stay = 70,
	Feeding = 0.32,
	Lying = 0.07,
	Shy = 20,
	Reach = 420,
	Slope = 26,
	Wade = 0.3,
	Variants = { { Share = 0.38 }, { Share = 0.44, Size = 0.9 }, { Share = 0.18, Size = 0.64 } },
	Coat = {
		Roughness = 0.92,
		Shag = 2,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Horn" then
				return c(0.17, 0.105, 0.06):Lerp(c(0.42, 0.33, 0.22), soft(1.55, 2.2, p.Y + 0.2 * math.noise(p.X * 8, p.Y * 8, p.Z * 8)))
			elseif part == "Eye" then
				return c(0.012, 0.008, 0.005)
			end
			local calf = variant == 3
			local back = if variant == 1 then c(0.150, 0.100, 0.066) elseif calf then c(0.21, 0.135, 0.085) else c(0.185, 0.135, 0.095)
			local cream = if variant == 1 then c(0.60, 0.555, 0.475) else c(0.44, 0.39, 0.32)
			local dark = c(0.062, 0.042, 0.030)
			local colour = Fur.Worn(Fur.Worn(back, p, 0.2, 0.42), p, 0.06, 0.22)
			if part == "Leg" then
				-- The flank's brown on shoulder and haunch, dark shins, a white band over the hoof.
				colour = colour:Lerp(cream, soft(0.92, 0.76, p.Y) * soft(0.58, 0.72, p.Y) * 0.34)
				colour = colour:Lerp(dark, soft(0.70, 0.42, p.Y) * 0.8)
				colour = colour:Lerp(cream, soft(0.1, -0.7, out.X * math.sign(p.X)) * soft(0.42, 0.55, p.Y) * 0.6)
				colour = colour:Lerp(cream, soft(0.065, 0.085, p.Y) * soft(0.17, 0.125, p.Y) * 0.9)
				return colour:Lerp(c(0.018, 0.015, 0.014), soft(0.07, 0.05, p.Y))
			elseif part == "Ear" then
				return back:Lerp(cream, soft(0.1, -0.5, out.Z) * 0.6)
			elseif part == "Tail" then
				return cream:Lerp(back, soft(0.1, 0.7, out.Y) * 0.7)
			end
			local ragged = 0.10 * math.noise(p.X * 7, p.Y * 7, p.Z * 7)
			-- A paler band low on the flank, a white belly and a white rump.
			colour = colour:Lerp(cream, soft(0.92, 0.72, p.Y + ragged) * (if variant == 1 then 0.42 else 0.55))
			colour = colour:Lerp(cream, soft(-0.45, -0.85, out.Y + ragged))
			colour = colour:Lerp(cream, soft(0.56, 0.66, p.Z + ragged * 0.7) * 0.9)
			-- The neck: white down to the shoulder in a bull, washed grey in the others.
			local neck = soft(-0.28, -0.60, p.Z + ragged * 2.2) * (if variant == 1 then 0.95 elseif calf then 0.30 else 0.62)
			colour = colour:Lerp(cream, neck * soft(-0.96, -0.84, p.Z))
			if part == "Lock" then
				return colour:Lerp(cream, 0.12)
			elseif part == "Root" then
				return Color3.new(colour.R * 0.84, colour.G * 0.83, colour.B * 0.82)
			end
			if p.Z < -0.88 then
				-- A dark face, a pale ring round the eye, a white tip to the muzzle.
				colour = colour:Lerp(back:Lerp(dark, 0.45), soft(-0.90, -1.02, p.Z) * 0.8)
				local eye = (Vector3.new(math.abs(p.X), p.Y, p.Z) - Vector3.new(0.066, 1.185, -1.030)).Magnitude
				colour = colour:Lerp(cream, soft(0.050, 0.028, eye) * 0.45)
				colour = colour:Lerp(cream, soft(-1.225, -1.262, p.Z) * 0.8)
				local hole = (Vector3.new(math.abs(p.X), p.Y, p.Z) - Vector3.new(0.034, 1.055, -1.282)).Magnitude
				colour = colour:Lerp(c(0.015, 0.012, 0.012), soft(0.026, 0.014, hole))
			end
			return colour
		end,
	},
	Build = function(body: any, level: number, variant: number)
		local bull, calf = variant == 1, variant == 3
		local n = if bull then 1.12 elseif calf then 0.86 else 0.96
		-- A calf has a short face.
		local nose = if calf then 0.10 else 0
		local rows = {
			{ -1.300 + nose, 1.020 + nose * 0.4, 0.034, 0.028, 0.034 },
			{ -1.272 + nose, 1.036 + nose * 0.4, 0.053, 0.048, 0.054 },
			{ -1.180 + nose * 0.8, 1.080 + nose * 0.3, 0.054, 0.056, 0.068 },
			{ -1.055 + nose * 0.4, 1.140, 0.064, 0.066, 0.090 },
			{ -0.950, 1.180, 0.074, 0.068, 0.108 },
			{ -0.860, 1.165, 0.072, 0.084 * n, 0.125 * n },
			{ -0.740, 1.085, 0.086 * n, 0.112 * n, 0.172 * n },
			{ -0.590, 1.000, 0.116 * n, 0.150 * n, 0.225 * n },
			{ -0.420, 0.930, 0.165, 0.240, 0.285 },
			{ -0.220, 0.905, 0.196, 0.268, 0.300 },
			{ 0.060, 0.890, 0.212, 0.232, 0.290 },
			{ 0.310, 0.900, 0.200, 0.222, 0.255 },
			{ 0.500, 0.900, 0.182, 0.235, 0.230 },
			{ 0.640, 0.880, 0.132, 0.188, 0.190 },
			{ 0.700, 0.870, 0.045, 0.080, 0.090 },
		}
		body.Spine({ Rows = rows, Head = 6, Neck = 9, Pivot = { 0.89, -0.44 }, Sides = ({ 12, 8, 5 })[level] })
		body.Legs({
			Front = true,
			Knee = 5,
			Ankle = 7,
			Rows = {
				{ 1.020, -0.290, 0.040, 0.070, 0.070, 0.060 },
				{ 0.880, -0.330, 0.062, 0.118, 0.114, 0.120 },
				{ 0.760, -0.355, 0.058, 0.108, 0.105, 0.128 },
				{ 0.600, -0.380, 0.044, 0.062, 0.068, 0.116 },
				{ 0.430, -0.400, 0.034, 0.041, 0.036, 0.104 },
				{ 0.190, -0.374, 0.0225, 0.024, 0.029, 0.099 },
				{ 0.125, -0.376, 0.027, 0.027, 0.034, 0.098 },
				{ 0.062, -0.402, 0.025, 0.031, 0.029, 0.098 },
				{ 0.000, -0.425, 0.044, 0.062, 0.042, 0.098 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 5,
			Ankle = 7,
			Rows = {
				{ 1.030, 0.470, 0.050, 0.090, 0.090, 0.060 },
				{ 0.820, 0.442, 0.068, 0.158, 0.154, 0.118 },
				{ 0.620, 0.440, 0.054, 0.096, 0.095, 0.112 },
				{ 0.500, 0.500, 0.035, 0.048, 0.042, 0.108 },
				{ 0.425, 0.542, 0.031, 0.034, 0.038, 0.104 },
				{ 0.190, 0.502, 0.0225, 0.025, 0.029, 0.099 },
				{ 0.125, 0.492, 0.027, 0.027, 0.034, 0.098 },
				{ 0.062, 0.468, 0.025, 0.031, 0.029, 0.098 },
				{ 0.000, 0.444, 0.043, 0.062, 0.042, 0.098 },
			},
		})
		body.Tail({ Sway = 0.4, Rows = {
			{ 0.660, 0.985, 0.040, 0.030, 0.030 },
			{ 0.735, 0.920, 0.040, 0.028, 0.028 },
			{ 0.755, 0.830, 0.006, 0.006, 0.006 },
		} })
		-- The mane that hangs from the throat.
		if not calf then
			Fur.Hang(body, rows, { Many = { if bull then 55 else 60, if bull then 26 else 14, if bull then 2 else 0 }, From = -0.88, To = -0.42, Low = -0.99, High = -0.35, Long = if bull then 0.17 else 0.10, Wide = 0.060, Lift = 0.012, Back = 0.12, Both = true })
		end
		body.Ears({ Foot = Vector3.new(0.055, 1.225, -0.900), Tip = Vector3.new(0.170, 1.285, -0.840), Wide = 0.033 })
		body.Eyes({ At = Vector3.new(0.058, 1.176, -1.032), Radius = 0.017 })
		if calf then
			return
		end
		-- A beam and its tines: {x, y, z, radius, half its height where it is flat}.
		local function tine(rows_: { { number } }, sides: number)
			body.Horn({ Pair = true, Rows = rows_, Sides = if level == 1 then sides else 3 })
		end
		if bull then
			tine({
				{ 0.040, 1.225, -0.915, 0.026 },
				{ 0.085, 1.335, -0.830, 0.023 },
				{ 0.190, 1.475, -0.640, 0.021 },
				{ 0.310, 1.650, -0.500, 0.019 },
				{ 0.355, 1.845, -0.530, 0.017, 0.026 },
				{ 0.320, 2.005, -0.690, 0.012, 0.042 },
				{ 0.250, 2.105, -0.865, 0.004, 0.006 },
			}, 4)
			-- The shovel over the nose, the upright tines, and those beside the brow and at the back of the bend.
			tine({ { 0.050, 1.255, -0.915, 0.012 }, { 0.040, 1.300, -1.080, 0.008, 0.052 }, { 0.026, 1.345, -1.210, 0.003, 0.008 } }, 3)
			tine({ { 0.350, 1.860, -0.540, 0.014 }, { 0.390, 1.990, -0.500, 0.010, 0.014 }, { 0.395, 2.130, -0.540, 0.003 } }, 3)
			if level < 3 then
				tine({ { 0.335, 1.955, -0.625, 0.013 }, { 0.350, 2.100, -0.640, 0.009, 0.013 }, { 0.330, 2.230, -0.710, 0.003 } }, 3)
				tine({ { 0.300, 2.045, -0.750, 0.011 }, { 0.285, 2.200, -0.840, 0.003 } }, 3)
				tine({ { 0.080, 1.320, -0.850, 0.015 }, { 0.170, 1.380, -1.020, 0.010, 0.032 }, { 0.215, 1.490, -1.140, 0.003, 0.006 } }, 3)
				tine({ { 0.305, 1.640, -0.505, 0.012 }, { 0.335, 1.720, -0.385, 0.003 } }, 3)
			end
		else
			tine({
				{ 0.040, 1.225, -0.915, 0.018 },
				{ 0.075, 1.330, -0.860, 0.015 },
				{ 0.140, 1.470, -0.770, 0.013 },
				{ 0.165, 1.600, -0.770, 0.010 },
				{ 0.140, 1.700, -0.850, 0.003 },
			}, 5)
			tine({ { 0.060, 1.290, -0.880, 0.010 }, { 0.090, 1.360, -1.010, 0.003 } }, 3)
			tine({ { 0.150, 1.530, -0.770, 0.009 }, { 0.175, 1.640, -0.690, 0.003 } }, 3)
		end
	end,
}

return Caribou
