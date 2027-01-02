--!strict
-- Wood pigeons: a flock that picks acorns off the forest's floor and goes up all at once. Blue-grey, a breast like wine, a
-- small head, a white patch on the neck, and a white bar over each wing that is seen from far when they fly.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tones = require(script.Parent.Tones)

local c, soft = Color3.new, Tones.Soft

local Pigeon: Kinds.Species = {
	Name = "Temperate Wood Pigeon",
	Rig = "Bird",
	Way = "Flock",
	PerKm2 = 45,
	Count = { 7, 14 },
	Spread = 9,
	Roam = 90,
	Length = 0.32,
	Size = { 1.15, 1.35 },
	Speed = { 0.32, 0.85, 1.7 },
	Stride = { 0.13, 0.21, 0.34 },
	Lift = 0.022,
	Feed = { 0.85, 0.30, 0.32 },
	Stay = 40,
	Feeding = 0.7,
	Lying = 0,
	Shy = 14,
	Reach = 170,
	Slope = 30,
	Air = { Height = { 9, 18 }, Speed = 13, Beat = 4.2, Wedge = false },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.015,
		PatternColour = c(0.10, 0.115, 0.140),
		Roughness = 0.62,
		Marks = function(_p: Vector3, _out: Vector3, part: string): number
			-- The small feathers of the body are too fine to see one by one.
			return if part == "Wing" or part == "Tail" then 0.6 else 0
		end,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			local slate, dark, white = c(0.215, 0.250, 0.305), c(0.030, 0.032, 0.038), c(0.68, 0.69, 0.70)
			if part == "Eye" then
				return c(0.50, 0.46, 0.22):Lerp(c(0.01, 0.01, 0.01), soft(0.55, 0.85, math.abs(out.X)))
			elseif part == "Horn" then
				return c(0.50, 0.12, 0.06):Lerp(c(0.62, 0.40, 0.12), soft(-0.178, -0.186, p.Z))
			elseif part == "Leg" then
				return if p.Y > 0.047 then c(0.36, 0.34, 0.36) else c(0.42, 0.10, 0.09)
			elseif part == "Tail" then
				-- A pale band and a black end.
				return slate:Lerp(c(0.33, 0.36, 0.40), soft(0.17, 0.20, p.Z)):Lerp(dark, soft(0.215, 0.235, p.Z))
			elseif part == "Wing" then
				local x = math.abs(p.X)
				if out.Y < -0.1 then
					return c(0.27, 0.30, 0.345):Lerp(c(0.12, 0.13, 0.15), soft(0.2, 0.32, x))
				end
				-- Brown-grey next to the back, then the white bar across the bend, then black hands with pale edges.
				local colour = c(0.180, 0.180, 0.190):Lerp(c(0.225, 0.255, 0.300), soft(0.07, 0.12, x))
				colour = colour:Lerp(dark, soft(0.172, 0.190, x))
				colour = colour:Lerp(dark, soft(0.030, 0.045, p.Z) * soft(0.09, 0.12, x) * 0.7)
				return colour:Lerp(white, soft(0.146, 0.153, x) * soft(0.176, 0.168, x) * soft(0.035, 0.015, p.Z))
			end
			-- Wine on the breast, pale belly, grey head; a green and purple shine and the white patch on the neck.
			local colour = slate:Lerp(c(0.36, 0.195, 0.205), soft(0.35, -0.15, out.Y) * soft(0.03, -0.03, p.Z) * soft(-0.128, -0.105, p.Z))
			colour = colour:Lerp(c(0.44, 0.40, 0.42), soft(-0.45, -0.85, out.Y) * soft(-0.05, 0.02, p.Z))
			local side = soft(0.35, 0.75, math.abs(out.X))
			colour = colour:Lerp(c(0.10, 0.20, 0.14), soft(-0.122, -0.112, p.Z) * soft(-0.092, -0.100, p.Z) * soft(0.2, 0.7, out.Z + side * 0.5) * 0.6)
			return colour:Lerp(white, soft(0.016, 0.007, Tones.Far(p, 0.030, 0.160, -0.090)) * side)
		end,
	},
	Build = function(body: any)
		body.Spine({ Head = 4, Neck = 6, Rows = {
			{ -0.1680, 0.1900, 0.0080, 0.0080, 0.0085 },
			{ -0.1580, 0.1930, 0.0170, 0.0165, 0.0165 },
			{ -0.1380, 0.1940, 0.0215, 0.0205, 0.0220 },
			{ -0.1160, 0.1810, 0.0225, 0.0230, 0.0260 },
			{ -0.0900, 0.1560, 0.0310, 0.0290, 0.0380 },
			{ -0.0480, 0.1280, 0.0530, 0.0450, 0.0560 },
			{ 0.0100, 0.1130, 0.0590, 0.0480, 0.0560 },
			{ 0.0700, 0.1030, 0.0460, 0.0370, 0.0410 },
			{ 0.1200, 0.0970, 0.0260, 0.0200, 0.0230 },
			{ 0.1500, 0.0940, 0.0080, 0.0060, 0.0060 },
		} })
		body.Horn({ Rows = {
			{ 0, 0.1910, -0.1640, 0.0052, 0.0060 },
			{ 0, 0.1885, -0.1760, 0.0040, 0.0044 },
			{ 0, 0.1845, -0.1880, 0.0012, 0.0014 },
		} })
		body.Eyes({ At = Vector3.new(0.0180, 0.1965, -0.1510), Radius = 0.0046 })
		body.Legs({ Front = false, Knee = 3, Ankle = 4, Rows = {
			{ 0.0900, 0.0060, 0.0140, 0.0240, 0.0240, 0.0220 },
			{ 0.0580, 0.0150, 0.0100, 0.0125, 0.0125, 0.0240 },
			{ 0.0390, 0.0230, 0.0048, 0.0057, 0.0057, 0.0240 },
			{ 0.0090, 0.0110, 0.0043, 0.0047, 0.0047, 0.0240 },
			{ 0.0000, -0.0200, 0.0140, 0.0032, 0.0032, 0.0240 },
		} })
		body.Tail({ Sway = 0.12, Lift = 0, Rows = {
			{ 0.1050, 0.0980, 0.0240, 0.0110, 0.0110 },
			{ 0.1700, 0.0930, 0.0340, 0.0055, 0.0055 },
			{ 0.2250, 0.0890, 0.0400, 0.0035, 0.0035 },
			{ 0.2640, 0.0865, 0.0390, 0.0022, 0.0022 },
			{ 0.2720, 0.0860, 0.0060, 0.0015, 0.0015 },
		} })
		body.Wings({
			Shoulder = Vector3.new(0.0320, 0.1500, -0.0520),
			Elbow = { 0.1000, -0.0150 },
			Wrist = { 0.1750, -0.0600 },
			Tip = 0.3800,
			Folded = 0.205,
			Rows = {
				{ 0.0, -0.0740, 0.0480, 0.0100 },
				{ 0.6, -0.0600, 0.0600, 0.0090 },
				{ 1.0, -0.0560, 0.0600, 0.0080 },
				{ 1.5, -0.0720, 0.0520, 0.0070 },
				{ 2.0, -0.0920, 0.0400, 0.0060 },
				{ 2.4, -0.0800, 0.0320, 0.0040 },
				{ 2.75, -0.0480, 0.0260, 0.0025 },
				{ 3.0, 0.0000, 0.0180, 0.0008 },
			},
		})
	end,
}

return Pigeon
