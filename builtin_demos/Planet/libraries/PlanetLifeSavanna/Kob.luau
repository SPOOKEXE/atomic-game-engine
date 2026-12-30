--!strict
-- A red-brown antelope as big as an eland, for the grass here is over a metre high and hides what is smaller. One in a
-- group is the ram, darker, with a thick neck and ringed horns bent like a lyre.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tones = require(script.Parent.Tones)

local c, soft = Color3.new, Tones.Soft

local Kob: Kinds.Species = {
	Name = "Savanna Kob",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 6,
	Count = { 7, 18 },
	Spread = 25,
	Roam = 80,
	Length = 1.5,
	Size = { 1.25, 1.5 },
	Speed = { 1.15, 3.2, 12 },
	Stride = { 1.02, 2.1, 4.2 },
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
		Roughness = 0.92,
		Shag = 0.9,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Horn" then
				return c(0.05, 0.042, 0.035)
			elseif part == "Eye" then
				return c(0.012, 0.008, 0.005)
			end
			local back = if variant == 1 then c(0.200, 0.088, 0.034) elseif variant == 2 then c(0.285, 0.136, 0.055) else c(0.33, 0.185, 0.09)
			local pale, dark = c(0.56, 0.49, 0.39), c(0.045, 0.030, 0.022)
			local colour = Tones.Worn(back, p, 0.16, 0.34)
			-- A darker saddle along the back. It goes by the height alone, so that it runs on from the trunk over shoulder
			-- and haunch.
			local trunk = soft(-0.62, -0.40, p.Z)
			colour = colour:Lerp(c(back.R * 0.42, back.G * 0.40, back.B * 0.40), soft(0.84, 0.97, p.Y) * trunk * 0.7)
			if part == "Leg" then
				-- The coat of the trunk on the haunch, pale inside, dark down the front, a white band over the hoof, and the hoof black.
				colour = colour:Lerp(pale, soft(0.0, -0.7, out.X * math.sign(p.X)) * soft(0.72, 0.55, p.Y) * 0.55)
				colour = colour:Lerp(dark, soft(0.25, -0.6, out.Z) * soft(0.60, 0.42, p.Y) * 0.9)
				colour = colour:Lerp(pale, soft(0.05, 0.07, p.Y) * soft(0.15, 0.11, p.Y))
				return colour:Lerp(c(0.02, 0.017, 0.015), soft(0.055, 0.04, p.Y))
			elseif part == "Ear" then
				local rim = soft(1.375, 1.395, p.Y)
				return back:Lerp(pale, soft(0.1, -0.5, out.Z) * 0.7):Lerp(dark, rim * 0.9)
			elseif part == "Tail" then
				return colour:Lerp(pale, soft(0.0, -0.5, out.Z) * 0.6):Lerp(dark, soft(0.62, 0.54, p.Y))
			end
			-- An uneven edge to the white of the belly.
			local ragged = math.noise(p.Z * 9, p.X * 5, 2.7) * 0.28
			colour = colour:Lerp(pale, soft(-0.52, -0.80, out.Y + ragged) * (0.15 + 0.85 * trunk))
			-- The rump is white beside the tail, and so is the bib on the throat.
			colour = colour:Lerp(pale, soft(0.35, 0.8, out.Z) * soft(0.50, 0.58, p.Z) * 0.85)
			if p.Z < -0.60 and p.Y > 1.0 then
				colour = colour:Lerp(pale, soft(-0.35, -0.75, out.Y) * soft(-0.62, -0.70, p.Z) * 0.9)
				local eye = (Vector3.new(math.abs(p.X), p.Y, p.Z) - Vector3.new(0.055, 1.290, -0.832)).Magnitude
				colour = colour:Lerp(pale, soft(0.046, 0.026, eye) * 0.5)
				-- A dark blaze down the bridge of the nose, white lips, a black nose.
				colour = colour:Lerp(c(0.09, 0.045, 0.022), soft(0.55, 0.9, out.Y) * soft(-0.80, -0.90, p.Z) * 0.8)
				colour = colour:Lerp(pale, soft(-1.02, -1.05, p.Z) * soft(0.1, -0.3, out.Y) * 0.9)
				colour = colour:Lerp(c(0.025, 0.019, 0.018), soft(-1.045, -1.065, p.Z) * soft(-0.5, -0.1, out.Y))
			end
			return colour
		end,
	},
	Build = function(body: any, _level: number, variant: number)
		-- The ram's neck is swollen, the calf's is thin.
		local n = if variant == 1 then 1.18 elseif variant == 2 then 1 else 0.92
		body.Spine({
			Rows = {
				{ -1.082, 1.158, 0.026, 0.022, 0.026 },
				{ -1.050, 1.172, 0.036, 0.032, 0.038 },
				{ -0.960, 1.216, 0.040, 0.044, 0.052 },
				{ -0.850, 1.274, 0.056, 0.058, 0.074 },
				{ -0.760, 1.294, 0.060, 0.060, 0.088 },
				{ -0.680, 1.215, 0.058 * n, 0.076 * n, 0.092 * n },
				{ -0.590, 1.080, 0.074 * n, 0.100 * n, 0.128 * n },
				{ -0.470, 0.945, 0.108 * n, 0.130 * n, 0.190 },
				{ -0.320, 0.830, 0.156, 0.192, 0.258 },
				{ -0.120, 0.800, 0.168, 0.152, 0.240 },
				{ 0.110, 0.790, 0.174, 0.142, 0.200 },
				{ 0.300, 0.835, 0.152, 0.138, 0.165 },
				{ 0.440, 0.805, 0.156, 0.176, 0.200 },
				{ 0.560, 0.775, 0.110, 0.135, 0.160 },
				{ 0.615, 0.760, 0.040, 0.060, 0.070 },
			},
			Head = 5,
			Neck = 8,
			Pivot = { 0.78, -0.38 },
		})
		-- The first row of a leg is inside the trunk, and the second just as wide as it, so that shoulder and haunch
		-- come out of it with no edge.
		body.Legs({
			Front = true,
			Knee = 5,
			Ankle = 7,
			Rows = {
				{ 0.950, -0.290, 0.040, 0.060, 0.060, 0.045 },
				{ 0.820, -0.325, 0.056, 0.098, 0.096, 0.099 },
				{ 0.690, -0.350, 0.052, 0.092, 0.092, 0.100 },
				{ 0.545, -0.375, 0.040, 0.052, 0.062, 0.092 },
				{ 0.400, -0.392, 0.028, 0.032, 0.028, 0.084 },
				{ 0.270, -0.375, 0.018, 0.018, 0.023, 0.080 },
				{ 0.130, -0.370, 0.021, 0.020, 0.026, 0.078 },
				{ 0.060, -0.394, 0.018, 0.021, 0.021, 0.078 },
				{ 0.000, -0.412, 0.027, 0.038, 0.027, 0.078 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 6,
			Ankle = 8,
			Rows = {
				{ 0.930, 0.410, 0.050, 0.080, 0.080, 0.050 },
				{ 0.810, 0.395, 0.062, 0.138, 0.134, 0.098 },
				{ 0.690, 0.385, 0.060, 0.130, 0.134, 0.100 },
				{ 0.570, 0.385, 0.050, 0.084, 0.086, 0.092 },
				{ 0.455, 0.440, 0.030, 0.040, 0.034, 0.092 },
				{ 0.390, 0.478, 0.026, 0.028, 0.032, 0.088 },
				{ 0.255, 0.458, 0.018, 0.020, 0.023, 0.084 },
				{ 0.130, 0.442, 0.021, 0.020, 0.026, 0.082 },
				{ 0.060, 0.418, 0.018, 0.021, 0.021, 0.082 },
				{ 0.000, 0.398, 0.027, 0.038, 0.027, 0.082 },
			},
		})
		body.Tail({ Rows = {
			{ 0.575, 0.880, 0.026, 0.022, 0.022 },
			{ 0.630, 0.800, 0.020, 0.016, 0.016 },
			{ 0.645, 0.660, 0.015, 0.014, 0.014 },
			{ 0.650, 0.560, 0.024, 0.024, 0.024 },
			{ 0.655, 0.440, 0.004, 0.004, 0.004 },
		} })
		body.Ears({ Foot = Vector3.new(0.045, 1.330, -0.745), Tip = Vector3.new(0.190, 1.425, -0.700), Wide = 0.040 })
		body.Eyes({ At = Vector3.new(0.052, 1.296, -0.838), Radius = 0.0175 })
		if variant == 1 then
			body.Horn({ Pair = true, Rows = {
				{ 0.028, 1.325, -0.785, 0.023 },
				{ 0.048, 1.430, -0.740, 0.020 },
				{ 0.090, 1.550, -0.680, 0.017 },
				{ 0.104, 1.660, -0.672, 0.012 },
				{ 0.082, 1.760, -0.715, 0.004 },
			} })
		end
	end,
}

return Kob
