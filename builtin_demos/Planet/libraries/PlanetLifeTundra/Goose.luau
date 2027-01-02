--!strict
-- Snow geese on their way, in a wedge: white with black hands, and some of the dark kind with a white head. They only
-- ever fly here, so the body is built level, with the neck laid forward as it lies in the air.

local Fur = require(script.Parent.Parent.PlanetLife.Fur)
local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)

local c, soft = Color3.new, Fur.Soft

local Goose: Kinds.Species = {
	Name = "Tundra Snow Goose",
	Rig = "Bird",
	Way = "Wing",
	PerKm2 = 3,
	Count = { 11, 21 },
	Spread = 24,
	Roam = 260,
	Length = 0.77,
	Size = { 1.05, 1.2 },
	Speed = { 0.5, 1.2, 2.5 },
	Stride = { 0.32, 0.6, 1.0 },
	Shy = 0,
	Reach = 560,
	Air = { Height = { 20, 38 }, Speed = 13, Beat = 2.3 },
	Variants = { { Share = 0.86 }, { Share = 0.14, Size = 0.97 } },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.036,
		PatternColour = c(0.24, 0.24, 0.25),
		Roughness = 0.7,
		Marks = function(p: Vector3, _out: Vector3, part: string): number
			return if part == "Leg" then 0 elseif part == "Body" then soft(-0.2, -0.05, p.Z) * 0.25 else 0.4
		end,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local white, black = c(0.70, 0.69, 0.66), c(0.018, 0.018, 0.021)
			if part == "Horn" then
				-- A pink bill with a dark edge along the gape.
				return c(0.46, 0.17, 0.13):Lerp(black, soft(0.0045, 0.002, math.abs(p.Y - 0.294)) * soft(-0.515, -0.500, p.Z))
			elseif part == "Eye" then
				return c(0.012, 0.009, 0.008)
			elseif part == "Leg" then
				return c(0.40, 0.13, 0.10)
			end
			local slate = c(0.115, 0.108, 0.108)
			if part == "Wing" then
				local x = math.abs(p.X)
				-- The black of the hand begins at the wrist and runs along the hind edge first.
				local hand = soft(0.475, 0.55, x + 0.5 * p.Z)
				local inner = if variant == 2 then c(0.30, 0.30, 0.31):Lerp(slate, soft(0.0, 0.06, p.Z)) else white
				return inner:Lerp(black, hand)
			elseif part == "Tail" then
				return if variant == 2 then c(0.34, 0.33, 0.33) else white
			end
			if variant == 2 then
				return slate:Lerp(white, soft(-0.27, -0.35, p.Z)):Lerp(c(0.45, 0.44, 0.43), soft(0.18, 0.25, p.Z) * soft(0.3, -0.4, out.Y))
			end
			-- Rust from the mud on the face.
			return white:Lerp(c(0.50, 0.36, 0.20), soft(-0.41, -0.455, p.Z) * 0.4)
		end,
	},
	Build = function(body: any)
		body.Spine({
			Rows = {
				{ -0.468, 0.298, 0.013, 0.014, 0.014 },
				{ -0.446, 0.303, 0.025, 0.025, 0.025 },
				{ -0.405, 0.306, 0.030, 0.029, 0.030 },
				{ -0.360, 0.299, 0.024, 0.023, 0.026 },
				{ -0.270, 0.288, 0.022, 0.022, 0.025 },
				{ -0.190, 0.281, 0.031, 0.030, 0.042 },
				{ -0.110, 0.274, 0.064, 0.054, 0.074 },
				{ 0.000, 0.270, 0.087, 0.066, 0.092 },
				{ 0.120, 0.272, 0.080, 0.060, 0.082 },
				{ 0.230, 0.281, 0.048, 0.036, 0.046 },
				{ 0.300, 0.287, 0.013, 0.010, 0.010 },
			},
			Head = 4,
			Neck = 7,
		})
		body.Horn({ Rows = {
			{ 0, 0.299, -0.458, 0.016, 0.019 },
			{ 0, 0.296, -0.490, 0.012, 0.012 },
			{ 0, 0.291, -0.520, 0.009, 0.006 },
			{ 0, 0.289, -0.528, 0.002, 0.002 },
		} })
		body.Eyes({ At = Vector3.new(0.027, 0.314, -0.424), Radius = 0.0062 })
		body.Legs({
			Front = false,
			Knee = 3,
			Ankle = 4,
			Rows = {
				{ 0.220, 0.020, 0.024, 0.042, 0.040, 0.042 },
				{ 0.150, 0.040, 0.014, 0.018, 0.018, 0.044 },
				{ 0.100, 0.052, 0.008, 0.009, 0.009, 0.044 },
				{ 0.018, 0.030, 0.008, 0.008, 0.008, 0.044 },
				{ 0.000, -0.045, 0.034, 0.004, 0.004, 0.044 },
			},
		})
		body.Tail({ Sway = 0.12, Lift = 0, Rows = {
			{ 0.215, 0.286, 0.040, 0.016, 0.018 },
			{ 0.290, 0.288, 0.056, 0.008, 0.008 },
			{ 0.355, 0.288, 0.054, 0.004, 0.004 },
			{ 0.385, 0.288, 0.030, 0.002, 0.002 },
		} })
		body.Wings({
			Shoulder = Vector3.new(0.055, 0.298, -0.080),
			Elbow = { 0.245, 0.000 },
			Wrist = { 0.450, -0.090 },
			Tip = 0.820,
			Rows = {
				{ 0.0, -0.125, 0.100, 0.022 },
				{ 0.5, -0.112, 0.130, 0.020 },
				{ 1.0, -0.092, 0.140, 0.018 },
				{ 1.5, -0.110, 0.118, 0.015 },
				{ 2.0, -0.130, 0.082, 0.012 },
				{ 2.35, -0.106, 0.062, 0.008 },
				{ 2.7, -0.052, 0.054, 0.005 },
				{ 2.9, 0.000, 0.052, 0.003 },
				{ 3.0, 0.034, 0.050, 0.001 },
			},
		})
	end,
}

return Goose
