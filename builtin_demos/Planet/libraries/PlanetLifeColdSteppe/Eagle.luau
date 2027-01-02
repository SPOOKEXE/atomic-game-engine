--!strict
-- The golden eagle: dark brown, with a nape like old gold, and long wings that are narrow at the body and end in fingers. A
-- young one has a white patch in each wing and a white tail with a dark end. It is only seen on the wing.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Fur = require(script.Parent.Parent.PlanetLife.Fur)

local c, soft = Color3.new, Fur.Soft

-- The feathers of the hand, from the front one to the last: the front edge of its root along z, how far out it ends, as
-- `Wings` counts places, and where along z.
local FINGERS = {
	{ -0.150, 2.86, -0.165 },
	{ -0.105, 2.98, -0.100 },
	{ -0.060, 3.00, -0.020 },
	{ -0.015, 2.93, 0.065 },
	{ 0.030, 2.78, 0.135 },
}

local DARK, GOLD = c(0.050, 0.030, 0.017), c(0.300, 0.165, 0.060)

local Eagle: Kinds.Species = {
	Name = "Steppe Golden Eagle",
	Rig = "Bird",
	Way = "Circle",
	PerKm2 = 2,
	Count = { 1, 3 },
	Spread = 55,
	Roam = 200,
	Length = 0.75,
	Size = { 1.0, 1.15 },
	Speed = { 0.5, 1.2, 2.5 },
	Stride = { 0.4, 0.7, 1.1 },
	Shy = 0,
	Reach = 700,
	Air = { Height = { 22, 60 }, Speed = 11, Beat = 1.9, Neck = 0.1 },
	Variants = { { Share = 0.7 }, { Share = 0.3 } },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.05,
		PatternColour = c(0.15, 0.088, 0.045),
		Roughness = 0.8,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local white = c(0.56, 0.52, 0.45)
			local far = math.abs(p.X)
			if part == "Horn" then
				return c(0.42, 0.27, 0.05):Lerp(c(0.030, 0.028, 0.028), soft(-0.376, -0.392, p.Z))
			elseif part == "Eye" then
				return c(0.10, 0.045, 0.008)
			elseif part == "Leg" then
				return c(0.16, 0.095, 0.045):Lerp(c(0.40, 0.27, 0.05), soft(0.06, 0.04, p.Y))
			elseif part == "Finger" then
				return c(0.022, 0.017, 0.014)
			elseif part == "Tail" then
				local base = if variant == 2 then white else c(0.12, 0.085, 0.058)
				return DARK:Lerp(base, soft(0.27, 0.32, p.Z)):Lerp(c(0.024, 0.018, 0.015), soft(0.45, 0.49, p.Z))
			elseif part == "Wing" then
				-- Coverts brown, with a paler band across them above, and dark flight feathers.
				local arm = soft(0.62, 0.50, far)
				local colour = Fur.Worn(DARK, p, 0.09, 0.3)
				colour = colour:Lerp(c(0.185, 0.110, 0.055), soft(0.2, 0.6, out.Y) * arm * soft(0.075, 0.02, math.abs(p.Z - 0.03)) * 0.8)
				colour = colour:Lerp(c(0.085, 0.066, 0.052), soft(0.04, 0.10, p.Z) * soft(-0.1, -0.5, out.Y) * 0.8)
				if variant == 2 then
					colour = colour:Lerp(white, soft(0.42, 0.52, far) * soft(0.82, 0.70, far) * soft(0.00, 0.06, p.Z) * soft(0.24, 0.17, p.Z))
				end
				return colour:Lerp(c(0.022, 0.017, 0.014), soft(0.80, 0.90, far))
			end
			local colour = Fur.Worn(DARK, p, 0.07, 0.3)
			return colour:Lerp(GOLD, soft(-0.17, -0.25, p.Z) * soft(-0.5, 0.2, out.Y) * soft(-0.36, -0.32, p.Z))
		end,
		Marks = function(p: Vector3, _out: Vector3, part: string): number
			return if part == "Wing" then 0.4 elseif part == "Body" then 0.55 else 0
		end,
	},
	Build = function(body: any, level: number)
		body.Spine({
			Rows = {
				{ -0.372, 0.436, 0.012, 0.012, 0.012 },
				{ -0.352, 0.446, 0.029, 0.029, 0.028 },
				{ -0.308, 0.450, 0.038, 0.037, 0.038 },
				{ -0.258, 0.440, 0.044, 0.042, 0.050 },
				{ -0.195, 0.428, 0.068, 0.058, 0.072 },
				{ -0.100, 0.420, 0.092, 0.072, 0.092 },
				{ 0.030, 0.414, 0.096, 0.070, 0.090 },
				{ 0.160, 0.410, 0.074, 0.054, 0.066 },
				{ 0.265, 0.408, 0.044, 0.032, 0.036 },
				{ 0.330, 0.406, 0.014, 0.011, 0.012 },
			},
			Head = 4,
			Neck = 6,
		})
		body.Horn({ Rows = {
			{ 0, 0.440, -0.362, 0.013, 0.016 },
			{ 0, 0.436, -0.392, 0.009, 0.013 },
			{ 0, 0.424, -0.412, 0.005, 0.008 },
			{ 0, 0.406, -0.414, 0.001, 0.002 },
		} })
		body.Eyes({ At = Vector3.new(0.0290, 0.456, -0.340), Radius = 0.0075 })
		body.Tail({ Sway = 0.1, Rows = {
			{ 0.240, 0.408, 0.046, 0.020, 0.020 },
			{ 0.360, 0.405, 0.092, 0.007, 0.007 },
			{ 0.480, 0.400, 0.128, 0.004, 0.004 },
			{ 0.530, 0.398, 0.108, 0.002, 0.002 },
		} })
		body.Wings({
			Shoulder = Vector3.new(0.070, 0.446, -0.090),
			Elbow = { 0.350, -0.025 },
			Wrist = { 0.620, -0.105 },
			Tip = 1.090,
			Rows = {
				{ 0.00, -0.135, 0.130, 0.025 },
				{ 0.50, -0.110, 0.190, 0.026 },
				{ 1.00, -0.090, 0.235, 0.023 },
				{ 1.50, -0.128, 0.238, 0.019 },
				{ 2.00, -0.165, 0.195, 0.015 },
				{ 2.25, -0.160, 0.145, 0.011 },
				{ 2.42, -0.152, 0.090, 0.006 },
			},
		})
		for index, finger in FINGERS do
			-- Far off every second one makes the outline.
			if level > 2 and index % 2 == 0 then
				continue
			end
			local root, tip, back = finger[1], finger[2], finger[3]
			local wide = if level > 2 then 0.075 else 0.052
			body.Wings({
				Part = "Finger",
				Shoulder = Vector3.new(0.070, 0.448, -0.090),
				Elbow = { 0.350, -0.025 },
				Wrist = { 0.620, -0.105 },
				Tip = 1.090,
				Rows = {
					{ 2.26, root, root + wide, 0.0045 },
					{ 2.26 + (tip - 2.26) * 0.6, root + (back - root) * 0.55, root + (back - root) * 0.55 + wide * 0.95, 0.0035 },
					{ tip, back + wide * 0.35, back + wide * 0.6, 0.0015 },
				},
			})
		end
		if level == 1 then
			-- In the air they lie under the tail and do not count from afar.
			body.Legs({ Front = false, Knee = 3, Ankle = 4, Rows = {
				{ 0.375, 0.030, 0.036, 0.054, 0.052, 0.050 },
				{ 0.265, 0.045, 0.026, 0.034, 0.034, 0.052 },
				{ 0.170, 0.065, 0.016, 0.018, 0.018, 0.052 },
				{ 0.025, 0.025, 0.013, 0.013, 0.013, 0.052 },
				{ 0.000, -0.045, 0.024, 0.006, 0.006, 0.052 },
			} })
		end
	end,
}

return Eagle
