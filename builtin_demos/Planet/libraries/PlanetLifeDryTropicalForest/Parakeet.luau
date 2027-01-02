--!strict
-- Ring-necked parakeets: slim green parrots, more than half of them tail, with a coral beak and a rose collar. A loose
-- cloud of them hurries round over the crowns on quick wings. Half as large again as the real ones, to be seen from the ground.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tones = require(script.Parent.Tones)

local c, soft = Color3.new, Tones.Soft

local Parakeet: Kinds.Species = {
	Name = "Dry Forest Parakeet",
	Rig = "Bird",
	Way = "Wing",
	PerKm2 = 9,
	Count = { 12, 26 },
	Spread = 7,
	Roam = 75,
	Length = 0.186,
	Size = { 1.5, 1.7 },
	Speed = { 0.15, 0.35, 0.9 },
	Stride = { 0.07, 0.12, 0.20 },
	Lift = 0.015,
	Feed = { 0.30, -0.1, 0 },
	Shy = 0,
	Reach = 260,
	Air = { Height = { 9, 16 }, Speed = 10, Beat = 4.6, Wedge = false },
	Variants = { { Share = 0.5 }, { Share = 0.5 } },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.013,
		PatternColour = c(0.045, 0.110, 0.015),
		Roughness = 0.7,
		Marks = function(_p: Vector3, _out: Vector3, part: string): number
			return if part == "Wing" or part == "Tail" then 0.5 elseif part == "Body" then 0.3 else 0
		end,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local black = c(0.014, 0.014, 0.014)
			if part == "Horn" then
				return c(0.56, 0.055, 0.030)
			elseif part == "Eye" then
				return black
			elseif part == "Leg" then
				return c(0.17, 0.14, 0.11)
			end
			local green, lime = c(0.135, 0.340, 0.030), c(0.270, 0.440, 0.050)
			local x = math.abs(p.X)
			if part == "Wing" then
				if out.Y < -0.1 then
					-- Yellow under the arm, grey under the feathers of flight.
					return lime:Lerp(c(0.155, 0.185, 0.120), math.max(soft(0.004, 0.018, p.Z), soft(0.120, 0.150, x)))
				end
				return green:Lerp(c(0.040, 0.145, 0.028), math.max(soft(0.008, 0.026, p.Z), soft(0.125, 0.155, x)) * 0.85)
			elseif part == "Tail" then
				-- Blue along the middle, yellow at the tip.
				return green:Lerp(c(0.018, 0.200, 0.250), soft(0.10, 0.17, p.Z) * soft(-0.2, 0.3, out.Y)):Lerp(c(0.36, 0.36, 0.060), math.max(soft(0.255, 0.29, p.Z), soft(0, -0.5, out.Y) * 0.7))
			end
			local colour = green:Lerp(lime, soft(0.3, -0.6, out.Y))
			if variant == 1 then
				-- A cock's black chin, and the black and rose ring that runs up from it.
				local ring = p.Z + 0.35 * (p.Y - 0.062)
				colour = colour:Lerp(black, soft(0.0035, 0.0020, math.abs(ring + 0.050)) * 0.9)
				colour = colour:Lerp(c(0.60, 0.110, 0.120), soft(0.0045, 0.0025, math.abs(ring + 0.043)) * soft(-0.4, 0.1, out.Y))
				colour = colour:Lerp(black, soft(0.056, 0.050, p.Y) * soft(-0.055, -0.065, p.Z))
			end
			return colour
		end,
	},
	Build = function(body: any, level: number)
		body.Spine({
			Rows = {
				{ -0.098, 0.0600, 0.0050, 0.0050, 0.0050 },
				{ -0.090, 0.0620, 0.0115, 0.0120, 0.0125 },
				{ -0.072, 0.0635, 0.0155, 0.0160, 0.0165 },
				{ -0.048, 0.0600, 0.0155, 0.0160, 0.0175 },
				{ -0.020, 0.0560, 0.0210, 0.0190, 0.0220 },
				{ 0.012, 0.0530, 0.0245, 0.0190, 0.0245 },
				{ 0.046, 0.0520, 0.0200, 0.0160, 0.0190 },
				{ 0.074, 0.0520, 0.0120, 0.0100, 0.0110 },
				{ 0.088, 0.0520, 0.0040, 0.0040, 0.0040 },
			},
			Head = 4,
			Neck = 6,
			Sides = ({ 10, 7, 4 })[level],
		})
		body.Horn({ Sides = ({ 7, 5, 3 })[level], Rows = {
			{ 0, 0.0620, -0.0870, 0.0085, 0.0105 },
			{ 0, 0.0600, -0.0980, 0.0068, 0.0092 },
			{ 0, 0.0525, -0.1050, 0.0034, 0.0046 },
			{ 0, 0.0450, -0.1045, 0.0006, 0.0008 },
		} })
		body.Eyes({ At = Vector3.new(0.0138, 0.0670, -0.0770), Radius = 0.0028 })
		if level < 3 then
			-- Drawn in under the tail.
			body.Legs({ Front = false, Knee = 3, Ankle = 4, Rows = {
				{ 0.040, 0.012, 0.0055, 0.0070, 0.0070, 0.0100 },
				{ 0.028, 0.014, 0.0040, 0.0050, 0.0050, 0.0110 },
				{ 0.017, 0.016, 0.0026, 0.0030, 0.0030, 0.0110 },
				{ 0.004, 0.009, 0.0026, 0.0026, 0.0026, 0.0110 },
				{ 0.000, -0.005, 0.0045, 0.0018, 0.0018, 0.0110 },
			} })
		end
		body.Tail({ Sway = 0.10, Lift = 0.05, Rows = {
			{ 0.060, 0.0530, 0.0125, 0.0070, 0.0070 },
			{ 0.110, 0.0510, 0.0165, 0.0035, 0.0035 },
			{ 0.190, 0.0470, 0.0115, 0.0022, 0.0022 },
			{ 0.270, 0.0430, 0.0045, 0.0016, 0.0016 },
			{ 0.305, 0.0415, 0.0008, 0.0008, 0.0008 },
		} })
		body.Wings({
			Shoulder = Vector3.new(0.0170, 0.0670, -0.0260),
			Elbow = { 0.0660, -0.0040 },
			Wrist = { 0.1140, -0.0300 },
			Tip = 0.2350,
			Rows = {
				{ 0.0, -0.0400, 0.0280, 0.0055 },
				{ 0.5, -0.0310, 0.0310, 0.0055 },
				{ 1.0, -0.0190, 0.0340, 0.0045 },
				{ 1.5, -0.0310, 0.0325, 0.0038 },
				{ 2.0, -0.0420, 0.0270, 0.0030 },
				{ 2.4, -0.0370, 0.0270, 0.0022 },
				{ 2.8, -0.0120, 0.0240, 0.0014 },
				{ 3.0, 0.0180, 0.0260, 0.0004 },
			},
		})
	end,
}

return Parakeet
