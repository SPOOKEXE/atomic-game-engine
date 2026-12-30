--!strict
-- Herons that stand and stalk, a few steps at a time, in the shallows and in the wet meadows behind. Two kinds keep
-- company: the grey one with black plumes behind the eye, and the slim white one with a yellow bill, seen from afar.
-- They have no `Shore`: the bulrushes at the water's edge are twice as high as a heron's back and would hide them all.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tones = require(script.Parent.Tones)

local c, soft = Color3.new, Tones.Soft

local Heron: Kinds.Species = {
	Name = "Wetland Heron",
	Rig = "Bird",
	Way = "Flock",
	PerKm2 = 18,
	Count = { 2, 5 },
	Spread = 14,
	Roam = 110,
	Length = 0.56,
	Size = { 1.3, 1.5 },
	Speed = { 0.35, 1.0, 2.2 },
	Stride = { 0.42, 0.7, 1.1 },
	Lift = 0.09,
	Feed = { 1.3, -0.35, 0.80 },
	Lie = 0.22,
	Stay = 120,
	Feeding = 0.35,
	Shy = 20,
	Reach = 380,
	Slope = 22,
	Wade = 0.35,
	Air = { Height = { 16, 26 }, Speed = 8.5, Beat = 1.6, Neck = 0.95 },
	Variants = { { Share = 0.5 }, { Share = 0.5, Size = 0.95 } },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.036,
		PatternColour = c(0.20, 0.21, 0.23),
		Roughness = 0.82,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local grey, white, black = c(0.150, 0.175, 0.210), c(0.66, 0.65, 0.61), c(0.018, 0.019, 0.026)
			local egret = variant == 2
			if part == "Horn" then
				return if egret then c(0.62, 0.36, 0.03) else c(0.46, 0.30, 0.10):Lerp(c(0.20, 0.15, 0.10), soft(-0.30, -0.42, p.Z) * soft(-0.2, 0.4, out.Y))
			elseif part == "Crest" then
				return black
			elseif part == "Eye" then
				return c(0.55, 0.42, 0.05)
			elseif part == "Leg" then
				local bare = if egret then c(0.022, 0.022, 0.020) else c(0.16, 0.125, 0.075)
				return (if egret then white else c(0.42, 0.42, 0.42)):Lerp(bare, soft(0.42, 0.385, p.Y))
			elseif egret then
				return white
			elseif part == "Wing" then
				-- Black flight feathers behind and at the tip, a pale edge in front.
				local span = math.abs(p.X)
				local flight = math.max(soft(0.075, 0.10, p.Z) * soft(0.14, 0.22, span), soft(0.49, 0.56, span))
				return grey:Lerp(c(0.40, 0.41, 0.42), soft(-0.05, -0.10, p.Z) * 0.6):Lerp(black, flight * 0.95)
			elseif part == "Tail" then
				return grey
			end
			-- Pale neck with a broken black line down its front, white face, black band over the eye.
			local neck = soft(0.60, 0.70, p.Y)
			local colour = grey:Lerp(white, soft(-0.2, -0.8, out.Y) * 0.8):Lerp(c(0.54, 0.53, 0.51), neck)
			local line = soft(0.0135, 0.006, math.abs(p.X)) * soft(-0.1, -0.6, out.Z) * soft(0.90, 0.85, p.Y) * soft(0.60, 0.66, p.Y)
			colour = colour:Lerp(black, line * (0.5 + 0.5 * math.sign(math.sin(p.Y * 210))) * 0.9)
			if p.Y > 0.90 then
				colour = colour:Lerp(white, soft(0.90, 0.925, p.Y))
				colour = colour:Lerp(black, soft(0.956, 0.963, p.Y) * soft(-0.275, -0.255, p.Z) * soft(0.006, 0.012, math.abs(p.X)))
			end
			-- Black on the bend of the wing.
			return colour:Lerp(black, soft(0.05, 0.02, (Vector3.new(math.abs(p.X), p.Y, p.Z) - Vector3.new(0.060, 0.575, -0.135)).Magnitude) * 0.9)
		end,
		Marks = function(p: Vector3, _out: Vector3, part: string, variant: number): number
			local much = if part == "Body" then soft(0.72, 0.60, p.Y) elseif part == "Wing" or part == "Tail" then 1 else 0
			return much * (if variant == 2 then 0.22 else 0.6)
		end,
	},
	Build = function(body: any, _level: number, variant: number)
		local n = if variant == 2 then 0.88 else 1
		body.Spine({
			Rows = {
				{ -0.302, 0.944, 0.010, 0.010, 0.010 },
				{ -0.278, 0.950, 0.019, 0.018, 0.018 },
				{ -0.238, 0.953, 0.022, 0.022, 0.021 },
				{ -0.196, 0.940, 0.018, 0.019, 0.020 },
				{ -0.166, 0.902, 0.0150 * n, 0.017 * n, 0.018 * n },
				{ -0.158, 0.846, 0.0145 * n, 0.017 * n, 0.018 * n },
				{ -0.188, 0.776, 0.0155 * n, 0.018 * n, 0.020 * n },
				{ -0.224, 0.704, 0.0180 * n, 0.022 * n, 0.024 * n },
				{ -0.214, 0.628, 0.0260 * n, 0.030 * n, 0.036 * n },
				{ -0.150, 0.572, 0.0520, 0.048, 0.070 },
				{ -0.050, 0.548, 0.0740, 0.064, 0.082 },
				{ 0.070, 0.522, 0.0760, 0.062, 0.070 },
				{ 0.180, 0.490, 0.0520, 0.043, 0.046 },
				{ 0.250, 0.468, 0.0180, 0.016, 0.016 },
			},
			Head = 4,
			Neck = 10,
			Pivot = { 0.575, -0.14 },
		})
		-- A dagger as long as the head and half again.
		body.Horn({ Rows = {
			{ 0, 0.944, -0.290, 0.0120, 0.0130 },
			{ 0, 0.939, -0.340, 0.0092, 0.0105 },
			{ 0, 0.931, -0.400, 0.0056, 0.0070 },
			{ 0, 0.924, -0.448, 0.0012, 0.0015 },
		} })
		if variant == 1 then
			body.Horn({ Part = "Crest", Skin = 0, Pair = true, Rows = {
				{ 0.012, 0.962, -0.225, 0.0060 },
				{ 0.010, 0.950, -0.160, 0.0045 },
				{ 0.006, 0.915, -0.090, 0.0012 },
			} })
		end
		body.Eyes({ At = Vector3.new(0.0185, 0.954, -0.268), Radius = 0.0056 })
		body.Legs({
			Front = false,
			Knee = 4,
			Ankle = 6,
			Rows = {
				{ 0.525, 0.010, 0.028, 0.045, 0.042, 0.036 },
				{ 0.440, 0.022, 0.017, 0.023, 0.023, 0.037 },
				{ 0.385, 0.034, 0.0072, 0.0085, 0.0085, 0.037 },
				{ 0.270, 0.050, 0.0100, 0.0108, 0.0108, 0.037 },
				{ 0.150, 0.034, 0.0062, 0.0070, 0.0070, 0.037 },
				{ 0.028, 0.010, 0.0075, 0.0078, 0.0078, 0.037 },
				{ 0.010, -0.018, 0.0180, 0.0050, 0.0070, 0.037 },
				{ 0.000, -0.072, 0.0260, 0.0030, 0.0030, 0.037 },
			},
		})
		body.Tail({ Sway = 0.2, Rows = {
			{ 0.225, 0.478, 0.030, 0.018, 0.018 },
			{ 0.285, 0.456, 0.038, 0.009, 0.009 },
			{ 0.345, 0.434, 0.030, 0.003, 0.003 },
		} })
		-- Broad and bowed, as wide as the bird is tall twice over.
		body.Wings({
			Shoulder = Vector3.new(0.052, 0.600, -0.070),
			Elbow = { 0.240, 0.012 },
			Wrist = { 0.440, -0.070 },
			Tip = 0.90,
			Rows = {
				{ 0.0, -0.110, 0.100, 0.016 },
				{ 0.5, -0.078, 0.155, 0.018 },
				{ 1.0, -0.032, 0.180, 0.016 },
				{ 1.5, -0.075, 0.178, 0.013 },
				{ 2.0, -0.115, 0.168, 0.010 },
				{ 2.4, -0.095, 0.158, 0.007 },
				{ 2.8, -0.030, 0.138, 0.005 },
				{ 3.0, 0.045, 0.115, 0.002 },
			},
		})
	end,
}

return Heron
