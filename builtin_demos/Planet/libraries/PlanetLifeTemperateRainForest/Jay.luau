--!strict
-- Crested jays: black in front with a tall pointed crest, and blue from the breast back, brightest on wings and tail, with
-- fine black bars there. Loud bands pick over the forest's floor and go on to the next glade between the trunks.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tones = require(script.Parent.Tones)

local c, soft = Color3.new, Tones.Soft

local Jay: Kinds.Species = {
	Name = "Rainwood Jay",
	Rig = "Bird",
	Way = "Flock",
	Hops = true,
	PerKm2 = 160,
	Count = { 4, 8 },
	Spread = 6,
	Roam = 60,
	Length = 0.25,
	Size = { 1.35, 1.55 },
	Speed = { 0.4, 1.0, 1.9 },
	Stride = { 0.20, 0.30, 0.42 },
	Lift = 0.016,
	Feed = { 0.85, 0.2, 0.35 },
	Stay = 26,
	Feeding = 0.55,
	Lying = 0,
	Shy = 10,
	Reach = 90,
	Slope = 34,
	Air = { Height = { 2.5, 6 }, Speed = 7, Beat = 3.6, Wedge = false },
	Coat = {
		Pattern = "Stripes",
		PatternSize = 0.013,
		PatternColour = c(0.010, 0.016, 0.05),
		Roughness = 0.5,
		Shag = 0,
		Marks = function(p: Vector3, out: Vector3, part: string): number
			-- Bars across the tail and the hind half of the wing.
			return if part == "Tail" then 0.55 elseif part == "Wing" and out.Y > 0 then 0.6 * soft(-0.02, 0.01, p.Z) else 0
		end,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			local black = c(0.014, 0.014, 0.018)
			if part == "Eye" then
				return c(0.012, 0.009, 0.008)
			elseif part == "Horn" or part == "Crest" then
				return black
			elseif part == "Leg" then
				return if p.Y > 0.050 then c(0.03, 0.10, 0.34) else c(0.020, 0.018, 0.018)
			elseif part == "Tail" then
				return c(0.030, 0.140, 0.52)
			elseif part == "Wing" then
				if out.Y < -0.1 then
					return c(0.055, 0.085, 0.16)
				end
				return c(0.030, 0.130, 0.47):Lerp(c(0.018, 0.045, 0.17), soft(0.20, 0.27, math.abs(p.X)) * 0.7)
			end
			-- Sooty head, mantle and breast, blue belly and rump, and two pale strokes on the brow.
			local blue = c(0.036, 0.140, 0.43)
			local colour = c(0.030, 0.034, 0.050):Lerp(blue, soft(-0.048, 0.0, p.Z - 0.02 * out.Y))
			return colour:Lerp(c(0.26, 0.42, 0.66), soft(0.0065, 0.0035, Tones.Far(p, 0.0085, 0.1655, -0.1230)) * 0.8)
		end,
	},
	Build = function(body: any, level: number)
		body.Spine({ Head = 4, Neck = 6, Rows = {
			{ -0.1350, 0.1460, 0.0060, 0.0060, 0.0065 },
			{ -0.1270, 0.1485, 0.0140, 0.0135, 0.0135 },
			{ -0.1080, 0.1500, 0.0185, 0.0180, 0.0185 },
			{ -0.0880, 0.1410, 0.0195, 0.0205, 0.0215 },
			{ -0.0650, 0.1260, 0.0250, 0.0245, 0.0280 },
			{ -0.0320, 0.1090, 0.0350, 0.0310, 0.0370 },
			{ 0.0100, 0.0970, 0.0375, 0.0320, 0.0370 },
			{ 0.0500, 0.0880, 0.0290, 0.0250, 0.0280 },
			{ 0.0850, 0.0810, 0.0165, 0.0140, 0.0155 },
			{ 0.1050, 0.0780, 0.0060, 0.0050, 0.0050 },
		} })
		body.Horn({ Rows = {
			{ 0, 0.1470, -0.1310, 0.0050, 0.0066 },
			{ 0, 0.1460, -0.1440, 0.0040, 0.0056 },
			{ 0, 0.1425, -0.1580, 0.0010, 0.0014 },
		} })
		-- The crest, up and back from the brow.
		body.Horn({ Part = "Crest", Skin = 0, Sides = if level == 1 then 6 else 3, Rows = {
			{ 0, 0.1570, -0.1220, 0.0100, 0.0090 },
			{ 0, 0.1690, -0.1040, 0.0110, 0.0150 },
			{ 0, 0.1830, -0.0850, 0.0060, 0.0100 },
			{ 0, 0.1960, -0.0660, 0.0010, 0.0014 },
		} })
		body.Eyes({ At = Vector3.new(0.0158, 0.1535, -0.1180), Radius = 0.0036 })
		body.Legs({ Front = false, Knee = 3, Ankle = 4, Rows = {
			{ 0.0820, 0.0040, 0.0110, 0.0180, 0.0180, 0.0150 },
			{ 0.0560, 0.0110, 0.0072, 0.0092, 0.0092, 0.0165 },
			{ 0.0390, 0.0170, 0.0030, 0.0035, 0.0035, 0.0170 },
			{ 0.0080, 0.0050, 0.0028, 0.0030, 0.0030, 0.0170 },
			{ 0.0000, -0.0160, 0.0095, 0.0022, 0.0022, 0.0170 },
		} })
		body.Tail({ Sway = 0.15, Lift = 0, Rows = {
			{ 0.0750, 0.0820, 0.0150, 0.0075, 0.0075 },
			{ 0.1250, 0.0770, 0.0220, 0.0040, 0.0040 },
			{ 0.1800, 0.0720, 0.0285, 0.0024, 0.0024 },
			{ 0.2250, 0.0680, 0.0270, 0.0016, 0.0016 },
			{ 0.2360, 0.0670, 0.0060, 0.0010, 0.0010 },
		} })
		body.Wings({
			Shoulder = Vector3.new(0.0210, 0.1200, -0.0360),
			Elbow = { 0.0800, -0.0060 },
			Wrist = { 0.1350, -0.0360 },
			Tip = 0.2400,
			Folded = 0.115,
			Rows = {
				{ 0.0, -0.0500, 0.0420, 0.0070 },
				{ 0.6, -0.0400, 0.0540, 0.0064 },
				{ 1.0, -0.0360, 0.0580, 0.0056 },
				{ 1.5, -0.0460, 0.0560, 0.0048 },
				{ 2.0, -0.0560, 0.0520, 0.0040 },
				{ 2.5, -0.0420, 0.0460, 0.0026 },
				{ 2.85, -0.0120, 0.0380, 0.0014 },
				{ 3.0, 0.0120, 0.0300, 0.0006 },
			},
		})
	end,
}

return Jay
