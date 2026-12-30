--!strict
-- A desert monitor: a sandy lizard over a metre long with a flat body, a long neck and a banded tail that is longer than
-- all the rest. It goes about alone.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tone = require(script.Parent.Tone)

local c, soft = Color3.new, Tone.Soft

local Monitor: Kinds.Species = {
	Name = "Desert Monitor",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 140,
	Count = { 1, 1 },
	Spread = 1,
	Roam = 30,
	Length = 0.52,
	Size = { 0.9, 1.2 },
	Speed = { 0.35, 1.1, 4.5 },
	Stride = { 0.24, 0.36, 0.55 },
	Lift = 0.022,
	Feed = { 0.32, 0 },
	Lie = 0.035,
	Stay = 50,
	Feeding = 0.3,
	Lying = 0.35,
	Shy = 7,
	Reach = 75,
	Slope = 36,
	Coat = {
		Pattern = "Stripes",
		PatternSize = 0.075,
		PatternColour = c(0.10, 0.055, 0.03),
		Roughness = 0.74,
		Shag = 1.4,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			if part == "Eye" then
				return c(0.02, 0.012, 0.006)
			end
			local sand, pale = c(0.30, 0.19, 0.095), c(0.58, 0.49, 0.34)
			local colour = sand:Lerp(pale, soft(0.1, -0.6, out.Y))
			if part == "Horn" then
				return c(0.05, 0.035, 0.025)
			elseif part == "Leg" then
				colour = sand:Lerp(c(0.2, 0.125, 0.07), soft(0.03, 0.01, p.Y) * 0.6)
			elseif part == "Body" then
				-- A dark line from the eye along the neck, and the nostril before it.
				local line = math.abs(p.Y - 0.104 + (p.Z + 0.26) * 0.02)
				colour = colour:Lerp(c(0.1, 0.055, 0.03), soft(0.009, 0.004, line) * soft(-0.11, -0.16, p.Z) * soft(-0.285, -0.27, p.Z) * 0.8)
			end
			-- Speckled as fine as its scales can be from a step away.
			return Tone.Uneven(colour, p, 0.018, 0.22)
		end,
		Marks = function(p: Vector3, out: Vector3, part: string): number
			if part == "Tail" then
				return 0.8
			elseif part == "Body" then
				return soft(0, 0.5, out.Y) * soft(-0.2, -0.1, p.Z) * 0.6
			end
			return 0
		end,
	},
	Build = function(body: any, level: number)
		body.Spine({
			Rows = {
				{ -0.345, 0.092, 0.0080, 0.0070, 0.0070 },
				{ -0.315, 0.096, 0.0170, 0.0125, 0.0125 },
				{ -0.270, 0.102, 0.0245, 0.0190, 0.0170 },
				{ -0.232, 0.103, 0.0275, 0.0200, 0.0190 },
				{ -0.180, 0.101, 0.0220, 0.0200, 0.0210 },
				{ -0.120, 0.096, 0.0310, 0.0260, 0.0280 },
				{ -0.050, 0.090, 0.0480, 0.0320, 0.0360 },
				{ 0.040, 0.086, 0.0560, 0.0340, 0.0390 },
				{ 0.120, 0.084, 0.0460, 0.0310, 0.0340 },
				{ 0.190, 0.081, 0.0290, 0.0250, 0.0250 },
			},
			Head = 4,
			Neck = 6,
		})
		body.Tail({ Lift = 0, Sway = 1.2, Rows = {
			{ 0.160, 0.0820, 0.0300, 0.0260, 0.0260 },
			{ 0.300, 0.0630, 0.0190, 0.0210, 0.0200 },
			{ 0.480, 0.0390, 0.0110, 0.0150, 0.0140 },
			{ 0.690, 0.0200, 0.0060, 0.0090, 0.0090 },
			{ 0.920, 0.0070, 0.0020, 0.0030, 0.0030 },
		} })
		body.Legs({ Front = true, Knee = 2, Ankle = 4, Sprawl = 1, Rows = {
			{ 0.0860, -0.090, 0.0150, 0.0190, 0.0200, 0.022 },
			{ 0.0700, -0.072, 0.0120, 0.0140, 0.0150, 0.086 },
			{ 0.0420, -0.082, 0.0100, 0.0115, 0.0115, 0.108 },
			{ 0.0130, -0.092, 0.0100, 0.0110, 0.0110, 0.114 },
			{ 0.0000, -0.126, 0.0200, 0.0060, 0.0050, 0.122 },
		} })
		body.Legs({ Front = false, Knee = 2, Ankle = 4, Sprawl = 1, Rows = {
			{ 0.0800, 0.150, 0.0160, 0.0240, 0.0240, 0.018 },
			{ 0.0700, 0.122, 0.0150, 0.0180, 0.0190, 0.086 },
			{ 0.0430, 0.146, 0.0115, 0.0130, 0.0130, 0.112 },
			{ 0.0130, 0.152, 0.0105, 0.0120, 0.0120, 0.118 },
			{ 0.0000, 0.106, 0.0210, 0.0060, 0.0050, 0.130 },
		} })
		body.Eyes({ At = Vector3.new(0.0225, 0.1090, -0.2700), Radius = 0.0060 })
	end,
}

return Monitor
