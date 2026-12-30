--!strict
-- A great pale owl of the old woods: a head as wide as its trunk with a flat round face, yellow eyes, and broad blunt wings.
-- It hunts by day in this shade: low between the trunks from one glade to the next, where it drops to the floor and listens.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tones = require(script.Parent.Tones)

local c, soft, uneven = Color3.new, Tones.Soft, Tones.Uneven

local Owl: Kinds.Species = {
	Name = "Rainwood Owl",
	Rig = "Bird",
	-- What flies by itself in rings goes through the trunks, and a flock of one goes round them.
	Way = "Flock",
	PerKm2 = 45,
	Count = { 1, 1 },
	Spread = 1,
	Roam = 110,
	Length = 0.5,
	Size = { 1.1, 1.25 },
	Speed = { 0.3, 0.8, 1.6 },
	Stride = { 0.22, 0.34, 0.5 },
	Lift = 0.03,
	Feed = { 0.35, 0.1, 0.1 },
	Stay = 14,
	Feeding = 0.2,
	Lying = 0,
	Shy = 11,
	Reach = 220,
	Slope = 38,
	Air = { Height = { 3, 7 }, Speed = 6.5, Beat = 1.7, Wedge = false },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.034,
		PatternColour = c(0.065, 0.052, 0.042),
		Roughness = 0.9,
		Marks = function(p: Vector3, _out: Vector3, part: string): number
			return if part == "Body" then soft(-0.185, -0.13, p.Z) * 0.75 elseif part == "Wing" or part == "Tail" then 0.7 else 0
		end,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			local grey, pale, dark = c(0.255, 0.225, 0.185), c(0.56, 0.51, 0.43), c(0.070, 0.056, 0.045)
			if part == "Eye" then
				return c(0.62, 0.40, 0.03)
			elseif part == "Horn" then
				return c(0.52, 0.42, 0.16)
			elseif part == "Leg" then
				return pale:Lerp(dark, soft(0.012, 0.004, p.Y) * 0.7)
			elseif part == "Tail" then
				-- Broad bars.
				return grey:Lerp(dark, soft(-0.2, 0.3, math.sin(p.Z * 130)) * 0.75)
			elseif part == "Wing" then
				local span = math.abs(p.X)
				local bars = soft(-0.1, 0.4, math.sin((span - 0.30 + p.Z * 0.5) * 75)) * soft(0.30, 0.42, span)
				local colour = (if out.Y < -0.1 then pale else grey:Lerp(pale, uneven(p, 0.07) * 0.45)):Lerp(dark, bars * 0.8)
				-- A pale patch at the root of the hand.
				return colour:Lerp(pale, soft(0.07, 0.03, math.abs(span - 0.47)) * soft(0.0, -0.05, p.Z) * 0.7)
			end
			local colour = grey:Lerp(pale, math.max(soft(0.1, -0.7, out.Y) * 0.8, uneven(p, 0.05) * 0.35))
			if p.Z < -0.170 then
				-- The face: rings about each eye, a dark rim, white strokes between the eyes and a white collar.
				local side, up = math.abs(p.X), p.Y - 0.352
				local eye = math.sqrt((side - 0.036) ^ 2 + up * up)
				local face = soft(-0.200, -0.220, p.Z)
				local rings = pale:Lerp(c(0.24, 0.205, 0.165), soft(-0.2, 0.5, math.sin(eye * 330)) * 0.7)
				colour = colour:Lerp(rings, face)
				colour = colour:Lerp(dark, soft(0.018, 0.011, eye) * 0.85 * face)
				colour = colour:Lerp(c(0.68, 0.65, 0.59), soft(0.013, 0.006, math.abs(side - 0.010 - 0.25 * math.abs(up))) * soft(0.055, 0.035, math.abs(up)) * face)
				colour = colour:Lerp(dark, soft(-0.232, -0.215, p.Z) * soft(-0.186, -0.200, p.Z) * 0.8)
			elseif out.Y < 0 and p.Z < -0.12 then
				colour = colour:Lerp(c(0.66, 0.63, 0.57), 0.7)
			end
			return colour
		end,
	},
	Build = function(body: any)
		body.Spine({ Head = 4, Neck = 6, Sides = nil, Rows = {
			{ -0.2520, 0.3500, 0.0300, 0.0300, 0.0300 },
			{ -0.2400, 0.3500, 0.0740, 0.0680, 0.0720 },
			{ -0.2050, 0.3520, 0.0960, 0.0860, 0.0900 },
			{ -0.1550, 0.3480, 0.0920, 0.0840, 0.0880 },
			{ -0.1050, 0.3220, 0.0800, 0.0740, 0.0880 },
			{ -0.0400, 0.2900, 0.0920, 0.0780, 0.1000 },
			{ 0.0500, 0.2640, 0.0920, 0.0740, 0.0940 },
			{ 0.1400, 0.2420, 0.0680, 0.0540, 0.0660 },
			{ 0.2150, 0.2260, 0.0340, 0.0270, 0.0320 },
			{ 0.2500, 0.2200, 0.0100, 0.0080, 0.0080 },
		} })
		body.Horn({ Rows = {
			{ 0, 0.3440, -0.2440, 0.0100, 0.0120 },
			{ 0, 0.3340, -0.2620, 0.0080, 0.0110 },
			{ 0, 0.3160, -0.2660, 0.0020, 0.0040 },
		} })
		body.Eyes({ At = Vector3.new(0.0360, 0.3540, -0.2435), Radius = 0.0105 })
		body.Legs({ Front = false, Knee = 3, Ankle = 4, Rows = {
			{ 0.2150, 0.0100, 0.0300, 0.0440, 0.0420, 0.0400 },
			{ 0.1400, 0.0220, 0.0240, 0.0300, 0.0300, 0.0420 },
			{ 0.0880, 0.0360, 0.0150, 0.0170, 0.0170, 0.0430 },
			{ 0.0180, 0.0100, 0.0140, 0.0150, 0.0150, 0.0430 },
			{ 0.0000, -0.0240, 0.0230, 0.0080, 0.0080, 0.0430 },
		} })
		body.Tail({ Sway = 0.1, Lift = 0, Rows = {
			{ 0.1850, 0.2290, 0.0320, 0.0170, 0.0170 },
			{ 0.2700, 0.2200, 0.0520, 0.0080, 0.0080 },
			{ 0.3500, 0.2120, 0.0660, 0.0050, 0.0050 },
			{ 0.4100, 0.2060, 0.0600, 0.0030, 0.0030 },
			{ 0.4350, 0.2035, 0.0220, 0.0020, 0.0020 },
		} })
		body.Wings({
			Shoulder = Vector3.new(0.0600, 0.3060, -0.0600),
			Elbow = { 0.2300, 0.0000 },
			Wrist = { 0.4000, -0.0600 },
			Tip = 0.7000,
			Folded = 0.300,
			Rows = {
				{ 0.0, -0.1000, 0.1200, 0.0180 },
				{ 0.6, -0.0800, 0.1650, 0.0170 },
				{ 1.0, -0.0700, 0.1800, 0.0150 },
				{ 1.5, -0.0920, 0.1720, 0.0130 },
				{ 2.0, -0.1120, 0.1550, 0.0110 },
				{ 2.4, -0.1000, 0.1400, 0.0080 },
				{ 2.75, -0.0620, 0.1180, 0.0050 },
				{ 2.93, -0.0180, 0.0850, 0.0030 },
				{ 3.0, 0.0150, 0.0500, 0.0010 },
			},
		})
	end,
}

return Owl
