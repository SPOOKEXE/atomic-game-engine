--!strict
-- The black-backed jackal: a small lean dog with tall ears, rust-red below a saddle of black and silver hair that runs
-- down into its brush. It goes in pairs.

local Fur = require(script.Parent.Parent.PlanetLife.Fur)
local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)

local c, soft = Color3.new, Fur.Soft
local BLACK = c()

local SPINE = {
	{ -0.420, 0.386, 0.0095, 0.0095, 0.0095 },
	{ -0.408, 0.389, 0.0155, 0.0135, 0.0150 },
	{ -0.372, 0.397, 0.0200, 0.0175, 0.0215 },
	{ -0.332, 0.415, 0.0345, 0.0310, 0.0340 },
	{ -0.290, 0.425, 0.0450, 0.0370, 0.0450 },
	{ -0.250, 0.412, 0.0450, 0.0400, 0.0530 },
	{ -0.205, 0.372, 0.0510, 0.0540, 0.0680 },
	{ -0.145, 0.334, 0.0630, 0.0760, 0.0940 },
	{ -0.050, 0.314, 0.0730, 0.0820, 0.0980 },
	{ 0.060, 0.315, 0.0700, 0.0740, 0.0800 },
	{ 0.160, 0.322, 0.0600, 0.0660, 0.0630 },
	{ 0.225, 0.314, 0.0590, 0.0660, 0.0660 },
	{ 0.265, 0.304, 0.0340, 0.0440, 0.0450 },
	{ 0.282, 0.298, 0.0100, 0.0120, 0.0120 },
}

