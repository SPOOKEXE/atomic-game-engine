--!strict
-- The snowshoe hare in autumn: brown still, but the broad hind feet, the legs and the rims of the ears are white for the
-- snow to come. Smaller and rounder than a hare of the fields, with shorter ears.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tools = require(script.Parent.Tools)

local c, soft = Color3.new, Tools.Soft

local Hare: Kinds.Species = {
	Name = "Boreal Hare",
	Rig = "Legs",
	Way = "Herd",
	Hops = true,
	PerKm2 = 240,
	Count = { 1, 3 },
	Spread = 4,
	Roam = 22,
	Length = 0.46,
	Size = { 1.05, 1.25 },
	Speed = { 0.6, 2.4, 10 },
	Stride = { 0.42, 0.85, 1.8 },
	Lift = 0.035,
	Feed = { 0.95, -0.2, 0.1 },
	Lie = 0.055,
	Stay = 55,
	Feeding = 0.7,
	Lying = 0.2,
	Shy = 9,
	Reach = 90,
	Slope = 30,
	Variants = { { Share = 0.7 }, { Share = 0.3 } },
	Coat = {
		Roughness = 0.92,
		Shag = 1.6,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Eye" then
				return c(0.02, 0.011, 0.006)
			end
			local white, black = c(0.56, 0.54, 0.50), c(0.022, 0.017, 0.014)
			local back = c(0.115, 0.074, 0.046)
			-- The second one is further on: white creeps up its flanks in patches.
			local snow = (if variant == 2 then 0.30 else 0.0) + 0.45 * math.noise(p.X * 22, p.Y * 22, p.Z * 16)
			if part == "Ear" then
				local rim = soft(0.37, 0.385, p.Y)
				return back:Lerp(c(0.30, 0.22, 0.16), soft(0, -0.6, out.Z)):Lerp(black, rim * 0.9)
			elseif part == "Tail" then
				return white:Lerp(back, soft(0.3, 0.8, out.Y) * 0.6)
			end
			local colour = back:Lerp(c(0.215, 0.135, 0.078), soft(0.6, -0.1, out.Y))
			colour = Tools.Locks(colour, p, 0.05, 0.6)
			colour = colour:Lerp(white, soft(-0.25, -0.7, out.Y - snow))
			if part == "Lock" then
				return colour:Lerp(if math.noise(p.X * 130, p.Y * 130, p.Z * 130) > 0 then c(0.30, 0.21, 0.13) else black, 0.22)
			elseif part == "Leg" then
				return colour:Lerp(white, soft(0.125, 0.075, p.Y - snow * 0.05))
			end
			if p.Z < -0.16 then
				-- A pale ring round the eye, a pale chin, a dark nose.
				colour = colour:Lerp(white, soft(0.019, 0.012, (Vector3.new(math.abs(p.X), p.Y, p.Z) - Vector3.new(0.034, 0.252, -0.207)).Magnitude) * 0.4)
				colour = colour:Lerp(black, soft(-0.252, -0.259, p.Z) * 0.6)
			end
			return colour
		end,
	},
	Build = function(body: any, level: number)
		local rows = {
			{ -0.262, 0.218, 0.011, 0.011, 0.013 },
			{ -0.242, 0.226, 0.027, 0.025, 0.027 },
			{ -0.200, 0.244, 0.038, 0.037, 0.041 },
			{ -0.155, 0.240, 0.040, 0.038, 0.046 },
			{ -0.120, 0.216, 0.046, 0.046, 0.054 },
			{ -0.070, 0.194, 0.060, 0.060, 0.066 },
			{ -0.005, 0.190, 0.070, 0.074, 0.074 },
			{ 0.070, 0.190, 0.078, 0.086, 0.083 },
			{ 0.140, 0.172, 0.076, 0.084, 0.080 },
			{ 0.190, 0.146, 0.046, 0.054, 0.052 },
			{ 0.208, 0.134, 0.012, 0.014, 0.014 },
		}
		body.Spine({ Head = 5, Neck = 7, Rows = rows })
		if level == 1 then
			Tools.Fur(body, rows, -0.12, 0.17, 150, 0.045)
		end
		body.Legs({
			Front = true,
			Knee = 3,
			Ankle = 4,
			Rows = {
				{ 0.185, -0.078, 0.018, 0.030, 0.030, 0.034 },
				{ 0.130, -0.075, 0.017, 0.020, 0.020, 0.042 },
				{ 0.085, -0.066, 0.012, 0.013, 0.013, 0.041 },
				{ 0.024, -0.080, 0.012, 0.013, 0.013, 0.039 },
				{ 0.014, -0.090, 0.016, 0.020, 0.014, 0.039 },
				{ 0.000, -0.090, 0.015, 0.024, 0.012, 0.039 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 4,
			Ankle = 6,
			Rows = {
				{ 0.185, 0.108, 0.028, 0.054, 0.054, 0.042 },
				{ 0.125, 0.078, 0.032, 0.044, 0.044, 0.056 },
				{ 0.085, 0.074, 0.022, 0.030, 0.030, 0.062 },
				{ 0.052, 0.125, 0.015, 0.018, 0.018, 0.060 },
				{ 0.030, 0.150, 0.015, 0.014, 0.014, 0.058 },
				{ 0.014, 0.115, 0.020, 0.012, 0.014, 0.058 },
				{ 0.012, 0.045, 0.027, 0.012, 0.012, 0.060 },
				{ 0.008, 0.018, 0.012, 0.007, 0.007, 0.060 },
			},
		})
		body.Tail({ Sway = 0.2, Rows = {
			{ 0.180, 0.145, 0.026, 0.026, 0.026 },
			{ 0.214, 0.160, 0.024, 0.024, 0.024 },
			{ 0.234, 0.178, 0.006, 0.006, 0.006 },
		} })
		body.Ears({ Foot = Vector3.new(0.019, 0.272, -0.158), Tip = Vector3.new(0.042, 0.390, -0.118), Wide = 0.023 })
		body.Eyes({ At = Vector3.new(0.035, 0.252, -0.207), Radius = 0.0088 })
	end,
}

return Hare
