--!strict
-- A griffon vulture: sand-coloured, with nearly black flight feathers that stand apart like fingers at the tips of
-- wings as broad as boards. It is only ever seen on the wing, high up in wide rings, so its outline from below is all.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tone = require(script.Parent.Tone)

local c, soft = Color3.new, Tone.Soft

-- The feathers of the hand, from the front one to the last: where the front edge of its root is along z, how far out
-- it ends (as `Wings` counts places), and where along z.
local FINGERS = {
	{ -0.185, 2.88, -0.215 },
	{ -0.130, 2.98, -0.130 },
	{ -0.075, 3.00, -0.030 },
	{ -0.020, 2.94, 0.080 },
	{ 0.035, 2.82, 0.175 },
	{ 0.090, 2.66, 0.250 },
}

local Vulture: Kinds.Species = {
	Name = "Desert Vulture",
	Rig = "Bird",
	Way = "Circle",
	PerKm2 = 1.6,
	Count = { 3, 7 },
	Spread = 75,
	Roam = 220,
	Length = 0.8,
	Size = { 0.95, 1.1 },
	Speed = { 0.5, 1.2, 2.5 },
	Stride = { 0.5, 0.8, 1.2 },
	Shy = 0,
	Reach = 750,
	Air = { Height = { 38, 95 }, Speed = 11, Beat = 1.7, Neck = 0.15 },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.06,
		PatternColour = c(0.13, 0.08, 0.045),
		Roughness = 0.85,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			local buff, dark, down = c(0.33, 0.21, 0.11), c(0.028, 0.022, 0.019), c(0.6, 0.55, 0.47)
			if part == "Horn" then
				return c(0.12, 0.11, 0.09)
			elseif part == "Leg" then
				return buff:Lerp(c(0.2, 0.19, 0.17), soft(0.22, 0.18, p.Y))
			elseif part == "Tail" then
				return buff:Lerp(dark, soft(0.36, 0.42, p.Z))
			elseif part == "Finger" then
				return dark
			elseif part == "Wing" then
				-- The arm's coverts are sand-coloured above and below, with a pale line under the front.
				local far = math.abs(p.X)
				local edge = 0.06 - 0.17 * soft(0.55, 0.95, far)
				local colour = buff:Lerp(dark, soft(edge - 0.03, edge + 0.03, p.Z + 0.03 * math.noise(p.X * 14, 1.5)))
				colour = colour:Lerp(dark, soft(0.86, 0.98, far))
				return colour:Lerp(down, soft(-0.2, -0.7, out.Y) * soft(0.035, 0.01, math.abs(p.Z + 0.085)) * soft(0.85, 0.7, far) * 0.6)
			end
			-- White down on head and neck, a pale ruff, and a brown body streaked below.
			local head = soft(-0.18, -0.25, p.Z)
			return Tone.Uneven(buff:Lerp(c(0.24, 0.145, 0.075), soft(0, -0.7, out.Y)):Lerp(down, head), p, 0.08, 0.15)
		end,
		Marks = function(p: Vector3, _out: Vector3, part: string): number
			return if part == "Wing" then 0.45 elseif part == "Body" then soft(-0.24, -0.12, p.Z) * 0.5 else 0
		end,
	},
	Build = function(body: any, level: number)
		body.Spine({
			Rows = {
				{ -0.395, 0.450, 0.0130, 0.0140, 0.0140 },
				{ -0.362, 0.466, 0.0330, 0.0340, 0.0320 },
				{ -0.318, 0.466, 0.0360, 0.0360, 0.0360 },
				{ -0.272, 0.454, 0.0330, 0.0340, 0.0360 },
				{ -0.235, 0.440, 0.0780, 0.0680, 0.0720 },
				{ -0.140, 0.432, 0.1080, 0.0820, 0.0980 },
				{ 0.010, 0.424, 0.1220, 0.0860, 0.1080 },
				{ 0.170, 0.418, 0.0960, 0.0680, 0.0860 },
				{ 0.300, 0.414, 0.0520, 0.0380, 0.0480 },
				{ 0.380, 0.412, 0.0150, 0.0120, 0.0140 },
			},
			Head = 3,
			Neck = 6,
		})
		body.Horn({ Rows = {
			{ 0, 0.458, -0.386, 0.0150, 0.0190 },
			{ 0, 0.452, -0.430, 0.0110, 0.0160 },
			{ 0, 0.434, -0.460, 0.0070, 0.0110 },
			{ 0, 0.412, -0.466, 0.0015, 0.0030 },
		} })
		body.Tail({ Sway = 0.15, Rows = {
			{ 0.290, 0.414, 0.0600, 0.0220, 0.0220 },
			{ 0.410, 0.410, 0.1050, 0.0080, 0.0080 },
			{ 0.560, 0.402, 0.1250, 0.0030, 0.0030 },
		} })
		body.Wings({
			Shoulder = Vector3.new(0.080, 0.470, -0.110),
			Elbow = { 0.420, -0.030 },
			Wrist = { 0.740, -0.130 },
			Tip = 1.330,
			Rows = {
				{ 0.00, -0.165, 0.235, 0.0300 },
				{ 0.50, -0.135, 0.290, 0.0320 },
				{ 1.00, -0.110, 0.325, 0.0290 },
				{ 1.50, -0.155, 0.310, 0.0230 },
				{ 2.00, -0.205, 0.255, 0.0180 },
				{ 2.25, -0.200, 0.195, 0.0130 },
				{ 2.45, -0.190, 0.130, 0.0060 },
			},
		})
		for index, finger in FINGERS do
			-- Far off every second one makes the outline.
			if level > 2 and index % 2 == 0 then
				continue
			end
			local root, tip, back = finger[1], finger[2], finger[3]
			local wide = if level > 2 then 0.085 else 0.062
			body.Wings({
				Part = "Finger",
				Shoulder = Vector3.new(0.080, 0.472, -0.110),
				Elbow = { 0.420, -0.030 },
				Wrist = { 0.740, -0.130 },
				Tip = 1.330,
				Rows = {
					{ 2.30, root, root + wide, 0.0050 },
					{ 2.30 + (tip - 2.30) * 0.6, root + (back - root) * 0.55, root + (back - root) * 0.55 + wide * 0.95, 0.0040 },
					{ tip, back + wide * 0.35, back + wide * 0.6, 0.0015 },
				},
			})
		end
		if level == 1 then
			-- In the air they lie under the tail and do not count from afar.
			body.Legs({ Front = false, Knee = 3, Ankle = 4, Rows = {
				{ 0.380, 0.020, 0.0420, 0.0620, 0.0600, 0.060 },
				{ 0.270, 0.040, 0.0270, 0.0350, 0.0350, 0.062 },
				{ 0.190, 0.065, 0.0150, 0.0170, 0.0170, 0.062 },
				{ 0.025, 0.020, 0.0140, 0.0140, 0.0140, 0.062 },
				{ 0.000, -0.055, 0.0260, 0.0060, 0.0060, 0.062 },
			} })
		end
	end,
}

return Vulture
