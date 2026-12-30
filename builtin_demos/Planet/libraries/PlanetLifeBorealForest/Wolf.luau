--!strict
-- The grey wolf: long thin legs under a deep narrow chest, a broad head carried no higher than the back, a thick ruff and
-- a tail that hangs. Packs of four to seven, most of them grey, some black and some nearly white.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tools = require(script.Parent.Tools)

local c, soft = Color3.new, Tools.Soft

-- For the grey, the black and the pale one: guard hairs of the back, flank, legs and face, belly and cheeks.
local BACK = { c(0.066, 0.061, 0.057), c(0.016, 0.015, 0.015), c(0.30, 0.255, 0.20) }
local FLANK = { c(0.250, 0.225, 0.190), c(0.045, 0.040, 0.037), c(0.47, 0.42, 0.345) }
local LEGS = { c(0.300, 0.230, 0.155), c(0.050, 0.043, 0.038), c(0.50, 0.44, 0.35) }
local PALE = { c(0.46, 0.415, 0.345), c(0.125, 0.110, 0.095), c(0.62, 0.58, 0.51) }

local Wolf: Kinds.Species = {
	Name = "Boreal Wolf",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 14,
	Count = { 4, 7 },
	Spread = 9,
	Roam = 160,
	Length = 1.28,
	Size = { 0.95, 1.12 },
	Speed = { 1.25, 3.2, 13 },
	Stride = { 0.92, 1.7, 3.4 },
	Lift = 0.07,
	Feed = { 0.95, -0.35, 0.28 },
	Lie = 0.25,
	Stay = 45,
	Feeding = 0.3,
	Lying = 0.3,
	Shy = 24,
	Reach = 280,
	Slope = 32,
	Wade = 0.3,
	Variants = { { Share = 0.62 }, { Share = 0.2 }, { Share = 0.18, Size = 0.94 } },
	Coat = {
		Roughness = 0.9,
		Shag = 1.7,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local back, flank, legs, pale = BACK[variant], FLANK[variant], LEGS[variant], PALE[variant]
			local black = c(0.012, 0.010, 0.010)
			if part == "Eye" then
				return c(0.16, 0.085, 0.015)
			elseif part == "Ear" then
				return back:Lerp(pale, soft(0.2, -0.5, out.Z) * 0.6)
			elseif part == "Tail" then
				local colour = flank:Lerp(back, soft(-0.4, 0.6, out.Z) * 0.8)
				colour = Tools.Locks(colour, p, 0.07, 0.5)
				return colour:Lerp(black, soft(0.36, 0.27, p.Y) * 0.85)
			end
			-- A dark saddle that ends in a ragged edge, buff flanks, a pale belly.
			local ragged = 0.25 * math.noise(p.Z * 7, p.Y * 9, p.X * 5)
			local function trunk(): Color3
				local colour = flank:Lerp(back, soft(-0.05, 0.5, out.Y + ragged) * 0.92)
				colour = colour:Lerp(pale, soft(-0.35, -0.85, out.Y + ragged) * 0.8)
				return Tools.Locks(colour, p, 0.10, 0.5)
			end
			if part == "Leg" then
				local colour = trunk():Lerp(legs, soft(0.50, 0.38, p.Y))
				colour = colour:Lerp(pale, soft(0.1, -0.7, out.X * math.sign(p.X)) * 0.6)
				-- A dark line down the front of the forearm.
				colour = colour:Lerp(back, soft(-0.6, -0.95, out.Z) * soft(0.1, 0.0, p.Z) * soft(0.10, 0.16, p.Y) * 0.55)
				return colour:Lerp(black, soft(0.012, 0.004, p.Y) * 0.8)
			end
			local colour = trunk()
			if part == "Lock" then
				return colour:Lerp(if math.noise(p.X * 47, p.Y * 47, p.Z * 47) > 0 then pale else back, 0.22)
			end
			if p.Z < -0.38 then
				local x = math.abs(p.X)
				-- White cheeks, lips and throat; a grey crown and bridge of the nose; a black nose.
				colour = colour:Lerp(flank:Lerp(back, 0.35), soft(-0.42, -0.50, p.Z) * soft(0.0, 0.6, out.Y) * 0.85)
				colour = colour:Lerp(pale, soft(0.15, -0.35, out.Y) * 0.85)
				colour = colour:Lerp(back, soft(0.060, 0.022, (Vector3.new(x, p.Y, p.Z) - Vector3.new(0.056, 0.826, -0.540)).Magnitude) * 0.8)
				colour = colour:Lerp(pale, soft(0.026, 0.012, (Vector3.new(x, p.Y, p.Z) - Vector3.new(0.036, 0.866, -0.530)).Magnitude) * 0.7)
				colour = colour:Lerp(black, soft(-0.698, -0.708, p.Z) * soft(-0.75, -0.3, out.Y))
			end
			return colour
		end,
	},
	Build = function(body: any, level: number)
		local rows = {
			{ -0.722, 0.744, 0.013, 0.012, 0.012 },
			{ -0.704, 0.744, 0.028, 0.026, 0.030 },
			{ -0.640, 0.756, 0.037, 0.034, 0.047 },
			{ -0.572, 0.776, 0.050, 0.046, 0.062 },
			{ -0.525, 0.802, 0.076, 0.064, 0.074 },
			{ -0.455, 0.808, 0.118, 0.074, 0.118 },
			{ -0.385, 0.780, 0.146, 0.106, 0.165 },
			{ -0.300, 0.725, 0.152, 0.140, 0.200 },
			{ -0.180, 0.665, 0.140, 0.172, 0.222 },
			{ -0.030, 0.640, 0.126, 0.172, 0.210 },
			{ 0.140, 0.640, 0.120, 0.158, 0.172 },
			{ 0.300, 0.655, 0.106, 0.140, 0.125 },
			{ 0.430, 0.650, 0.100, 0.130, 0.122 },
			{ 0.530, 0.620, 0.068, 0.095, 0.100 },
			{ 0.575, 0.600, 0.018, 0.030, 0.035 },
		}
		body.Spine({
			Rows = rows,
			Head = 6,
			Neck = 9,
			Pivot = { 0.62, -0.20 },
		})
		body.Legs({
			Front = true,
			Knee = 4,
			Ankle = 6,
			Rows = {
				{ 0.640, -0.190, 0.030, 0.090, 0.085, 0.062 },
				{ 0.510, -0.195, 0.040, 0.066, 0.070, 0.078 },
				{ 0.390, -0.205, 0.026, 0.034, 0.038, 0.076 },
				{ 0.210, -0.222, 0.021, 0.024, 0.023, 0.072 },
				{ 0.130, -0.218, 0.020, 0.022, 0.024, 0.071 },
				{ 0.055, -0.222, 0.021, 0.022, 0.025, 0.071 },
				{ 0.030, -0.236, 0.034, 0.046, 0.032, 0.072 },
				{ 0.000, -0.238, 0.034, 0.056, 0.026, 0.072 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 5,
			Ankle = 7,
			Rows = {
				{ 0.680, 0.420, 0.030, 0.100, 0.085, 0.055 },
				{ 0.560, 0.385, 0.052, 0.105, 0.095, 0.066 },
				{ 0.430, 0.375, 0.038, 0.060, 0.064, 0.075 },
				{ 0.320, 0.425, 0.024, 0.032, 0.030, 0.076 },
				{ 0.240, 0.470, 0.020, 0.023, 0.025, 0.074 },
				{ 0.150, 0.462, 0.020, 0.023, 0.025, 0.073 },
				{ 0.055, 0.448, 0.020, 0.022, 0.026, 0.073 },
				{ 0.030, 0.434, 0.032, 0.044, 0.032, 0.073 },
				{ 0.000, 0.432, 0.032, 0.054, 0.026, 0.073 },
			},
		})
		body.Tail({ Sway = 0.5, Lift = 1.3, Rows = {
			{ 0.525, 0.690, 0.030, 0.030, 0.030 },
			{ 0.605, 0.610, 0.044, 0.044, 0.044 },
			{ 0.650, 0.480, 0.056, 0.058, 0.058 },
			{ 0.665, 0.350, 0.048, 0.050, 0.050 },
			{ 0.670, 0.255, 0.006, 0.006, 0.006 },
		} })
		if level == 1 then
			Tools.Fur(body, rows, -0.47, 0.47, 300, 0.088)
		end
		body.Ears({ Foot = Vector3.new(0.060, 0.858, -0.462), Tip = Vector3.new(0.084, 0.965, -0.472), Wide = 0.042 })
		body.Eyes({ At = Vector3.new(0.050, 0.822, -0.548), Radius = 0.0125 })
	end,
}

return Wolf
