--!strict
-- A fennec: the smallest fox, with ears as long as its head and a brush with a black tip. Pairs with their young.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tone = require(script.Parent.Tone)

local c, soft = Color3.new, Tone.Soft

local Fennec: Kinds.Species = {
	Name = "Desert Fennec",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 100,
	Count = { 1, 4 },
	Spread = 5,
	Roam = 35,
	Length = 0.39,
	-- Larger than life, for the grass here is half a metre high and hid it but for its ears.
	Size = { 1.2, 1.4 },
	Speed = { 0.55, 1.7, 7.5 },
	Stride = { 0.29, 0.52, 1.15 },
	Lift = 0.026,
	Feed = { 1.15, -0.3, 0.18 },
	Lie = 0.085,
	Stay = 45,
	Feeding = 0.4,
	Lying = 0.08,
	Shy = 11,
	Reach = 120,
	Slope = 30,
	Coat = {
		Roughness = 0.95,
		Shag = 1.8,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			local black = c(0.02, 0.015, 0.012)
			if part == "Eye" or part == "Horn" then
				return black
			end
			local sand, pale = c(0.44, 0.265, 0.13), c(0.68, 0.59, 0.46)
			if part == "Ear" then
				-- Pale hairs line the hollow, and the back of it is redder.
				return c(0.42, 0.25, 0.13):Lerp(c(0.62, 0.46, 0.35), soft(0.1, -0.5, out.Z))
			elseif part == "Tail" then
				local rust = c(0.40, 0.23, 0.11)
				local tail = rust:Lerp(pale, soft(-0.1, -0.9, out.Y) * 0.6)
				return tail:Lerp(black, soft(0.283, 0.305, p.Z + 0.01 * math.noise(p.X * 90, p.Y * 90)))
			elseif part == "Leg" then
				return Tone.Uneven(sand:Lerp(pale, soft(0.10, 0.045, p.Y) * 0.9), p, 0.05, 0.1)
			end
			local colour = sand:Lerp(c(0.24, 0.12, 0.055), soft(0.45, 0.95, out.Y) * soft(-0.13, -0.05, p.Z) * 0.7)
			colour = colour:Lerp(pale, soft(-0.4, -0.85, out.Y))
			if p.Z < -0.13 then
				-- A white face with a dark tear line from the eye to the mouth, and a black nose.
				colour = colour:Lerp(pale, soft(0.75, 0.2, out.Y) * 0.9)
				local side = Vector3.new(math.abs(p.X), p.Y, p.Z)
				colour = colour:Lerp(c(0.16, 0.085, 0.045), soft(0.012, 0.005, (side - Vector3.new(0.019, 0.252, -0.217)).Magnitude) * 0.7)
				colour = colour:Lerp(black, soft(-0.239, -0.244, p.Z))
			end
			return Tone.Uneven(colour, p, 0.07, 0.12)
		end,
	},
	Build = function(body: any, level: number)
		body.Spine({
			Rows = {
				{ -0.252, 0.2370, 0.0055, 0.0055, 0.0055 },
				{ -0.241, 0.2390, 0.0105, 0.0095, 0.0095 },
				{ -0.220, 0.2460, 0.0165, 0.0145, 0.0155 },
				{ -0.196, 0.2570, 0.0360, 0.0260, 0.0280 },
				{ -0.163, 0.2620, 0.0450, 0.0330, 0.0360 },
				{ -0.134, 0.2480, 0.0400, 0.0330, 0.0380 },
				{ -0.106, 0.2150, 0.0420, 0.0390, 0.0470 },
				{ -0.068, 0.1840, 0.0480, 0.0420, 0.0560 },
				{ 0.000, 0.1720, 0.0530, 0.0450, 0.0600 },
				{ 0.070, 0.1740, 0.0530, 0.0460, 0.0550 },
				{ 0.120, 0.1710, 0.0460, 0.0430, 0.0470 },
				{ 0.152, 0.1650, 0.0150, 0.0160, 0.0160 },
			},
			Head = 6,
			Neck = 8,
		})
		body.Legs({
			Front = true,
			Knee = 3,
			Ankle = 5,
			Rows = {
				{ 0.172, -0.078, 0.0180, 0.0270, 0.0270, 0.0230 },
				{ 0.125, -0.080, 0.0120, 0.0160, 0.0170, 0.0280 },
				{ 0.082, -0.088, 0.0092, 0.0105, 0.0105, 0.0270 },
				{ 0.050, -0.083, 0.0076, 0.0085, 0.0090, 0.0265 },
				{ 0.022, -0.081, 0.0088, 0.0100, 0.0100, 0.0260 },
				{ 0.000, -0.102, 0.0125, 0.0150, 0.0090, 0.0260 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 4,
			Ankle = 5,
			Rows = {
				{ 0.170, 0.095, 0.0260, 0.0430, 0.0410, 0.0230 },
				{ 0.125, 0.086, 0.0210, 0.0310, 0.0310, 0.0265 },
				{ 0.093, 0.102, 0.0125, 0.0160, 0.0150, 0.0295 },
				{ 0.066, 0.127, 0.0088, 0.0100, 0.0105, 0.0285 },
				{ 0.022, 0.113, 0.0086, 0.0098, 0.0098, 0.0280 },
				{ 0.000, 0.090, 0.0122, 0.0150, 0.0090, 0.0280 },
			},
		})
		body.Tail({ Sway = 0.6, Lift = 0.8, Rows = {
			{ 0.140, 0.180, 0.0120, 0.0120, 0.0120 },
			{ 0.180, 0.142, 0.0250, 0.0240, 0.0240 },
			{ 0.230, 0.092, 0.0350, 0.0330, 0.0330 },
			{ 0.285, 0.058, 0.0300, 0.0280, 0.0280 },
			{ 0.330, 0.046, 0.0060, 0.0060, 0.0060 },
		} })
		body.Ears({ Foot = Vector3.new(0.0260, 0.2820, -0.1600), Tip = Vector3.new(0.0840, 0.4180, -0.1450), Wide = 0.040, Thick = 0.011 })
		body.Eyes({ At = Vector3.new(0.0270, 0.2640, -0.2070), Radius = 0.0084 })
		if level > 2 then
			-- The kit leaves ears out far off, and a fennec is known by them.
			body.Horn({ Pair = true, Part = "Ear", Skin = 0, Rows = {
				{ 0.022, 0.280, -0.160, 0.026, 0.010 },
				{ 0.052, 0.350, -0.152, 0.034, 0.008 },
				{ 0.078, 0.425, -0.145, 0.004, 0.003 },
			} })
		end
	end,
}

return Fennec
