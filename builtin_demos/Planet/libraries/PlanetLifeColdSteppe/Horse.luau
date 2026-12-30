--!strict
-- The wild horse of the steppe, after Przewalski's: stocky, dun, with a heavy head, a white muzzle, a dark mane that
-- stands up and has no forelock, a dark line along the back and dark lower legs.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Hair = require(script.Parent.Hair)

local c, soft = Color3.new, Hair.Soft

local SPINE = {
	{ -1.350, 1.040, 0.036, 0.040, 0.046 },
	{ -1.315, 1.078, 0.064, 0.066, 0.080 },
	{ -1.215, 1.190, 0.062, 0.072, 0.084 },
	{ -1.090, 1.318, 0.088, 0.086, 0.138 },
	{ -0.985, 1.390, 0.088, 0.084, 0.160 },
	{ -0.860, 1.325, 0.094, 0.135, 0.190 },
	{ -0.700, 1.185, 0.118, 0.190, 0.240 },
	{ -0.500, 1.045, 0.180, 0.240, 0.330 },
	{ -0.250, 0.985, 0.235, 0.280, 0.375 },
	{ 0.080, 0.945, 0.285, 0.270, 0.355 },
	{ 0.400, 0.975, 0.258, 0.300, 0.310 },
	{ 0.600, 0.950, 0.205, 0.262, 0.285 },
	{ 0.730, 0.905, 0.090, 0.150, 0.160 },
}
local MANE = {
	{ -1.010, 1.462, 1.545, -1.030 },
	{ -0.930, 1.465, 1.600, -0.920 },
	{ -0.800, 1.400, 1.535, -0.755 },
	{ -0.640, 1.310, 1.420, -0.580 },
	{ -0.420, 1.255, 1.285, -0.360 },
}

local DARK = c(0.026, 0.019, 0.015)

