--!strict
-- Ducks afloat, the drake with his green head and white collar and the hen in speckled brown. They ride on the water in
-- a loose company, nod as they paddle, and beat their wings when somebody comes near. The legs are in the hull, for
-- nobody sees them.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local soft = require(script.Parent.Tones).Soft

local c = Color3.new

local Duck: Kinds.Species = {
	Name = "Wetland Duck",
	Rig = "Bird",
	Way = "Swim",
	PerKm2 = 70,
	Count = { 6, 12 },
	Spread = 6,
	Roam = 26,
	Length = 0.5,
	Size = { 1.3, 1.5 },
	Speed = { 0.32, 0.9, 3 },
	Stride = { 0.55, 0.7, 0.8 },
	Lift = 0.004,
	Shy = 9,
	Reach = 170,
	Water = { Depth = { 0, 0 }, Under = 0.5 },
	Variants = { { Share = 0.55 }, { Share = 0.45, Size = 0.93 } },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.030,
		PatternColour = c(0.040, 0.024, 0.014),
		Roughness = 0.6,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local drake = variant == 1
			local white, black = c(0.62, 0.61, 0.58), c(0.012, 0.012, 0.014)
			if part == "Horn" then
				return (if drake then c(0.50, 0.42, 0.045) else c(0.36, 0.17, 0.05)):Lerp(black, soft(-0.262, -0.268, p.Z))
			elseif part == "Curl" then
				return black
			elseif part == "Eye" then
				return c(0.010, 0.008, 0.008)
			elseif part == "Leg" then
				return c(0.50, 0.16, 0.03)
			elseif part == "Wing" then
				-- The blue mirror between two white lines lies on the flank when the wing is folded.
				local span, plain = math.abs(p.X), if drake then c(0.20, 0.175, 0.155) else c(0.20, 0.135, 0.080)
				local along = soft(0.17, 0.19, span) * soft(0.31, 0.29, span)
				if out.Y < 0 then
					return plain:Lerp(white, 0.5)
				end
				local colour = plain:Lerp(white, along * soft(0.018, 0.026, p.Z))
				colour = colour:Lerp(c(0.025, 0.055, 0.42), along * soft(0.030, 0.038, p.Z) * soft(0.082, 0.074, p.Z))
				return colour:Lerp(c(0.07, 0.058, 0.05), soft(0.30, 0.34, span) * 0.8)
			elseif part == "Tail" then
				return if drake then white:Lerp(black, soft(0.022, 0.008, math.abs(p.X)) * 0.9) else c(0.34, 0.25, 0.16)
			end
			if drake then
				local head = c(0.006, 0.105, 0.042):Lerp(c(0.020, 0.030, 0.12), soft(0.3, -0.5, out.Y) * 0.4)
				local colour = c(0.46, 0.45, 0.43)
				-- Grey flanks, a browner back, a chestnut breast, black under the tail.
				colour = colour:Lerp(c(0.17, 0.135, 0.105), soft(0.3, 0.8, out.Y))
				colour = colour:Lerp(c(0.115, 0.036, 0.018), soft(-0.045, -0.070, p.Z))
				colour = colour:Lerp(black, soft(0.185, 0.200, p.Z))
				colour = colour:Lerp(white, soft(0.084, 0.088, p.Y) * soft(-0.03, -0.05, p.Z))
				return colour:Lerp(head, soft(0.099, 0.103, p.Y) * soft(-0.03, -0.05, p.Z))
			end
			local colour = c(0.29, 0.20, 0.118):Lerp(c(0.17, 0.110, 0.062), soft(0.2, 0.8, out.Y))
			if p.Y > 0.11 and p.Z < -0.05 then
				-- A pale face with a dark crown and a dark line through the eye.
				colour = c(0.36, 0.27, 0.17):Lerp(c(0.07, 0.045, 0.028), soft(0.187, 0.193, p.Y))
				colour = colour:Lerp(c(0.07, 0.045, 0.028), soft(0.007, 0.003, math.abs(p.Y - 0.172)) * soft(0.018, 0.022, math.abs(p.X)) * 0.9)
			end
			return colour
		end,
		Marks = function(p: Vector3, _out: Vector3, part: string, variant: number): number
			if part ~= "Body" and part ~= "Wing" then
				return 0
			end
			local much = if part == "Body" then soft(0.12, 0.08, p.Y) else 0.45
			return much * (if variant == 1 then 0.12 else 0.85)
		end,
	},
	Build = function(body: any, level: number, variant: number)
		-- Built round the line of the water, at y 0.
		body.Spine({
			Rows = {
				{ -0.206, 0.155, 0.012, 0.012, 0.012 },
				{ -0.186, 0.164, 0.026, 0.026, 0.024 },
				{ -0.150, 0.171, 0.032, 0.031, 0.031 },
				{ -0.114, 0.160, 0.029, 0.029, 0.031 },
				{ -0.100, 0.122, 0.027, 0.028, 0.031 },
				{ -0.102, 0.080, 0.036, 0.036, 0.042 },
				{ -0.086, 0.040, 0.066, 0.052, 0.074 },
				{ -0.010, 0.028, 0.096, 0.070, 0.084 },
				{ 0.090, 0.028, 0.102, 0.070, 0.078 },
				{ 0.180, 0.036, 0.076, 0.052, 0.058 },
				{ 0.240, 0.050, 0.040, 0.028, 0.032 },
				{ 0.272, 0.058, 0.010, 0.010, 0.010 },
			},
			Head = 4,
			Neck = 7,
		})
		-- Broad and flat, a little wider at its end.
		body.Horn({ Rows = {
			{ 0, 0.152, -0.194, 0.0155, 0.0135 },
			{ 0, 0.146, -0.224, 0.0150, 0.0090 },
			{ 0, 0.141, -0.256, 0.0170, 0.0060 },
			{ 0, 0.139, -0.274, 0.0080, 0.0030 },
		} })
		body.Eyes({ At = Vector3.new(0.0275, 0.176, -0.172), Radius = 0.0058 })
		body.Legs({ Front = false, Knee = 2, Ankle = 3, Rows = {
			{ 0.030, 0.020, 0.006, 0.006, 0.006, 0.020 },
			{ 0.020, 0.024, 0.005, 0.005, 0.005, 0.020 },
			{ 0.008, 0.020, 0.005, 0.005, 0.005, 0.020 },
			{ 0.000, 0.010, 0.007, 0.003, 0.003, 0.020 },
		} })
		body.Tail({ Sway = 0.5, Rows = {
			{ 0.232, 0.056, 0.036, 0.015, 0.015 },
			{ 0.290, 0.070, 0.034, 0.006, 0.006 },
			{ 0.332, 0.080, 0.012, 0.002, 0.002 },
		} })
		if variant == 1 and level < 3 then
			body.Horn({ Part = "Curl", Skin = 0, Rows = {
				{ 0, 0.072, 0.250, 0.0080 },
				{ 0, 0.096, 0.278, 0.0075 },
				{ 0, 0.112, 0.262, 0.0030 },
			} })
		end
		body.Wings({
			Shoulder = Vector3.new(0.060, 0.070, -0.060),
			Elbow = { 0.170, 0.000 },
			Wrist = { 0.290, -0.050 },
			Tip = 0.47,
			Folded = 0.265,
			Rows = {
				{ 0.0, -0.085, 0.075, 0.013 },
				{ 0.5, -0.062, 0.090, 0.014 },
				{ 1.0, -0.028, 0.098, 0.012 },
				{ 1.5, -0.054, 0.090, 0.010 },
				{ 2.0, -0.082, 0.072, 0.008 },
				{ 2.4, -0.066, 0.060, 0.006 },
				{ 2.8, -0.018, 0.050, 0.004 },
				{ 3.0, 0.030, 0.046, 0.002 },
			},
		})
	end,
}

return Duck
