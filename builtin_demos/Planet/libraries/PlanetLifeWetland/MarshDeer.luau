--!strict
-- A deer of the reeds, a relative of Père David's: long in the face, with broad hooves for mud and a tail down to the
-- hocks. The antlers of the stag look put on back to front: the beam forks in front and one long tine points behind.
-- It is a head taller than the real one, for the reeds here are.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tones = require(script.Parent.Tones)

local c, soft = Color3.new, Tones.Soft

local MarshDeer: Kinds.Species = {
	Name = "Wetland Marsh Deer",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 6,
	Count = { 6, 14 },
	Spread = 24,
	Roam = 80,
	Length = 2.05,
	Size = { 1.15, 1.32 },
	Speed = { 1.2, 3.4, 11 },
	Stride = { 1.25, 2.4, 4.8 },
	Lift = 0.13,
	Feed = { 1.62, -0.55 },
	Lie = 0.5,
	Stay = 85,
	Feeding = 0.45,
	Lying = 0.12,
	Shy = 24,
	Reach = 420,
	Slope = 20,
	Wade = 0.7,
	Variants = { { Share = 0.14 }, { Share = 0.66, Size = 0.9 }, { Share = 0.2, Size = 0.6 } },
	Coat = {
		-- The spots are the fawn's alone.
		Pattern = "Spots",
		PatternSize = 0.12,
		PatternColour = c(0.60, 0.52, 0.42),
		Roughness = 0.93,
		Shag = 2.2,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Horn" then
				return c(0.17, 0.125, 0.085):Lerp(c(0.48, 0.41, 0.32), soft(1.85, 2.2, p.Y))
			elseif part == "Eye" then
				return c(0.012, 0.008, 0.005)
			end
			local back = if variant == 1 then c(0.190, 0.098, 0.050) elseif variant == 2 then c(0.235, 0.130, 0.068) else c(0.27, 0.135, 0.062)
			local pale, dark = c(0.50, 0.42, 0.32), c(0.045, 0.032, 0.026)
			local colour = Tones.Worn(back, p, 0.17, 0.5)
			local trunk = soft(-0.80, -0.50, p.Z)
			-- Greyer on the flanks, darker towards the back.
			colour = colour:Lerp(c(0.20, 0.145, 0.105), soft(1.02, 0.78, p.Y) * 0.45 * trunk)
			colour = colour:Lerp(c(back.R * 0.45, back.G * 0.42, back.B * 0.42), soft(1.04, 1.19, p.Y) * trunk * 0.55)
			if part == "Leg" then
				colour = colour:Lerp(pale, soft(0.0, -0.7, out.X * math.sign(p.X)) * soft(0.86, 0.66, p.Y) * 0.6)
				colour = colour:Lerp(c(0.12, 0.085, 0.062), soft(0.62, 0.36, p.Y) * 0.75)
				colour = colour:Lerp(dark, soft(0.3, -0.6, out.Z) * soft(0.66, 0.46, p.Y) * 0.6)
				return colour:Lerp(c(0.02, 0.017, 0.015), soft(0.066, 0.05, p.Y))
			elseif part == "Ear" then
				return back:Lerp(pale, soft(0.1, -0.5, out.Z) * 0.75)
			elseif part == "Tail" then
				return colour:Lerp(dark, soft(0.74, 0.62, p.Y))
			end
			-- A dark line all along the back, broken at its edge.
			local line = math.abs(p.X) + math.noise(p.Z * 11, 4.4, p.X * 6) * 0.02
			colour = colour:Lerp(dark, soft(0.040, 0.012, line) * soft(0.3, 0.7, out.Y) * soft(-0.92, -0.75, p.Z) * 0.8)
			local ragged = math.noise(p.Z * 8, p.X * 5, 2.7) * 0.28
			colour = colour:Lerp(pale, soft(-0.52, -0.82, out.Y + ragged) * (0.2 + 0.8 * trunk) * 0.9)
			colour = colour:Lerp(pale, soft(0.45, 0.85, out.Z) * soft(0.62, 0.71, p.Z) * 0.75)
			-- The stag's neck is dark and rough below.
			if variant == 1 then
				colour = colour:Lerp(c(0.075, 0.048, 0.032), soft(0.1, -0.6, out.Y) * soft(-0.98, -0.86, p.Z) * soft(-0.42, -0.62, p.Z) * 0.85)
			end
			if p.Z < -0.92 then
				-- Pale round the eye and at the lips, and a darker bridge to the nose.
				local eye = (Vector3.new(math.abs(p.X), p.Y, p.Z) - Vector3.new(0.070, 1.460, -1.070)).Magnitude
				colour = colour:Lerp(pale, soft(0.062, 0.028, eye) * 0.42)
				colour = colour:Lerp(c(0.11, 0.065, 0.040), soft(0.5, 0.9, out.Y) * soft(-1.08, -1.18, p.Z) * 0.75)
				colour = colour:Lerp(pale, soft(-1.28, -1.335, p.Z) * soft(0.15, -0.3, out.Y) * 0.9)
				colour = colour:Lerp(c(0.022, 0.018, 0.018), soft(-1.33, -1.355, p.Z) * soft(-0.5, -0.1, out.Y))
			end
			return colour
		end,
		Marks = function(p: Vector3, out: Vector3, part: string, variant: number): number
			if variant ~= 3 or part ~= "Body" and part ~= "Leg" then
				return 0
			end
			return soft(0.72, 0.86, p.Y) * soft(-0.62, -0.46, p.Z) * soft(-0.4, 0.0, out.Y) * 0.75
		end,
	},
	Build = function(body: any, level: number, variant: number)
		-- The stag's neck is swollen, the fawn's is thin.
		local n = if variant == 1 then 1.2 elseif variant == 2 then 0.96 else 0.85
		body.Spine({
			Rows = {
				{ -1.385, 1.268, 0.036, 0.030, 0.036 },
				{ -1.345, 1.286, 0.055, 0.046, 0.054 },
				{ -1.220, 1.348, 0.050, 0.052, 0.064 },
				{ -1.080, 1.424, 0.073, 0.068, 0.096 },
				{ -0.950, 1.470, 0.076, 0.072, 0.118 },
				{ -0.865, 1.385, 0.068 * n, 0.088 * n, 0.110 * n },
				{ -0.620, 1.115, 0.118 * n, 0.142 * n, 0.215 * n },
				{ -0.430, 0.965, 0.180, 0.236, 0.306 },
				{ -0.120, 0.935, 0.204, 0.194, 0.272 },
				{ 0.380, 0.970, 0.176, 0.192, 0.190 },
				{ 0.550, 0.945, 0.184, 0.232, 0.240 },
				{ 0.690, 0.905, 0.130, 0.178, 0.205 },
				{ 0.755, 0.890, 0.046, 0.076, 0.086 },
			},
			Head = 5,
			Neck = 7,
			Pivot = { 0.92, -0.50 },
		})
		body.Legs({
			Front = true,
			Knee = 5,
			Ankle = 7,
			Rows = {
				{ 1.130, -0.370, 0.050, 0.075, 0.075, 0.055 },
				{ 0.985, -0.410, 0.066, 0.118, 0.114, 0.102 },
				{ 0.825, -0.438, 0.062, 0.110, 0.110, 0.112 },
				{ 0.650, -0.462, 0.048, 0.064, 0.074, 0.114 },
				{ 0.475, -0.480, 0.035, 0.040, 0.036, 0.106 },
				{ 0.320, -0.462, 0.023, 0.024, 0.029, 0.102 },
				{ 0.150, -0.456, 0.027, 0.026, 0.033, 0.100 },
				{ 0.066, -0.484, 0.024, 0.028, 0.027, 0.100 },
				{ 0.000, -0.512, 0.044, 0.060, 0.036, 0.104 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 6,
			Ankle = 8,
			Rows = {
				{ 1.110, 0.500, 0.060, 0.096, 0.096, 0.058 },
				{ 0.970, 0.485, 0.072, 0.160, 0.152, 0.102 },
				{ 0.825, 0.475, 0.070, 0.158, 0.160, 0.110 },
				{ 0.680, 0.475, 0.058, 0.100, 0.102, 0.112 },
				{ 0.550, 0.540, 0.036, 0.050, 0.042, 0.110 },
				{ 0.475, 0.588, 0.032, 0.035, 0.041, 0.106 },
				{ 0.310, 0.562, 0.023, 0.026, 0.030, 0.102 },
				{ 0.150, 0.545, 0.027, 0.026, 0.033, 0.100 },
				{ 0.066, 0.516, 0.024, 0.028, 0.027, 0.100 },
				{ 0.000, 0.488, 0.044, 0.060, 0.036, 0.104 },
			},
		})
		body.Tail({ Rows = {
			{ 0.705, 1.020, 0.030, 0.028, 0.028 },
			{ 0.785, 0.860, 0.021, 0.019, 0.019 },
			{ 0.808, 0.600, 0.034, 0.032, 0.032 },
			{ 0.812, 0.480, 0.030, 0.028, 0.028 },
			{ 0.815, 0.385, 0.004, 0.004, 0.004 },
		} })
		body.Ears({ Foot = Vector3.new(0.055, 1.515, -0.925), Tip = Vector3.new(0.245, 1.585, -0.850), Wide = 0.054 })
		body.Eyes({ At = Vector3.new(0.066, 1.462, -1.072), Radius = 0.018 })
		if variant == 1 then
			-- The beam, its fork in front, the long tine behind, and a small one that only shows near by.
			local sides = if level == 1 then 5 else nil
			body.Horn({ Pair = true, Sides = sides, Rows = {
				{ 0.040, 1.515, -0.990, 0.034 },
				{ 0.080, 1.640, -1.000, 0.029 },
				{ 0.165, 1.840, -1.035, 0.026 },
				{ 0.250, 2.020, -0.985, 0.019 },
				{ 0.265, 2.210, -0.880, 0.005 },
			} })
			body.Horn({ Pair = true, Sides = sides, Rows = {
				{ 0.066, 1.610, -0.985, 0.026 },
				{ 0.140, 1.680, -0.850, 0.023 },
				{ 0.215, 1.750, -0.660, 0.018 },
				{ 0.255, 1.860, -0.440, 0.005 },
			} })
			if level < 3 then
				body.Horn({ Pair = true, Sides = if level == 1 then 4 else nil, Rows = {
					{ 0.160, 1.825, -1.030, 0.022 },
					{ 0.205, 1.930, -1.140, 0.017 },
					{ 0.230, 2.080, -1.190, 0.004 },
				} })
			end
			if level == 1 then
				body.Horn({ Pair = true, Sides = 4, Rows = {
					{ 0.240, 2.000, -0.990, 0.016 },
					{ 0.310, 2.080, -0.985, 0.012 },
					{ 0.355, 2.190, -0.950, 0.003 },
				} })
			end
		end
	end,
}

return MarshDeer