local Jackal: Kinds.Species = {
	Name = "Scrub Jackal",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 34,
	Count = { 1, 3 },
	Spread = 7,
	Roam = 90,
	Length = 0.7,
	Size = { 1.2, 1.38 },
	Speed = { 0.8, 2.9, 11 },
	Stride = { 0.56, 1.05, 2.05 },
	Lift = 0.045,
	Feed = { 1.0, -0.2, 0.18 },
	Lie = 0.135,
	Stay = 30,
	Feeding = 0.35,
	Lying = 0.15,
	Shy = 14,
	Reach = 170,
	Slope = 32,
	Coat = {
		Roughness = 0.94,
		Shag = 1.5,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			local black, pale = c(0.020, 0.017, 0.016), c(0.56, 0.48, 0.37)
			if part == "Eye" then
				return c(0.10, 0.045, 0.010)
			end
			local rust = c(0.325, 0.150, 0.058)
			local colour = Fur.Worn(rust, p, 0.09, 0.26)
			-- Grizzled hair: every tuft of the saddle black or silver.
			local grain = math.noise(p.X * 70 + 3.3, p.Y * 70, p.Z * 34)
			local saddle = c(0.034, 0.030, 0.028):Lerp(c(0.24, 0.22, 0.195), soft(0.0, 0.5, grain) * 0.75)
			if part == "SaddleRoot" then
				return BLACK:Lerp(saddle, 0.6)
			elseif part == "SaddleLock" then
				return black:Lerp(c(0.42, 0.385, 0.335), soft(-0.1, 0.3, grain))
			elseif part == "Leg" then
				colour = colour:Lerp(pale, soft(0.0, -0.7, out.X * math.sign(p.X)) * soft(0.10, 0.20, p.Y) * 0.7)
				colour = colour:Lerp(c(0.44, 0.28, 0.145), soft(0.16, 0.05, p.Y) * 0.6)
				return colour:Lerp(black, soft(0.012, 0.004, p.Y) * 0.5)
			elseif part == "Ear" then
				return c(0.300, 0.145, 0.060):Lerp(c(0.46, 0.36, 0.27), soft(0.1, -0.5, out.Z)):Lerp(black, soft(0.525, 0.545, p.Y) * 0.6)
			elseif part == "Tail" then
				local brush = rust:Lerp(saddle, soft(-0.2, 0.5, out.Y + out.Z * 0.5))
				return brush:Lerp(black, soft(0.150, 0.110, p.Y))
			end
			colour = colour:Lerp(pale, soft(-0.35, -0.80, out.Y))
			-- The saddle is broad on the shoulders and narrows to the tail, with a sharp ragged edge.
			local edge = 0.352 + 0.014 * soft(-0.05, 0.25, p.Z) + 0.045 * soft(-0.15, -0.23, p.Z) + 0.012 * math.noise(p.Z * 34, p.X * 20, 4.4)
			colour = colour:Lerp(saddle, soft(edge - 0.007, edge + 0.007, p.Y) * soft(-0.245, -0.215, p.Z))
			if part == "Root" then
				return BLACK:Lerp(colour, 0.72)
			elseif part == "Lock" then
				return colour:Lerp(pale, 0.10)
			end
			if p.Z < -0.225 then
				-- White lips, cheeks and throat, a dark line at the eye, a black nose.
				colour = colour:Lerp(pale, soft(0.10, -0.45, out.Y) * 0.9)
				colour = colour:Lerp(c(0.19, 0.115, 0.065), soft(0.5, 0.95, out.Y) * soft(-0.34, -0.29, p.Z) * 0.6)
				local eye = (Vector3.new(math.abs(p.X), p.Y, p.Z) - Vector3.new(0.0290, 0.4270, -0.3330)).Magnitude
				colour = colour:Lerp(pale, soft(0.022, 0.014, eye) * 0.5):Lerp(black, soft(0.0115, 0.0070, eye) * 0.9)
				colour = colour:Lerp(black, soft(-0.4060, -0.4120, p.Z))
			end
			return colour
		end,
	},
	Build = function(body: any, level: number)
		-- One more side far off, so that the saddle is still seen.
		body.Spine({ Sides = ({ 14, 8, 6 })[level], Rows = SPINE, Head = 6, Neck = 8 })
		body.Legs({ Front = true, Knee = 4, Ankle = 6, Rows = {
			{ 0.345, -0.112, 0.022, 0.036, 0.036, 0.030 },
			{ 0.280, -0.122, 0.026, 0.044, 0.043, 0.047 },
			{ 0.215, -0.130, 0.0205, 0.0290, 0.0300, 0.047 },
			{ 0.150, -0.139, 0.0145, 0.0160, 0.0165, 0.044 },
			{ 0.080, -0.130, 0.0105, 0.0115, 0.0130, 0.042 },
			{ 0.030, -0.130, 0.0125, 0.0135, 0.0140, 0.041 },
			{ 0.013, -0.146, 0.0155, 0.0205, 0.0150, 0.041 },
			{ 0.000, -0.150, 0.0160, 0.0240, 0.0150, 0.041 },
		} })
		body.Legs({ Front = false, Knee = 5, Ankle = 7, Rows = {
			{ 0.340, 0.190, 0.024, 0.044, 0.044, 0.030 },
			{ 0.275, 0.184, 0.033, 0.060, 0.056, 0.044 },
			{ 0.215, 0.186, 0.028, 0.044, 0.042, 0.047 },
			{ 0.165, 0.212, 0.0170, 0.0230, 0.0225, 0.046 },
			{ 0.122, 0.243, 0.0115, 0.0145, 0.0165, 0.044 },
			{ 0.072, 0.230, 0.0105, 0.0115, 0.0130, 0.042 },
			{ 0.030, 0.216, 0.0125, 0.0135, 0.0140, 0.041 },
			{ 0.013, 0.201, 0.0150, 0.0205, 0.0150, 0.041 },
			{ 0.000, 0.197, 0.0155, 0.0240, 0.0150, 0.041 },
		} })
		body.Tail({ Sway = 0.5, Rows = {
			{ 0.258, 0.318, 0.0130, 0.0130, 0.0130 },
			{ 0.300, 0.284, 0.0230, 0.0230, 0.0230 },
			{ 0.345, 0.216, 0.0330, 0.0320, 0.0330 },
			{ 0.378, 0.145, 0.0320, 0.0310, 0.0320 },
			{ 0.396, 0.088, 0.0180, 0.0180, 0.0180 },
			{ 0.402, 0.066, 0.0030, 0.0030, 0.0030 },
		} })
		body.Ears({ Foot = Vector3.new(0.0290, 0.4500, -0.2720), Tip = Vector3.new(0.0520, 0.5520, -0.2640), Wide = 0.0290, Thick = 0.009 })
		body.Eyes({ At = Vector3.new(0.0275, 0.4270, -0.3345), Radius = 0.0068 })
		-- The hair of the saddle is the longest.
		Fur.Cover(body, SPINE, { Many = { 260, 50, 0 }, From = 6.9, To = 13.4, Low = 0.45, High = 0.99, Long = 0.050, Wide = 0.013, Lift = 0.007, Fall = 0.15, Seed = 31, Part = "Saddle" })
		Fur.Cover(body, SPINE, { Many = { 260, 0, 0 }, From = 5.9, To = 13.2, Low = -0.75, High = 0.40, Long = 0.038, Wide = 0.012, Lift = 0.003, Fall = 0.35, Seed = 32 })
	end,
}

return Jackal
