--!strict
-- The arctic fox: short in leg, muzzle and ear, with a brush nearly as long as its body. One still wears the white of
-- the winter, the other is brown with pale flanks.

local Fur = require(script.Parent.Parent.PlanetLife.Fur)
local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)

local c, soft = Color3.new, Fur.Soft

local Fox: Kinds.Species = {
	Name = "Tundra Arctic Fox",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 50,
	Count = { 1, 2 },
	Spread = 8,
	Roam = 70,
	Length = 0.58,
	Size = { 1.25, 1.45 },
	Speed = { 0.8, 2.6, 9 },
	Stride = { 0.44, 0.86, 1.75 },
	Lift = 0.035,
	Feed = { 0.95, -0.2, 0.1 },
	Lie = 0.11,
	Stay = 28,
	Feeding = 0.35,
	Lying = 0.18,
	Shy = 11,
	Reach = 130,
	Slope = 32,
	Variants = { { Share = 0.6 }, { Share = 0.4, Size = 0.95 } },
	Coat = {
		Roughness = 0.93,
		Shag = 1.8,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Eye" then
				return c(0.016, 0.009, 0.005)
			end
			local winter = variant == 1
			local white, black = c(0.64, 0.625, 0.585), c(0.020, 0.017, 0.016)
			local back = if winter then white else c(0.105, 0.074, 0.054)
			local pale = if winter then white else c(0.40, 0.335, 0.250)
			if part == "Ear" then
				return (if winter then white else back):Lerp(c(0.25, 0.20, 0.17), soft(0, -0.6, out.Z) * 0.7)
			end
			local colour = Fur.Worn(back, p, 0.07, if winter then 0.10 else 0.35)
			if part == "Leg" then
				if not winter then
					-- Flank and shoulder are of one coat.
					colour = colour:Lerp(pale, soft(0.250, 0.215, p.Y) * soft(0.125, 0.175, p.Y) * 0.75)
				end
				return if winter then colour else colour:Lerp(pale, soft(0.0, -0.7, out.X * math.sign(p.X)) * 0.6):Lerp(black, soft(0.06, 0.0, p.Y) * 0.3)
			elseif part == "Tail" then
				return if winter then Fur.Worn(white, p, 0.05, 0.12) else colour:Lerp(pale, soft(0.1, -0.6, out.Y))
			end
			-- The pale lower half of the summer coat has a clear edge along the flank and over the cheek.
			local ragged = 0.03 * math.noise(p.X * 24, p.Y * 24, p.Z * 20)
			if not winter then
				colour = colour:Lerp(pale, soft(0.250, 0.215, p.Y + ragged) * soft(-0.185, -0.150, p.Z))
				colour = colour:Lerp(pale, soft(-0.2, -0.6, out.Y) * soft(-0.16, -0.21, p.Z))
			else
				-- Bluish in the shade of the belly.
				colour = colour:Lerp(c(0.42, 0.43, 0.45), soft(-0.3, -0.9, out.Y) * 0.6)
			end
			if part == "Lock" then
				return colour:Lerp(if winter then white else pale, 0.18)
			elseif part == "Root" then
				return Color3.new(colour.R * 0.78, colour.G * 0.78, colour.B * 0.80)
			end
			if p.Z < -0.23 then
				-- A black nose, dark lids and the line of the mouth.
				local eye = (Vector3.new(math.abs(p.X), p.Y, p.Z) - Vector3.new(0.0355, 0.300, -0.2565)).Magnitude
				colour = colour:Lerp(black, soft(0.0135, 0.0080, eye) * 0.9)
				colour = colour:Lerp(black, soft(-0.313, -0.320, p.Z))
			end
			return colour
		end,
	},
	Build = function(body: any, level: number)
		local rows = {
			{ -0.328, 0.258, 0.008, 0.008, 0.008 },
			{ -0.318, 0.260, 0.014, 0.012, 0.014 },
			{ -0.284, 0.268, 0.020, 0.017, 0.021 },
			{ -0.254, 0.282, 0.042, 0.039, 0.037 },
			{ -0.218, 0.290, 0.057, 0.047, 0.054 },
			{ -0.180, 0.282, 0.060, 0.050, 0.064 },
			{ -0.128, 0.260, 0.066, 0.064, 0.080 },
			{ -0.070, 0.240, 0.074, 0.078, 0.094 },
			{ 0.020, 0.230, 0.080, 0.078, 0.094 },
			{ 0.110, 0.230, 0.078, 0.078, 0.086 },
			{ 0.190, 0.228, 0.072, 0.075, 0.078 },
			{ 0.235, 0.224, 0.044, 0.052, 0.050 },
			{ 0.255, 0.220, 0.011, 0.013, 0.013 },
		}
		body.Spine({ Rows = rows, Head = 6, Neck = 8 })
		body.Legs({
			Front = true,
			Knee = 4,
			Ankle = 5,
			Rows = {
				{ 0.255, -0.058, 0.020, 0.034, 0.034, 0.030 },
				{ 0.195, -0.072, 0.024, 0.033, 0.033, 0.047 },
				{ 0.150, -0.080, 0.020, 0.024, 0.024, 0.047 },
				{ 0.100, -0.086, 0.0155, 0.017, 0.016, 0.043 },
				{ 0.040, -0.078, 0.0135, 0.0145, 0.0145, 0.041 },
				{ 0.018, -0.086, 0.017, 0.021, 0.016, 0.041 },
				{ 0.000, -0.092, 0.018, 0.026, 0.016, 0.041 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 4,
			Ankle = 5,
			Rows = {
				{ 0.250, 0.170, 0.026, 0.046, 0.044, 0.030 },
				{ 0.190, 0.155, 0.030, 0.048, 0.046, 0.047 },
				{ 0.145, 0.160, 0.024, 0.033, 0.031, 0.049 },
				{ 0.095, 0.196, 0.0155, 0.019, 0.019, 0.046 },
				{ 0.040, 0.182, 0.0140, 0.015, 0.015, 0.043 },
				{ 0.018, 0.172, 0.017, 0.021, 0.016, 0.043 },
				{ 0.000, 0.166, 0.018, 0.026, 0.016, 0.043 },
			},
		})
		body.Tail({ Sway = 0.6, Rows = {
			{ 0.225, 0.245, 0.018, 0.018, 0.018 },
			{ 0.285, 0.224, 0.034, 0.034, 0.036 },
			{ 0.355, 0.182, 0.047, 0.046, 0.050 },
			{ 0.425, 0.135, 0.046, 0.044, 0.048 },
			{ 0.480, 0.105, 0.028, 0.027, 0.028 },
			{ 0.505, 0.094, 0.005, 0.005, 0.005 },
		} })
		if level == 1 then
			Fur.Hang(body, rows, { Many = { 330, 0, 0 }, From = -0.17, To = 0.225, Low = -0.62, High = 0.95, Long = 0.046, Wide = 0.014, Lift = 0.004, Back = 1.5 })
			-- The ruff behind the cheek.
			Fur.Hang(body, rows, { Many = { 70, 0, 0 }, From = -0.212, To = -0.150, Low = -0.85, High = 0.45, Long = 0.050, Wide = 0.016, Lift = 0.012, Back = 1.1 })
		end
		body.Ears({ Foot = Vector3.new(0.034, 0.318, -0.202), Tip = Vector3.new(0.051, 0.380, -0.194), Wide = 0.024, Thick = 0.009 })
		body.Eyes({ At = Vector3.new(0.0345, 0.299, -0.2565), Radius = 0.0068 })
	end,
}

return Fox
