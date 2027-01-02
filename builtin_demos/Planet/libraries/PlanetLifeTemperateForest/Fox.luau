--!strict
-- The red fox: light on thin black legs, a sharp face between large ears, a white throat, and a brush as long as half the
-- body and as thick as the belly, with a white end.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Fur = require(script.Parent.Parent.PlanetLife.Fur)
local Tones = require(script.Parent.Tones)

local c, soft, uneven, times, far = Color3.new, Tones.Soft, Tones.Uneven, Tones.Times, Tones.Far

local Fox: Kinds.Species = {
	Name = "Temperate Red Fox",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 45,
	Count = { 1, 2 },
	Spread = 7,
	Roam = 110,
	Length = 0.72,
	-- A little over life size, for the plants on the ground.
	Size = { 1.15, 1.3 },
	Speed = { 0.95, 2.6, 11 },
	Stride = { 0.54, 1.0, 2.1 },
	Lift = 0.045,
	Feed = { 0.95, -0.3, 0.22 },
	Lie = 0.15,
	Stay = 35,
	Feeding = 0.35,
	Lying = 0.15,
	Shy = 13,
	Reach = 170,
	Slope = 32,
	Variants = { { Share = 0.6 }, { Share = 0.4, Size = 0.92 } },
	Coat = {
		Roughness = 0.9,
		Shag = 1.6,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local black, white = c(0.015, 0.012, 0.011), c(0.60, 0.555, 0.48)
			if part == "Eye" then
				return c(0.15, 0.065, 0.010)
			end
			local red = if variant == 1 then c(0.40, 0.135, 0.030) else c(0.38, 0.160, 0.050)
			local deep, pale = c(0.215, 0.062, 0.017), c(0.52, 0.27, 0.105)
			local colour = red:Lerp(deep, uneven(p, 0.07) * 0.45)
			if part == "Lock" then
				colour = colour:Lerp(if uneven(p * 11, 0.21) > 0.5 then pale else deep, 0.4)
			end
			if part == "Leg" then
				-- Black stockings, higher in front.
				local top = if p.Z < 0 then 0.225 else 0.165
				return colour:Lerp(black, soft(top, top - 0.055, p.Y + 0.02 * math.noise(p.X * 50, p.Z * 50)))
			elseif part == "Ear" then
				return colour:Lerp(black, soft(0.505, 0.530, p.Y) * soft(-0.4, 0.2, out.Z)):Lerp(c(0.34, 0.255, 0.185), soft(-0.1, -0.6, out.Z) * 0.6)
			elseif part == "Tail" or part == "TailRoot" or part == "TailLock" then
				-- Smoky hairs over the red, and the white end.
				colour = colour:Lerp(c(0.10, 0.045, 0.024), (0.25 + 0.5 * uneven(p, 0.05)) * soft(0.30, 0.40, p.Z))
				return colour:Lerp(white, soft(0.535, 0.570, p.Z + 0.015 * math.noise(p.X * 60, p.Y * 60)))
			end
			-- Deep red along the back with a grey bloom on the haunch, white from chin to chest, a grey-white belly.
			colour = colour:Lerp(deep, soft(0.65, 1, out.Y) * 0.5)
			colour = colour:Lerp(c(0.32, 0.20, 0.12), soft(0.08, 0.22, p.Z) * soft(0.9, 0.3, out.Y) * 0.4)
			colour = colour:Lerp(white, soft(-0.35, -0.8, out.Y) * (if p.Z > -0.15 then 0.65 else 0.95))
			if p.Z < -0.24 then
				local x = math.abs(p.X)
				-- White cheeks and lips under a line from the nose to below the ear; a dark tear mark; a black nose.
				local line = 0.446 + (-0.44 - p.Z) * -0.09
				colour = colour:Lerp(white, soft(line + 0.004, line - 0.008, p.Y) * 0.95)
				colour = colour:Lerp(times(deep, 0.45), soft(0.024, 0.010, far(p, 0.018, 0.452, -0.392)) * 0.8)
				colour = colour:Lerp(black, soft(0.0165, 0.0105, far(p, 0.0245, 0.4705, -0.362)))
				colour = colour:Lerp(black, soft(-0.440, -0.445, p.Z) * soft(-0.7, -0.2, out.Y) * soft(0.03, 0.02, x))
			end
			return colour
		end,
	},
	Build = function(body: any, level: number)
		local rows = {
			{ -0.452, 0.436, 0.007, 0.007, 0.007 },
			{ -0.443, 0.437, 0.0125, 0.0115, 0.0125 },
			{ -0.405, 0.442, 0.0160, 0.0150, 0.0195 },
			{ -0.374, 0.452, 0.0225, 0.0220, 0.0270 },
			{ -0.342, 0.466, 0.0390, 0.0340, 0.0370 },
			{ -0.302, 0.470, 0.0520, 0.0380, 0.0500 },
			{ -0.262, 0.450, 0.0520, 0.0460, 0.0620 },
			{ -0.212, 0.410, 0.0560, 0.0580, 0.0760 },
			{ -0.150, 0.362, 0.0600, 0.0660, 0.0880 },
			{ -0.060, 0.332, 0.0610, 0.0700, 0.0840 },
			{ 0.060, 0.328, 0.0600, 0.0690, 0.0730 },
			{ 0.170, 0.334, 0.0560, 0.0640, 0.0570 },
			{ 0.240, 0.326, 0.0440, 0.0540, 0.0520 },
			{ 0.275, 0.314, 0.0130, 0.0200, 0.0200 },
		}
		body.Spine({ Rows = rows, Head = 6, Neck = 9, Pivot = { 0.33, -0.11 }, Sides = if level == 1 then 12 else nil })
		body.Legs({ Front = true, Knee = 4, Ankle = 6, Rows = {
			{ 0.350, -0.130, 0.0150, 0.0500, 0.0460, 0.030 },
			{ 0.268, -0.135, 0.0200, 0.0310, 0.0330, 0.037 },
			{ 0.195, -0.145, 0.0130, 0.0160, 0.0170, 0.037 },
			{ 0.110, -0.151, 0.0095, 0.0110, 0.0110, 0.035 },
			{ 0.060, -0.146, 0.0088, 0.0100, 0.0110, 0.034 },
			{ 0.026, -0.150, 0.0100, 0.0105, 0.0120, 0.034 },
			{ 0.012, -0.160, 0.0140, 0.0190, 0.0130, 0.034 },
			{ 0.000, -0.162, 0.0140, 0.0230, 0.0100, 0.034 },
		} })
		body.Legs({ Front = false, Knee = 5, Ankle = 7, Rows = {
			{ 0.350, 0.200, 0.0150, 0.0540, 0.0420, 0.028 },
			{ 0.280, 0.185, 0.0250, 0.0530, 0.0500, 0.034 },
			{ 0.208, 0.185, 0.0180, 0.0290, 0.0310, 0.037 },
			{ 0.155, 0.216, 0.0115, 0.0150, 0.0140, 0.037 },
			{ 0.115, 0.240, 0.0098, 0.0110, 0.0125, 0.036 },
			{ 0.070, 0.233, 0.0090, 0.0100, 0.0110, 0.035 },
			{ 0.026, 0.225, 0.0100, 0.0100, 0.0120, 0.035 },
			{ 0.012, 0.215, 0.0135, 0.0180, 0.0130, 0.035 },
			{ 0.000, 0.213, 0.0135, 0.0220, 0.0100, 0.035 },
		} })
		local brush = {
			{ 0.250, 0.338, 0.0160, 0.0160, 0.0160 },
			{ 0.305, 0.300, 0.0250, 0.0250, 0.0250 },
			{ 0.372, 0.238, 0.0420, 0.0410, 0.0420 },
			{ 0.450, 0.182, 0.0470, 0.0460, 0.0480 },
			{ 0.530, 0.148, 0.0350, 0.0330, 0.0350 },
			{ 0.612, 0.134, 0.0040, 0.0040, 0.0040 },
		}
		body.Tail({ Sway = 0.5, Lift = 1.1, Rows = brush })
		Fur.Cover(body, brush, { Many = { 210, 40, 0 }, From = 1.8, To = 5.6, Low = -1, High = 1, Long = 0.075, Wide = 0.016, Lift = 0.012, Out = 0.002, Fall = 0.15, Seed = 9, Part = "Tail", On = "Tail" })
		body.Ears({ Foot = Vector3.new(0.030, 0.496, -0.290), Tip = Vector3.new(0.056, 0.580, -0.290), Wide = 0.027 })
		body.Eyes({ At = Vector3.new(0.0245, 0.4705, -0.360), Radius = 0.0070 })
		Fur.Cover(body, rows, { Many = { 460, 100, 0 }, From = 6.2, To = 13.4, Low = -0.95, High = 1, Long = 0.048, Wide = 0.014, Lift = 0.005, Out = 0.002, Fall = 0.3, Seed = 17 })
	end,
}

return Fox
