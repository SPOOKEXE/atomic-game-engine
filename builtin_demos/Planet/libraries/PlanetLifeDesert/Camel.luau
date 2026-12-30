--!strict
-- A dromedary: long legs with broad pads, a neck that hangs in a bow before it rises, and one hump of dark wool. Small
-- herds of cows and their calves with one dark bull.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tone = require(script.Parent.Tone)

local c, soft = Color3.new, Tone.Soft

-- The legs of a calf are as long as those of its size, and thinner and closer together, as its trunk is.
local function slim(rows: { { number } }): { { number } }
	local own: { { number } } = {}
	for index, row in rows do
		own[index] = { row[1], row[2], row[3] * 0.82, row[4] * 0.86, row[5] * 0.86, row[6] * 0.82 }
	end
	return own
end

local BULL, CALF = 1, 3
local Young = Tone.Young(-0.62, 1.49, 0.8, 0.94)

local Camel: Kinds.Species = {
	Name = "Desert Camel",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 3,
	Count = { 5, 10 },
	Spread = 24,
	Roam = 150,
	Length = 2.6,
	Size = { 0.95, 1.06 },
	Speed = { 1.25, 3.4, 11 },
	Stride = { 2.05, 3.2, 5.6 },
	Lift = 0.13,
	Feed = { 1.56, -0.6 },
	Lie = 0.88,
	Stay = 70,
	Feeding = 0.5,
	Lying = 0.2,
	Shy = 16,
	Reach = 520,
	Slope = 24,
	Variants = { { Share = 0.14, Size = 1.06 }, { Share = 0.62 }, { Share = 0.24, Size = 0.62 } },
	Coat = {
		Roughness = 0.94,
		Shag = 2.6,
		Paint = function(at: Vector3, out: Vector3, part: string, variant: number): Color3
			local p = if variant == CALF then Young.Grown(at) else at
			if part == "Eye" then
				return c(0.012, 0.008, 0.005)
			end
			local coat = if variant == BULL then c(0.16, 0.085, 0.042) elseif variant == CALF then c(0.47, 0.345, 0.215) else c(0.43, 0.275, 0.145)
			local wool = if variant == BULL then c(0.04, 0.022, 0.012) elseif variant == CALF then c(0.32, 0.21, 0.12) else c(0.125, 0.064, 0.03)
			local pale = coat:Lerp(c(0.6, 0.48, 0.34), 0.6)
			local colour = coat
			if part == "Leg" then
				colour = coat:Lerp(pale, soft(1.15, 0.75, p.Y) * 0.7)
				-- Bare dark skin on the knees and over the pads.
				local front = soft(0, -0.1, p.Z)
				colour = colour:Lerp(wool, soft(0.09, 0.03, math.abs(p.Y - 0.61)) * soft(0.1, -0.6, out.Z) * front * 0.7)
				colour = colour:Lerp(c(0.1, 0.07, 0.05), soft(0.05, 0.02, p.Y) * 0.85)
				colour = colour:Lerp(c(0.06, 0.035, 0.02), soft(0.3, -0.6, out.X * math.sign(p.X)) * soft(0.75, 1.1, p.Y) * 0.35)
				return Tone.Uneven(colour, p, 0.22, 0.16)
			elseif part == "Tail" then
				return coat:Lerp(wool, soft(1.25, 1.05, p.Y))
			elseif part == "Ear" then
				return coat:Lerp(wool, 0.35)
			end
			local trunk = soft(-0.75, -0.45, p.Z)
			-- Light along the belly, dark wool on the hump, the shoulders and down the throat.
			colour = colour:Lerp(pale, soft(-0.2, -0.85, out.Y) * trunk * 0.8)
			colour = colour:Lerp(wool, soft(1.68, 1.96, p.Y + 0.05 * math.noise(p.X * 6, p.Y * 6, p.Z * 6)) * trunk)
			colour = colour:Lerp(wool, soft(0.35, 0.1, math.abs(p.Z + 0.42)) * soft(1.5, 1.72, p.Y) * 0.55)
			if p.Z < -0.6 then
				local below = soft(0.05, -0.75, out.Y) * soft(-1.5, -1.35, p.Z)
				local neck = soft(0.2, -0.7, out.Z) * soft(2.05, 1.9, p.Y)
				colour = colour:Lerp(wool, math.max(below, neck) * 0.6)
				-- A crest of wool on the crown, a pale face, dark round the eye, and the slits of nose and mouth.
				colour = colour:Lerp(wool, soft(0.14, 0.05, (p - Vector3.new(0, 2.22, -1.36)).Magnitude) * 0.8)
				colour = colour:Lerp(pale, soft(-1.55, -1.7, p.Z) * 0.75)
				local side = Vector3.new(math.abs(p.X), p.Y, p.Z)
				colour = colour:Lerp(wool, soft(0.055, 0.03, (side - Vector3.new(0.078, 2.158, -1.505)).Magnitude) * 0.75)
				colour = colour:Lerp(c(0.03, 0.02, 0.015), soft(0.03, 0.016, (side - Vector3.new(0.045, 2.06, -1.80)).Magnitude))
				colour = colour:Lerp(c(0.05, 0.03, 0.022), soft(0.014, 0.006, math.abs(p.Y - 1.995 - (p.Z + 1.8) * 0.12)) * soft(-1.66, -1.72, p.Z) * 0.8)
			end
			return Tone.Uneven(colour, p, 0.3, 0.2)
		end,
	},
	Build = function(body: any, level: number, variant: number)
		local hump = if variant == BULL then 1.08 elseif variant == CALF then 0.72 else 1
		local calf = variant == CALF
		local rows = {
			{ -1.865, 2.005, 0.044, 0.038, 0.046 },
			{ -1.815, 2.022, 0.066, 0.056, 0.080 },
			{ -1.690, 2.072, 0.060, 0.054, 0.086 },
			{ -1.510, 2.135, 0.082, 0.076, 0.105 },
			{ -1.375, 2.140, 0.076, 0.076, 0.105 },
			{ -1.270, 2.020, 0.070, 0.088, 0.098 },
			{ -1.180, 1.830, 0.074, 0.098, 0.112 },
			{ -1.050, 1.640, 0.084, 0.115, 0.145 },
			{ -0.850, 1.530, 0.112, 0.150, 0.205 },
			{ -0.620, 1.490, 0.175, 0.235, 0.310 },
			{ -0.420, 1.480, 0.232, 0.340, 0.450 },
			{ -0.200, 1.490, 0.262, 0.330 + 0.065 * hump, 0.420 },
			{ 0.000, 1.500, 0.280, 0.320 + 0.260 * hump, 0.400 },
			{ 0.150, 1.505, 0.282, 0.310 + 0.345 * hump, 0.365 },
			{ 0.310, 1.515, 0.270, 0.290 + 0.250 * hump, 0.305 },
			{ 0.480, 1.530, 0.235, 0.265 + 0.055 * hump, 0.235 },
			{ 0.700, 1.510, 0.200, 0.235, 0.210 },
			{ 0.860, 1.450, 0.125, 0.160, 0.170 },
			{ 0.930, 1.410, 0.040, 0.060, 0.070 },
		}
		body.Spine({
			Rows = if calf then Young.Rows(rows) else rows,
			Head = 5,
			Neck = 10,
			Pivot = if calf then { 1.27, -0.56 } else { 1.36, -0.52 },
		})
		local fore = {
			{ 1.500, -0.290, 0.080, 0.190, 0.170, 0.160 },
			{ 1.280, -0.370, 0.076, 0.160, 0.170, 0.148 },
			{ 1.050, -0.430, 0.056, 0.084, 0.094, 0.152 },
			{ 0.800, -0.475, 0.044, 0.050, 0.048, 0.158 },
			{ 0.610, -0.495, 0.053, 0.060, 0.048, 0.152 },
			{ 0.410, -0.480, 0.032, 0.036, 0.036, 0.150 },
			{ 0.165, -0.475, 0.036, 0.038, 0.044, 0.148 },
			{ 0.065, -0.500, 0.056, 0.065, 0.055, 0.148 },
			{ 0.000, -0.525, 0.088, 0.110, 0.090, 0.148 },
		}
		body.Legs({
			Front = true,
			Knee = 5,
			Ankle = 7,
			Rows = if calf then slim(fore) else fore,
		})
		local hind = {
			{ 1.500, 0.560, 0.090, 0.230, 0.210, 0.126 },
			{ 1.290, 0.520, 0.088, 0.185, 0.180, 0.134 },
			{ 1.080, 0.515, 0.066, 0.112, 0.110, 0.146 },
			{ 0.890, 0.590, 0.042, 0.056, 0.054, 0.155 },
			{ 0.740, 0.665, 0.045, 0.048, 0.056, 0.150 },
			{ 0.480, 0.635, 0.031, 0.034, 0.036, 0.148 },
			{ 0.170, 0.605, 0.035, 0.036, 0.044, 0.146 },
			{ 0.065, 0.580, 0.053, 0.062, 0.054, 0.146 },
			{ 0.000, 0.555, 0.082, 0.105, 0.085, 0.146 },
		}
		body.Legs({
			Front = false,
			Knee = 5,
			Ankle = 7,
			Rows = if calf then slim(hind) else hind,
		})
		body.Tail({ Sway = 0.7, Lift = 0.6, Rows = {
			{ 0.880, 1.530, 0.040, 0.035, 0.035 },
			{ 0.965, 1.400, 0.026, 0.024, 0.024 },
			{ 0.985, 1.180, 0.018, 0.018, 0.018 },
			{ 0.990, 1.040, 0.034, 0.030, 0.030 },
			{ 0.995, 0.880, 0.005, 0.005, 0.005 },
		} })
		local foot, tip, eye = Vector3.new(0.056, 2.190, -1.360), Vector3.new(0.108, 2.292, -1.335), Vector3.new(0.070, 2.162, -1.512)
		if calf then
			foot, tip, eye = Young.Place(foot), Young.Place(tip), Young.Place(eye)
		end
		body.Ears({ Foot = foot, Tip = tip, Wide = 0.032 })
		body.Eyes({ At = eye, Radius = 0.022 })
	end,
}

return Camel
