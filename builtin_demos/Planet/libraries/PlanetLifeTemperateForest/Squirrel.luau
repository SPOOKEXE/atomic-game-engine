--!strict
-- The red squirrel on the ground: it leaps a little way, sits bowed over a nut and leaps on. Its tail is as long as its
-- body and lies up along the back in an S, its ears have tufts, its belly is white.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Fur = require(script.Parent.Parent.PlanetLife.Fur)
local Tones = require(script.Parent.Tones)

local c, soft, uneven = Color3.new, Tones.Soft, Tones.Uneven

local Squirrel: Kinds.Species = {
	Name = "Temperate Red Squirrel",
	Rig = "Legs",
	Way = "Herd",
	Hops = true,
	PerKm2 = 280,
	Count = { 1, 3 },
	Spread = 5,
	Roam = 22,
	Length = 0.22,
	-- Over life size, or the leaves on the ground would hide it.
	Size = { 1.3, 1.6 },
	Speed = { 0.55, 1.7, 5 },
	Stride = { 0.30, 0.52, 0.95 },
	Lift = 0.030,
	Feed = { 0.50, -0.35, 0.10 },
	Stay = 22,
	Feeding = 0.7,
	Lying = 0,
	Shy = 7,
	Reach = 75,
	Slope = 34,
	Variants = { { Share = 0.65 }, { Share = 0.35, Size = 0.95 } },
	Coat = {
		Roughness = 0.9,
		Shag = 0.6,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Eye" then
				return c(0.010, 0.007, 0.006)
			end
			local red = if variant == 1 then c(0.34, 0.105, 0.026) else c(0.205, 0.070, 0.026)
			local deep, white = c(0.13, 0.038, 0.014), c(0.62, 0.57, 0.49)
			local colour = red:Lerp(deep, uneven(p, 0.03) * 0.5)
			if part == "Lock" then
				colour = colour:Lerp(c(0.45, 0.20, 0.07), uneven(p * 13, 0.2) * 0.45)
			elseif part == "Tail" or part == "TailRoot" or part == "TailLock" then
				-- Darker along the stem, light at the edges where the sun comes through.
				return colour:Lerp(c(0.46, 0.18, 0.05), soft(0.2, 0.9, math.abs(out.X)) * 0.6)
			elseif part == "Ear" then
				return red:Lerp(deep, 0.35 + 0.65 * soft(0.114, 0.124, p.Y))
			elseif part == "Leg" then
				return colour:Lerp(c(0.40, 0.155, 0.045), soft(0.04, 0.015, p.Y) * 0.6)
			end
			colour = colour:Lerp(white, soft(-0.25, -0.65, out.Y) * soft(-0.118, -0.104, p.Z))
			if p.Z < -0.07 then
				colour = colour:Lerp(white, soft(0.0098, 0.0070, Tones.Far(p, 0.0168, 0.0935, -0.0990)) * 0.22)
				colour = colour:Lerp(white, soft(-0.35, -0.7, out.Y) * 0.7)
				colour = colour:Lerp(c(0.03, 0.018, 0.015), soft(-0.1168, -0.1185, p.Z))
			end
			return colour
		end,
	},
	Build = function(body: any, level: number)
		local rows = {
			{ -0.1200, 0.0820, 0.0035, 0.0035, 0.0035 },
			{ -0.1160, 0.0830, 0.0085, 0.0080, 0.0085 },
			{ -0.1060, 0.0870, 0.0148, 0.0140, 0.0145 },
			{ -0.0930, 0.0905, 0.0195, 0.0195, 0.0190 },
			{ -0.0770, 0.0900, 0.0200, 0.0200, 0.0210 },
			{ -0.0600, 0.0820, 0.0195, 0.0200, 0.0240 },
			{ -0.0350, 0.0740, 0.0235, 0.0240, 0.0290 },
			{ 0.0000, 0.0750, 0.0270, 0.0310, 0.0330 },
			{ 0.0350, 0.0730, 0.0300, 0.0350, 0.0380 },
			{ 0.0650, 0.0620, 0.0275, 0.0310, 0.0330 },
			{ 0.0830, 0.0480, 0.0160, 0.0180, 0.0180 },
			{ 0.0900, 0.0440, 0.0050, 0.0050, 0.0050 },
		}
		body.Spine({ Rows = rows, Head = 5, Neck = 7, Pivot = { 0.066, -0.032 }, Sides = if level == 1 then 12 else nil })
		body.Legs({ Front = true, Knee = 3, Ankle = 4, Rows = {
			{ 0.0660, -0.0380, 0.0070, 0.0130, 0.0130, 0.0140 },
			{ 0.0460, -0.0350, 0.0055, 0.0072, 0.0072, 0.0180 },
			{ 0.0300, -0.0310, 0.0038, 0.0044, 0.0044, 0.0180 },
			{ 0.0070, -0.0410, 0.0032, 0.0035, 0.0035, 0.0170 },
			{ 0.0000, -0.0530, 0.0060, 0.0060, 0.0035, 0.0170 },
		} })
		body.Legs({ Front = false, Knee = 3, Ankle = 5, Rows = {
			{ 0.0600, 0.0450, 0.0110, 0.0270, 0.0250, 0.0170 },
			{ 0.0440, 0.0330, 0.0125, 0.0215, 0.0215, 0.0230 },
			{ 0.0300, 0.0260, 0.0080, 0.0115, 0.0115, 0.0250 },
			{ 0.0190, 0.0470, 0.0055, 0.0065, 0.0065, 0.0240 },
			{ 0.0090, 0.0610, 0.0048, 0.0055, 0.0055, 0.0235 },
			{ 0.0045, 0.0450, 0.0065, 0.0042, 0.0048, 0.0235 },
			{ 0.0000, 0.0200, 0.0065, 0.0035, 0.0035, 0.0235 },
		} })
		-- Up behind the rump, over the back, and out again at the tip.
		local brush = {
			{ 0.0780, 0.0480, 0.0080, 0.0080, 0.0080 },
			{ 0.1080, 0.0600, 0.0190, 0.0150, 0.0150 },
			{ 0.1200, 0.0990, 0.0290, 0.0220, 0.0220 },
			{ 0.1040, 0.1400, 0.0330, 0.0250, 0.0250 },
			{ 0.0960, 0.1760, 0.0310, 0.0240, 0.0240 },
			{ 0.1160, 0.2060, 0.0240, 0.0190, 0.0190 },
			{ 0.1480, 0.2080, 0.0040, 0.0040, 0.0040 },
		}
		body.Tail({ Sway = 0.35, Lift = 0, Rows = brush })
		Fur.Cover(body, brush, { Many = { 280, 0, 0 }, From = 2, To = 6.6, Low = -1, High = 1, Long = 0.030, Wide = 0.0065, Lift = 0.008, Out = 0.001, Fall = 0, Seed = 9, Part = "Tail", On = "Tail" })
		body.Ears({ Foot = Vector3.new(0.0110, 0.1045, -0.0850), Tip = Vector3.new(0.0170, 0.1350, -0.0800), Wide = 0.0068 })
		if level < 3 then
			-- Tufts on the tips of the ears.
			body.Horn({ Pair = true, On = "Ear", Part = "Ear", Skin = 0, Sides = 4, Rows = {
				{ 0.0165, 0.1290, -0.0810, 0.0032 },
				{ 0.0185, 0.1390, -0.0780, 0.0024 },
				{ 0.0205, 0.1480, -0.0730, 0.0004 },
			} })
		end
		body.Eyes({ At = Vector3.new(0.0168, 0.0935, -0.0990), Radius = 0.0046 })
		Fur.Cover(body, rows, { Many = { 420, 0, 0 }, From = 5.4, To = 10.4, Low = -0.45, High = 1, Long = 0.017, Wide = 0.0055, Lift = 0.0018, Fall = 0.2, Seed = 3 })
	end,
}

return Squirrel