local Horse: Kinds.Species = {
	Name = "Steppe Wild Horse",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 5,
	Count = { 6, 14 },
	Spread = 24,
	Roam = 110,
	Length = 2.05,
	Size = { 1.0, 1.12 },
	Speed = { 1.25, 3.4, 13 },
	Stride = { 1.5, 2.6, 5.0 },
	Lift = 0.10,
	Feed = { 1.42, -0.40 },
	Lie = 0.50,
	Stay = 85,
	Feeding = 0.55,
	Lying = 0.08,
	Shy = 24,
	Reach = 420,
	Slope = 22,
	Variants = { { Share = 0.8 }, { Share = 0.2, Size = 0.66 } },
	Coat = {
		Roughness = 0.88,
		Shag = 0.7,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Eye" then
				return c(0.010, 0.007, 0.005)
			elseif part == "Horn" then
				return c(0.012, 0.010, 0.009)
			end
			-- Dun, redder on the back and paler to the belly. A foal is paler all over.
			local back = if variant == 1 then c(0.205, 0.098, 0.036) else c(0.33, 0.185, 0.085)
			local flank = if variant == 1 then c(0.310, 0.168, 0.072) else c(0.42, 0.265, 0.14)
			local pale = c(0.50, 0.40, 0.27)
			local colour = Hair.Worn(back:Lerp(flank, soft(1.16, 0.88, p.Y)), p, 0.24, 0.22)
			if part == "Leg" then
				-- Pale inside above, black-brown from over the knee down, broken by a few faint bars.
				colour = colour:Lerp(pale, soft(0.1, -0.7, out.X * math.sign(p.X)) * soft(0.6, 0.72, p.Y) * 0.6)
				-- The trunk turns away from the sky where shoulder and haunch come out of it. Without its shade they look stuck on.
				local under = 1 - 0.24 * soft(0.62, 0.80, p.Y)
				colour = c(colour.R * under, colour.G * under, colour.B * under)
				local bars = 0.85 + 0.15 * math.sin(p.Y * 95)
				colour = colour:Lerp(DARK, soft(0.66, 0.46, p.Y) * (if variant == 1 then 0.97 else 0.65) * bars)
				return colour:Lerp(c(0.028, 0.024, 0.021), soft(0.075, 0.055, p.Y))
			elseif part == "Tail" then
				-- Short hairs of the coat's colour above, and a long dark brush.
				return colour:Lerp(DARK, soft(0.98, 0.84, p.Y))
			elseif part == "ManeRoot" then
				-- Dun hairs lie outside at the foot of the mane.
				return c(0.085, 0.045, 0.022)
			elseif part == "ManeLock" or part == "Mane" then
				return c(0.018, 0.014, 0.012)
			elseif part == "Ear" then
				return colour:Lerp(DARK, math.max(soft(1.555, 1.60, p.Y), soft(0.2, -0.5, out.Z) * 0.35))
			end
			local trunk = soft(-0.80, -0.55, p.Z)
			-- The belly, and the hollow between the forelegs.
			colour = colour:Lerp(pale, soft(-0.35, -0.85, out.Y) * soft(-1.0, -0.7, p.Z) * 0.8)
			-- Muscles: a groove behind the shoulder, one before the haunch.
			local groove = math.exp(-((p.Z + 0.22 - (p.Y - 0.9) * 0.3) / 0.05) ^ 2) + 0.8 * math.exp(-((p.Z - 0.27 + (p.Y - 0.9) * 0.25) / 0.05) ^ 2)
			local shade = 1 - 0.22 * groove * trunk * soft(0.72, 0.85, p.Y) * soft(1.24, 1.10, p.Y)
			colour = c(colour.R * shade, colour.G * shade, colour.B * shade)
			-- The line along the back.
			colour = colour:Lerp(c(0.05, 0.03, 0.018), soft(0.034, 0.012, math.abs(p.X)) * soft(0.4, 0.8, out.Y) * trunk * 0.9)
			-- The head: redder, a white muzzle with dark nostrils, a pale ring at the eye.
			local head = soft(-0.95, -1.08, p.Z)
			colour = colour:Lerp(Hair.Worn(c(0.190, 0.085, 0.032), p, 0.1, 0.2), head * 0.7)
			colour = colour:Lerp(pale, soft(0.05, 0.03, (p - Vector3.new(math.sign(p.X) * 0.075, 1.338, -1.125)).Magnitude) * 0.5)
			colour = colour:Lerp(c(0.62, 0.55, 0.45), soft(-1.225, -1.285, p.Z + (p.Y - 1.10) * 0.3) * 0.9)
			return colour:Lerp(c(0.09, 0.075, 0.065), soft(-1.325, -1.348, p.Z) * 0.8)
		end,
	},
	Build = function(body: any, level: number, _variant: number)
		body.Spine({ Rows = SPINE, Head = 5, Neck = 8, Pivot = { 0.94, -0.46 } })
		body.Legs({ Front = true, Knee = 5, Ankle = 7, Rows = {
			{ 1.130, -0.400, 0.070, 0.130, 0.130, 0.070 },
			{ 0.930, -0.445, 0.082, 0.160, 0.165, 0.112 },
			{ 0.720, -0.475, 0.072, 0.104, 0.112, 0.130 },
			{ 0.550, -0.500, 0.050, 0.060, 0.062, 0.140 },
			{ 0.425, -0.518, 0.046, 0.054, 0.048, 0.134 },
			{ 0.300, -0.500, 0.031, 0.034, 0.042, 0.130 },
			{ 0.135, -0.505, 0.037, 0.038, 0.048, 0.128 },
			{ 0.065, -0.536, 0.037, 0.044, 0.044, 0.128 },
			{ 0.000, -0.556, 0.052, 0.064, 0.056, 0.128 },
		} })
		body.Legs({ Front = false, Knee = 5, Ankle = 7, Rows = {
			{ 1.090, 0.420, 0.090, 0.150, 0.140, 0.095 },
			{ 0.900, 0.420, 0.100, 0.225, 0.215, 0.140 },
			{ 0.740, 0.430, 0.098, 0.172, 0.172, 0.142 },
			{ 0.600, 0.495, 0.060, 0.084, 0.080, 0.142 },
			{ 0.485, 0.578, 0.045, 0.052, 0.058, 0.136 },
			{ 0.330, 0.560, 0.033, 0.038, 0.046, 0.132 },
			{ 0.135, 0.540, 0.037, 0.038, 0.048, 0.130 },
			{ 0.065, 0.508, 0.037, 0.044, 0.044, 0.130 },
			{ 0.000, 0.488, 0.052, 0.064, 0.056, 0.130 },
		} })
		body.Tail({ Rows = {
			{ 0.690, 1.090, 0.032, 0.028, 0.028 },
			{ 0.775, 0.970, 0.030, 0.026, 0.026 },
			{ 0.800, 0.780, 0.044, 0.044, 0.044 },
			{ 0.812, 0.560, 0.050, 0.052, 0.052 },
			{ 0.822, 0.300, 0.010, 0.010, 0.010 },
		} })
		-- The sheet ends below the tips of the locks, so that these make the edge.
		local sheet: { Hair.Row } = {}
		for index, row in MANE do
			local much = if level < 3 then 0.72 else 1
			sheet[index] = { row[1], row[2], row[2] + (row[3] - row[2]) * much, row[1] + (row[4] - row[1]) * much }
		end
		body.Blade({ Part = "Mane", Thick = 0.024, Rows = sheet })
		if level < 3 then
			Hair.Crest(body, MANE, { 80, 30, 0 }, 0.030, 0.026)
		end
		body.Ears({ Foot = Vector3.new(0.050, 1.450, -0.995), Tip = Vector3.new(0.088, 1.610, -1.010), Wide = 0.036 })
		body.Eyes({ At = Vector3.new(0.080, 1.342, -1.125), Radius = 0.019 })
		if level == 1 then
			body.Ball({ At = Vector3.new(0.038, 1.075, -1.336), Radius = Vector3.new(0.010, 0.016, 0.012), Pair = true, Skin = 1, Part = "Horn" })
		end
	end,
}

return Horse
