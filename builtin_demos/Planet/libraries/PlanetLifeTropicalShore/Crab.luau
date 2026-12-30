--!strict
-- A red land crab a foot and a half from toe to toe. It goes sideways, so it is built with its left side ahead: along -Z
-- lies its flank, and its face looks along X. Every second one is the mirror of the first and goes the other way about.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local soft = require(script.Parent.Tone).Soft

local c = Color3.new

local Crab: Kinds.Species = {
	Name = "Shore Land Crab",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 90,
	Count = { 5, 12 },
	Spread = 5,
	Roam = 12,
	Length = 0.34,
	Size = { 0.85, 1.35 },
	Speed = { 0.2, 0.55, 1.6 },
	Stride = { 0.13, 0.17, 0.24 },
	Lift = 0.022,
	Feed = { 0.1, 0 },
	Lie = 0.045,
	Stay = 45,
	Feeding = 0.5,
	Lying = 0.15,
	Shy = 5,
	Reach = 60,
	Slope = 32,
	Shore = 2.4,
	Bank = 0.7,
	Variants = { { Share = 0.5 }, { Share = 0.5 } },
	Coat = {
		Pattern = "Spots",
		PatternSize = 0.022,
		PatternColour = c(0.045, 0.008, 0.010),
		Roughness = 0.45,
		Shag = 0,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local red, dark, pale = c(0.40, 0.030, 0.012), c(0.060, 0.010, 0.012), c(0.56, 0.36, 0.20)
			local ahead = if variant == 2 then -p.X else p.X
			if part == "Eye" then
				return c(0.01, 0.008, 0.01)
			elseif part == "Shell" then
				-- Dark along the middle of the back, red to the rim, pale below.
				local colour = red:Lerp(dark, soft(0.55, 0.95, out.Y) * soft(-0.05, 0.02, ahead) * 0.85)
				colour = colour:Lerp(dark, soft(0.012, 0.004, math.abs(ahead + 0.02 - math.abs(p.Z) * 0.35)) * soft(0.5, 0.8, out.Y) * 0.7)
				return colour:Lerp(pale, soft(-0.1, -0.6, out.Y))
			elseif part == "Claw" then
				return red:Lerp(pale, soft(0.10, 0.16, ahead) * 0.8)
			end
			-- Dark at the toes, and lighter at each joint.
			return red:Lerp(dark, soft(0.05, 0.01, p.Y) * 0.8):Lerp(c(0.50, 0.10, 0.03), soft(0.02, 0.006, math.abs(p.Y - 0.128)) * 0.6)
		end,
		Marks = function(_p: Vector3, out: Vector3, part: string): number
			return if part == "Shell" then soft(0.1, 0.6, out.Y) * 0.4 else 0
		end,
	},
	Build = function(body: any, level: number, variant: number)
		local face = if variant == 2 then -1 else 1
		-- Nothing of it turns like a head, so there is no spine.
		body.Horn({ Part = "Shell", Skin = 0, Sides = ({ 12, 8, 6 })[level], Rows = {
			{ 0.004 * face, 0.112, -0.112, 0.018, 0.010 },
			{ 0.008 * face, 0.115, -0.098, 0.050, 0.028 },
			{ 0.008 * face, 0.118, -0.060, 0.076, 0.044 },
			{ 0.004 * face, 0.120, 0.000, 0.084, 0.050 },
			{ 0.008 * face, 0.118, 0.060, 0.076, 0.044 },
			{ 0.008 * face, 0.115, 0.098, 0.050, 0.028 },
			{ 0.004 * face, 0.112, 0.112, 0.018, 0.010 },
		} })
		-- Four legs on each flank, and no two neighbours lifted together: the outer ones go by the other side's turn.
		for _, front in { true, false } do
			local z = if front then -1 else 1
			for _, pair in { { 0.024, 0.040, 0.050 }, { -0.060, -0.092, -0.128 } } do
				local hip, knee, toe = pair[1], pair[2], pair[3]
				local far = if hip < 0 then 0.94 else 1
				body.Legs({ Front = front, Knee = 3, Ankle = 5, Rows = {
					{ 0.108, 0.080 * z, 0.0130, 0.016, 0.016, hip },
					{ 0.136, 0.122 * z * far, 0.0110, 0.015, 0.015, (hip + knee) / 2 },
					{ 0.146, 0.160 * z * far, 0.0095, 0.012, 0.012, knee },
					{ 0.098, 0.196 * z * far, 0.0080, 0.010, 0.010, (knee + toe) / 2 },
					{ 0.040, 0.218 * z * far, 0.0060, 0.007, 0.007, toe * 0.97 },
					{ 0.000, 0.230 * z * far, 0.0015, 0.002, 0.002, toe },
				} })
			end
		end
		-- One claw is twice the other. Arm, hand, and two fingers with a gap between them.
		for _, side in { -1, 1 } do
			local large = if side == 1 then 1.25 else 0.8
			local function at(x: number, y: number, z: number, thick: number, tall: number): { number }
				return { x * face, y, z * side, thick * large, tall * large }
			end
			body.Horn({ Part = "Claw", Skin = 0, Rows = {
				at(0.050, 0.098, 0.068, 0.012, 0.012),
				at(0.082, 0.100, 0.104, 0.015, 0.015),
				at(0.108, 0.094, 0.098, 0.013, 0.013),
			} })
			body.Horn({ Part = "Claw", Skin = 0, Rows = {
				at(0.100, 0.092, 0.104, 0.012, 0.014),
				at(0.124, 0.090, 0.090, 0.017, 0.027),
				at(0.148, 0.092, 0.062, 0.015, 0.024),
				at(0.160, 0.104, 0.034, 0.008, 0.010),
				at(0.160, 0.098, 0.010, 0.002, 0.003),
			} })
			if level < 3 then
				body.Horn({ Part = "Claw", Skin = 0, Rows = {
					at(0.152, 0.080, 0.056, 0.010, 0.010),
					at(0.166, 0.070, 0.036, 0.007, 0.007),
					at(0.164, 0.084, 0.012, 0.002, 0.002),
				} })
				body.Horn({ Part = "Leg", Skin = 0, Sides = 5, Rows = {
					{ 0.074 * face, 0.135, 0.026 * side, 0.005 },
					{ 0.090 * face, 0.166, 0.032 * side, 0.004 },
				} })
				body.Ball({ At = Vector3.new(0.091 * face, 0.172, 0.033 * side), Radius = Vector3.new(0.0062, 0.0085, 0.0062), Part = "Eye", Skin = 2 })
			end
		end
	end,
}

return Crab
