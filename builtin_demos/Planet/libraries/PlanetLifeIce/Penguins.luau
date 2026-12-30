--!strict
-- The penguins of the ice: a colony of great ones that stands with its grey young, and small ones on the march.
--
-- They have the rig `Legs` with one pair of legs, for the rig `Bird` takes whatever goes faster than a walk into the air.
-- `Length` is short, as they stand upright, and the kit picks its meshes by it: so the far meshes get more sides here.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local soft = require(script.Parent.Soft)

local c = Color3.new

local BLACK, WHITE = c(0.011, 0.012, 0.016), c(0.68, 0.67, 0.63)

-- How much of a place on the trunk is back and not belly: 0 in front, 1 behind.
local function behind(out: Vector3, edge: number): number
	return soft(edge - 0.16, edge + 0.16, out.Z)
end

-- As tall as a child of six: small black head, golden patch at the ear, blue-grey back, black line down the flank.
local Emperor: Kinds.Species = {
	Name = "Ice Emperor Penguin",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 3.6,
	Count = { 22, 40 },
	Spread = 8,
	Roam = 12,
	Length = 0.42,
	Size = { 0.94, 1.06 },
	Speed = { 0.32, 0.7, 1.5 },
	Stride = { 0.34, 0.42, 0.55 },
	Waddle = 0.12,
	Lift = 0.03,
	Feed = { 0.3, 0.45 },
	Lie = 0.035,
	Stay = 300,
	Feeding = 0.25,
	Lying = 0.3,
	Shy = 2.5,
	Reach = 400,
	Slope = 18,
	Variants = { { Share = 0.8 }, { Share = 0.2, Size = 0.55 } },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.024,
		PatternColour = c(0.035, 0.04, 0.052),
		Roughness = 0.62,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Eye" then
				return c(0.012, 0.007, 0.005)
			elseif part == "Leg" then
				local feather = if variant == 2 then c(0.2, 0.2, 0.21) else WHITE:Lerp(BLACK, math.max(behind(out, 0.05), soft(0.1, 0.17, p.Y)))
				return feather:Lerp(c(0.022, 0.02, 0.021), soft(0.085, 0.06, p.Y))
			elseif part == "Horn" then
				-- A stripe of orange along the lower half of the bill.
				return c(0.016, 0.015, 0.018):Lerp(c(0.55, 0.17, 0.05), if variant == 1 then soft(0, -0.5, out.Y) * soft(-0.195, -0.17, p.Z) else 0)
			end
			if variant == 2 then
				-- Down: a black cap and a white face, grey all over, paler in front.
				local down = c(0.36, 0.36, 0.37):Lerp(c(0.22, 0.225, 0.24), behind(out, 0.2))
				if part == "Flipper" then
					return c(0.2, 0.205, 0.22)
				end
				local head = soft(0.90, 0.96, p.Y)
				local face = soft(0.02, -0.035, p.Z) * soft(1.17, 1.12, p.Y)
				return down:Lerp(BLACK:Lerp(WHITE, face), head)
			end
			local back = c(0.085, 0.1, 0.128)
			if part == "Flipper" then
				return c(0.03, 0.035, 0.046):Lerp(WHITE, soft(0.1, -0.5, out.X * math.sign(p.X)) * 0.85)
			end
			-- Belly, black line, back.
			local flank = out.Z + soft(0.25, 0.1, p.Y) * 0.3
			local colour = WHITE:Lerp(c(0.72, 0.58, 0.24), soft(0.66, 0.9, p.Y) * 0.75)
			colour = colour:Lerp(BLACK, soft(-0.14, 0.1, flank))
			colour = colour:Lerp(back:Lerp(c(0.05, 0.058, 0.075), soft(0.5, 0.2, p.Y)), soft(0.28, 0.56, flank))
			-- The hood, with a drop of gold behind the cheek that runs out on the breast.
			local hood = soft(0.93, 0.985, p.Y - 0.35 * math.max(p.Z, 0))
			colour = colour:Lerp(BLACK, hood)
			local side = Vector3.new(0, (p.Y - 0.995) * 0.72, p.Z - 0.02)
			local ear = soft(0.055, 0.03, side.Magnitude) * soft(0.35, 0.6, math.abs(out.X))
			return colour:Lerp(c(0.74, 0.4, 0.05), ear)
		end,
		Marks = function(p: Vector3, out: Vector3, part: string, variant: number): number
			-- Feathers show on the back only: they are too dark for the belly, and the young have down.
			return if variant == 1 and part == "Body" and p.Y < 0.92 then soft(0.35, 0.6, out.Z) * 0.75 elseif part == "Flipper" and variant == 1 then 0.4 else 0
		end,
	},
	Build = function(body: any, level: number, variant: number)
		local sides, blades = ({ 26, 16, 10 })[level], ({ 9, 6, 4 })[level]
		if variant == 1 then
			body.Spine({ Head = 4, Neck = 7, Sides = sides, Rows = {
				{ -0.128, 1.082, 0.012, 0.012, 0.012 },
				{ -0.100, 1.090, 0.036, 0.034, 0.032 },
				{ -0.045, 1.095, 0.056, 0.052, 0.052 },
				{ 0.004, 1.058, 0.058, 0.056, 0.060 },
				{ 0.014, 0.985, 0.068, 0.060, 0.072 },
				{ 0.012, 0.900, 0.102, 0.080, 0.104 },
				{ 0.006, 0.780, 0.150, 0.118, 0.152 },
				{ -0.004, 0.610, 0.176, 0.146, 0.184 },
				{ -0.006, 0.430, 0.184, 0.158, 0.196 },
				{ 0.006, 0.270, 0.166, 0.148, 0.168 },
				{ 0.040, 0.160, 0.110, 0.098, 0.100 },
				{ 0.115, 0.090, 0.052, 0.034, 0.036 },
				{ 0.205, 0.022, 0.020, 0.006, 0.006 },
			} })
			body.Horn({ Rows = {
				{ 0, 1.084, -0.112, 0.015, 0.017 },
				{ 0, 1.082, -0.150, 0.010, 0.012 },
				{ 0, 1.074, -0.185, 0.007, 0.008 },
				{ 0, 1.058, -0.210, 0.002, 0.003 },
			} })
			body.Eyes({ At = Vector3.new(0.047, 1.104, -0.078), Radius = 0.0085 })
			-- {x, y, z, half the thickness, half the depth}: long and flat, held a little off the body.
			body.Horn({ Pair = true, Skin = 0, Part = "Flipper", Sides = blades, Rows = {
				{ 0.128, 0.835, 0.004, 0.022, 0.036 },
				{ 0.178, 0.745, 0.008, 0.019, 0.052 },
				{ 0.208, 0.630, 0.014, 0.014, 0.056 },
				{ 0.218, 0.510, 0.026, 0.010, 0.046 },
				{ 0.214, 0.420, 0.042, 0.005, 0.016 },
			} })
		else
			-- Round, with a large head and no waist.
			body.Spine({ Head = 4, Neck = 7, Sides = sides, Rows = {
				{ -0.150, 1.055, 0.014, 0.014, 0.014 },
				{ -0.115, 1.068, 0.052, 0.050, 0.046 },
				{ -0.045, 1.078, 0.086, 0.080, 0.078 },
				{ 0.012, 1.020, 0.092, 0.086, 0.092 },
				{ 0.018, 0.930, 0.106, 0.090, 0.110 },
				{ 0.014, 0.830, 0.150, 0.118, 0.156 },
				{ 0.006, 0.690, 0.200, 0.160, 0.206 },
				{ -0.004, 0.530, 0.226, 0.186, 0.236 },
				{ -0.006, 0.370, 0.222, 0.186, 0.232 },
				{ 0.008, 0.230, 0.180, 0.158, 0.180 },
				{ 0.045, 0.140, 0.110, 0.100, 0.100 },
				{ 0.120, 0.085, 0.046, 0.032, 0.032 },
				{ 0.175, 0.050, 0.014, 0.008, 0.008 },
			} })
			body.Horn({ Rows = {
				{ 0, 1.060, -0.135, 0.017, 0.018 },
				{ 0, 1.050, -0.180, 0.010, 0.011 },
				{ 0, 1.036, -0.210, 0.003, 0.004 },
			} })
			body.Eyes({ At = Vector3.new(0.070, 1.092, -0.092), Radius = 0.013 })
			body.Horn({ Pair = true, Skin = 0, Part = "Flipper", Sides = blades, Rows = {
				{ 0.176, 0.770, 0.004, 0.026, 0.040 },
				{ 0.236, 0.680, 0.010, 0.022, 0.056 },
				{ 0.268, 0.570, 0.018, 0.016, 0.052 },
				{ 0.276, 0.470, 0.030, 0.006, 0.018 },
			} })
		end
		body.Legs({ Front = false, Knee = 2, Ankle = 3, Rows = {
			{ 0.240, 0.004, 0.044, 0.060, 0.060, 0.062 },
			{ 0.145, 0.034, 0.038, 0.044, 0.042, 0.068 },
			{ 0.052, 0.030, 0.028, 0.030, 0.026, 0.074 },
			{ 0.022, 0.000, 0.040, 0.020, 0.018, 0.083 },
			{ 0.010, -0.035, 0.050, 0.010, 0.010, 0.088 },
			{ 0.000, -0.078, 0.046, 0.005, 0.005, 0.092 },
		} })
	end,
}

