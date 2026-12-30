--!strict
-- A jaguar: a low, deep-chested cat with a broad head and a coat of rosettes. Always alone, and rare.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local soft = require(script.Parent.Tones).Soft

local c = Color3.new

local Jaguar: Kinds.Species = {
	Name = "Rain Forest Jaguar",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 4,
	Count = { 1, 1 },
	Spread = 3,
	Roam = 160,
	Length = 1.45,
	Size = { 1.05, 1.18 },
	Speed = { 1.0, 2.8, 12 },
	Stride = { 0.98, 1.6, 3.6 },
	Lift = 0.07,
	-- It drinks and noses about, and looks up for longer.
	Feed = { 0.95, -0.70, 0.22 },
	Lie = 0.27,
	Stay = 45,
	Feeding = 0.18,
	Lying = 0.35,
	Shy = 14,
	Reach = 170,
	Slope = 32,
	Wade = 0.4,
	Coat = {
		Roughness = 0.82,
		Shag = 0.7,
		Pattern = "Rosettes",
		PatternSize = 0.078,
		PatternColour = c(0.018, 0.012, 0.009),
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			if part == "Eye" then
				return c(0.16, 0.11, 0.012)
			end
			local gold, white = c(0.36, 0.175, 0.055), c(0.56, 0.49, 0.37)
			if part == "Ear" then
				return c(0.015, 0.012, 0.010):Lerp(white, soft(0, -0.5, out.Z) * 0.35)
			elseif part == "Tail" then
				-- Ringed and black at its end.
				local ring = soft(0.2, 0.6, math.sin(p.Z * 62)) * soft(0.80, 0.90, p.Z)
				return gold:Lerp(white, soft(0, -0.8, out.Y) * 0.6):Lerp(c(0.015, 0.012, 0.010), math.max(ring, soft(1.10, 1.14, p.Z)) * 0.95)
			elseif part == "Leg" then
				local inside = soft(0.0, -0.7, out.X * math.sign(p.X))
				return gold:Lerp(white, math.max(inside * 0.8, soft(0.22, 0.05, p.Y) * 0.45))
			end
			local colour = gold:Lerp(c(0.25, 0.108, 0.030), soft(0.55, 1, out.Y))
			colour = colour:Lerp(white, soft(-0.25, -0.72, out.Y))
			-- White round the mouth and over the eyes, and a dark nose.
			colour = colour:Lerp(white, soft(-0.725, -0.76, p.Z) * soft(0.600, 0.575, p.Y) * 0.9)
			local eye = (Vector3.new(math.abs(p.X), p.Y, p.Z) - Vector3.new(0.063, 0.662, -0.712)).Magnitude
			colour = colour:Lerp(c(0.03, 0.018, 0.012), soft(0.045, 0.020, eye) * 0.9)
			return colour:Lerp(c(0.05, 0.022, 0.018), soft(-0.790, -0.800, p.Z) * soft(0.575, 0.585, p.Y))
		end,
		Marks = function(p: Vector3, out: Vector3, part: string): number
			if part == "Body" then
				return if p.Z < -0.70 then 0.35 else 1 - 0.35 * soft(-0.6, -0.9, out.Y)
			end
			return if part == "Leg" then 1 elseif part == "Tail" then soft(0.95, 0.8, p.Z) else 0
		end,
	},
	Build = function(body: any, level: number)
		body.Spine({
			Rows = {
				{ -0.806, 0.579, 0.024, 0.018, 0.026 },
				{ -0.792, 0.582, 0.047, 0.034, 0.050 },
				{ -0.750, 0.595, 0.062, 0.050, 0.068 },
				{ -0.700, 0.623, 0.082, 0.076, 0.092 },
				{ -0.635, 0.641, 0.100, 0.092, 0.106 },
				{ -0.555, 0.631, 0.098, 0.090, 0.112 },
				{ -0.460, 0.595, 0.102, 0.100, 0.128 },
				{ -0.345, 0.545, 0.122, 0.122, 0.168 },
				{ -0.210, 0.510, 0.142, 0.146, 0.202 },
				{ 0.000, 0.495, 0.146, 0.128, 0.194 },
				{ 0.220, 0.497, 0.132, 0.126, 0.170 },
				{ 0.420, 0.505, 0.126, 0.132, 0.154 },
				{ 0.550, 0.485, 0.094, 0.114, 0.118 },
				{ 0.625, 0.457, 0.030, 0.045, 0.045 },
			},
			Head = 6,
			Neck = 9,
			Pivot = { 0.495, -0.26 },
		})
		body.Legs({
			Front = true,
			Knee = 4,
			Ankle = 7,
			Rows = {
				{ 0.598, -0.325, 0.035, 0.093, 0.093, 0.066 },
				{ 0.515, -0.315, 0.062, 0.119, 0.115, 0.084 },
				{ 0.428, -0.290, 0.072, 0.100, 0.100, 0.098 },
				{ 0.354, -0.272, 0.056, 0.070, 0.070, 0.098 },
				{ 0.239, -0.295, 0.045, 0.052, 0.050, 0.095 },
				{ 0.129, -0.320, 0.039, 0.042, 0.044, 0.093 },
				{ 0.078, -0.328, 0.042, 0.044, 0.044, 0.092 },
				{ 0.032, -0.352, 0.056, 0.065, 0.051, 0.092 },
				{ 0.000, -0.366, 0.058, 0.081, 0.053, 0.092 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 6,
			Ankle = 8,
			Rows = {
				{ 0.589, 0.455, 0.037, 0.113, 0.107, 0.062 },
				{ 0.501, 0.440, 0.072, 0.144, 0.134, 0.072 },
				{ 0.396, 0.400, 0.079, 0.121, 0.121, 0.090 },
				{ 0.304, 0.402, 0.056, 0.074, 0.072, 0.095 },
				{ 0.230, 0.462, 0.039, 0.048, 0.048, 0.092 },
				{ 0.182, 0.500, 0.035, 0.039, 0.043, 0.090 },
				{ 0.110, 0.482, 0.032, 0.035, 0.037, 0.090 },
				{ 0.064, 0.468, 0.035, 0.037, 0.039, 0.090 },
				{ 0.028, 0.440, 0.051, 0.063, 0.046, 0.090 },
				{ 0.000, 0.425, 0.056, 0.077, 0.051, 0.090 },
			},
		})
		body.Tail({ Sway = 0.8, Lift = 0.6, Rows = {
			{ 0.590, 0.510, 0.036, 0.036, 0.036 },
			{ 0.690, 0.430, 0.031, 0.031, 0.031 },
			{ 0.780, 0.295, 0.029, 0.029, 0.029 },
			{ 0.900, 0.190, 0.028, 0.028, 0.028 },
			{ 1.040, 0.170, 0.026, 0.026, 0.026 },
			{ 1.150, 0.210, 0.020, 0.020, 0.020 },
			{ 1.175, 0.227, 0.004, 0.004, 0.004 },
		} })
		body.Ears({ Foot = Vector3.new(0.066, 0.707, -0.605), Tip = Vector3.new(0.100, 0.778, -0.595), Wide = 0.040, Thick = 0.016 })
		body.Eyes({ At = Vector3.new(0.066, 0.664, -0.712), Radius = 0.0155 })
	end,
}

return Jaguar