-- Knee-high, ink on snow: black head, back and stiff tail, white below, a white ring round the eye. It goes in small
-- troops from one end of the ice to the other, leant forward, with its flippers held out behind.
local Adelie: Kinds.Species = {
	Name = "Ice Adelie Penguin",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 9,
	Count = { 7, 14 },
	Spread = 4.5,
	Roam = 190,
	Length = 0.36,
	Size = { 0.94, 1.08 },
	Speed = { 0.55, 1.1, 2.4 },
	Stride = { 0.25, 0.34, 0.6 },
	Waddle = 0.13,
	Lift = 0.028,
	Feed = { 0.34, 0.5 },
	Lie = 0.02,
	Stay = 25,
	Feeding = 0.2,
	Shy = 3.5,
	Reach = 300,
	Slope = 24,
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.017,
		PatternColour = c(0.05, 0.058, 0.075),
		Roughness = 0.6,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			if part == "Eye" then
				return c(0.01, 0.007, 0.006)
			elseif part == "Ring" then
				return c(0.75, 0.74, 0.7)
			elseif part == "Horn" then
				return c(0.05, 0.022, 0.018)
			elseif part == "Leg" then
				return WHITE:Lerp(BLACK, math.max(behind(out, 0.05), soft(0.07, 0.115, p.Y))):Lerp(c(0.46, 0.27, 0.24), soft(0.05, 0.038, p.Y))
			elseif part == "Flipper" then
				-- White inside, and a white edge behind.
				local inner = soft(0.1, -0.5, out.X * math.sign(p.X)) * 0.9
				return BLACK:Lerp(WHITE, math.max(inner, soft(0.8, 0.97, out.Z)))
			end
			local flank = out.Z + soft(0.16, 0.06, p.Y) * 0.4
			local colour = WHITE:Lerp(BLACK, soft(-0.14, 0.14, flank))
			-- The hood ends in a clean line across the throat.
			return colour:Lerp(BLACK, soft(0.575, 0.603, p.Y))
		end,
		Marks = function(p: Vector3, out: Vector3, part: string): number
			return if part == "Body" and p.Y < 0.6 then soft(0.35, 0.6, out.Z) * 0.55 else 0
		end,
	},
	Build = function(body: any, level: number)
		local blades = ({ 9, 6, 4 })[level]
		body.Spine({ Head = 4, Neck = 7, Sides = ({ 24, 14, 9 })[level], Rows = {
			{ -0.118, 0.652, 0.009, 0.009, 0.009 },
			{ -0.098, 0.660, 0.028, 0.028, 0.026 },
			{ -0.055, 0.668, 0.042, 0.041, 0.040 },
			{ -0.016, 0.642, 0.044, 0.044, 0.044 },
			{ -0.006, 0.590, 0.048, 0.042, 0.050 },
			{ -0.004, 0.530, 0.070, 0.054, 0.070 },
			{ -0.002, 0.440, 0.098, 0.078, 0.096 },
			{ 0.000, 0.330, 0.114, 0.092, 0.116 },
			{ 0.004, 0.225, 0.114, 0.096, 0.116 },
			{ 0.014, 0.134, 0.098, 0.084, 0.094 },
			{ 0.056, 0.082, 0.060, 0.046, 0.050 },
			{ 0.140, 0.044, 0.024, 0.012, 0.012 },
			{ 0.215, 0.010, 0.012, 0.004, 0.004 },
		} })
		body.Horn({ Rows = {
			{ 0, 0.654, -0.106, 0.013, 0.015 },
			{ 0, 0.650, -0.132, 0.008, 0.011 },
			{ 0, 0.640, -0.150, 0.002, 0.004 },
		} })
		if level < 3 then
			body.Ball({ Pair = true, Skin = 0, Part = "Ring", At = Vector3.new(0.0355, 0.676, -0.076), Radius = Vector3.new(0.0065, 0.013, 0.013) })
		end
		body.Eyes({ At = Vector3.new(0.040, 0.676, -0.078), Radius = 0.0068 })
		body.Horn({ Pair = true, Skin = 0, Part = "Flipper", Sides = blades, Rows = {
			{ 0.082, 0.480, 0.000, 0.015, 0.024 },
			{ 0.126, 0.415, 0.010, 0.012, 0.034 },
			{ 0.160, 0.335, 0.028, 0.009, 0.034 },
			{ 0.182, 0.255, 0.054, 0.006, 0.026 },
			{ 0.188, 0.205, 0.074, 0.003, 0.008 },
		} })
		body.Legs({ Front = false, Knee = 2, Ankle = 3, Rows = {
			{ 0.165, 0.002, 0.028, 0.038, 0.038, 0.040 },
			{ 0.098, 0.022, 0.023, 0.026, 0.025, 0.043 },
			{ 0.036, 0.018, 0.016, 0.018, 0.015, 0.047 },
			{ 0.015, 0.000, 0.024, 0.012, 0.011, 0.053 },
			{ 0.007, -0.030, 0.031, 0.007, 0.007, 0.056 },
			{ 0.000, -0.066, 0.028, 0.004, 0.004, 0.059 },
		} })
	end,
}

return { Emperor = Emperor, Adelie = Adelie }
