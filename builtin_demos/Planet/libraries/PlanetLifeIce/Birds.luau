--!strict
-- What flies over the ice: brown skuas that come down beside the penguins, and white petrels in a loose cloud.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local soft = require(script.Parent.Soft)

local c = Color3.new

-- A heavy brown gull with a hooked bill and a white flash in each wing, the one dark bird on all that white.
local Skua: Kinds.Species = {
	Name = "Ice Skua",
	Rig = "Bird",
	Way = "Flock",
	PerKm2 = 9,
	Count = { 1, 4 },
	Spread = 9,
	Roam = 150,
	Length = 0.5,
	Size = { 1.05, 1.2 },
	Speed = { 0.45, 0.9, 1.8 },
	Stride = { 0.27, 0.4, 0.6 },
	Lift = 0.035,
	Feed = { 0.8, -0.25, 0.47 },
	Lie = 0.1,
	Stay = 50,
	Feeding = 0.35,
	Lying = 0.2,
	Shy = 10,
	Reach = 260,
	Slope = 25,
	Air = { Height = { 6, 16 }, Speed = 10, Beat = 2.6 },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.034,
		PatternColour = c(0.15, 0.112, 0.074),
		Roughness = 0.75,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			local brown, dark = c(0.056, 0.038, 0.025), c(0.018, 0.014, 0.012)
			if part == "Horn" or part == "Eye" then
				return c(0.012, 0.011, 0.012)
			elseif part == "Leg" then
				return brown:Lerp(c(0.016, 0.015, 0.016), soft(0.125, 0.11, p.Y))
			elseif part == "Wing" or part == "Far wing" then
				local x = math.abs(p.X)
				local colour = brown:Lerp(dark, math.max(soft(0.02, 0.06, p.Z), soft(0.28, 0.36, x)))
				-- White at the roots of the long feathers. The few points of the far mesh would make half a wing of it.
				local much = if part == "Wing" then 1 else 0.35
				return colour:Lerp(c(0.62, 0.6, 0.55), much * soft(0.335, 0.365, x) * soft(0.445, 0.41, x) * soft(-0.06, -0.03, p.Z))
			elseif part == "Tail" then
				return dark
			end
			-- Paler about the neck and below, with a dark cap.
			local colour = brown:Lerp(c(0.125, 0.087, 0.052), soft(-0.06, -0.12, p.Z) * 0.7 + soft(0.2, -0.7, out.Y) * 0.35)
			return colour:Lerp(dark, soft(0.31, 0.335, p.Y) * 0.8)
		end,
		Marks = function(p: Vector3, _out: Vector3, part: string): number
			return if part == "Body" then soft(0.33, 0.27, p.Y) * 0.6 elseif part == "Wing" then 0.35 else 0
		end,
	},
	Build = function(body: any, level: number)
		body.Spine({ Head = 4, Neck = 6, Sides = ({ 14, 9, 5 })[level], Rows = {
			{ -0.232, 0.302, 0.012, 0.011, 0.011 },
			{ -0.212, 0.307, 0.026, 0.025, 0.024 },
			{ -0.172, 0.312, 0.036, 0.034, 0.035 },
			{ -0.134, 0.290, 0.038, 0.036, 0.042 },
			{ -0.098, 0.255, 0.052, 0.044, 0.056 },
			{ -0.035, 0.224, 0.074, 0.058, 0.074 },
			{ 0.050, 0.208, 0.080, 0.060, 0.074 },
			{ 0.130, 0.202, 0.062, 0.048, 0.054 },
			{ 0.200, 0.200, 0.034, 0.025, 0.028 },
			{ 0.240, 0.200, 0.010, 0.008, 0.008 },
		} })
		body.Horn({ Rows = {
			{ 0, 0.303, -0.222, 0.011, 0.014 },
			{ 0, 0.301, -0.252, 0.009, 0.012 },
			{ 0, 0.295, -0.274, 0.006, 0.009 },
			{ 0, 0.281, -0.284, 0.002, 0.003 },
		} })
		body.Eyes({ At = Vector3.new(0.029, 0.318, -0.196), Radius = 0.006 })
		body.Legs({ Front = false, Knee = 3, Ankle = 5, Rows = {
			{ 0.185, 0.020, 0.024, 0.034, 0.034, 0.034 },
			{ 0.140, 0.034, 0.014, 0.018, 0.018, 0.035 },
			{ 0.108, 0.046, 0.007, 0.008, 0.008, 0.036 },
			{ 0.055, 0.030, 0.006, 0.006, 0.006, 0.036 },
			{ 0.016, 0.018, 0.007, 0.007, 0.007, 0.036 },
			{ 0.007, -0.010, 0.017, 0.005, 0.006, 0.036 },
			{ 0.000, -0.052, 0.024, 0.003, 0.003, 0.036 },
		} })
		body.Tail({ Sway = 0.2, Rows = {
			{ 0.180, 0.203, 0.036, 0.016, 0.016 },
			{ 0.260, 0.198, 0.044, 0.007, 0.007 },
			{ 0.335, 0.194, 0.042, 0.002, 0.002 },
		} })
		body.Wings({
			Part = if level < 3 then "Wing" else "Far wing",
			Shoulder = Vector3.new(0.046, 0.248, -0.055),
			Elbow = { 0.175, 0.000 },
			Wrist = { 0.310, -0.055 },
			Tip = 0.640,
			Rows = {
				{ 0.0, -0.075, 0.070, 0.014 },
				{ 0.5, -0.055, 0.094, 0.014 },
				{ 1.0, -0.036, 0.106, 0.012 },
				{ 1.5, -0.064, 0.104, 0.010 },
				{ 2.0, -0.095, 0.088, 0.008 },
				{ 2.4, -0.078, 0.078, 0.006 },
				{ 2.8, -0.020, 0.074, 0.004 },
				{ 3.0, 0.050, 0.078, 0.002 },
			},
		})
	end,
}

-- As big as a dove and white all over, but for a black bill, black eyes and grey feet. It never comes down.
local Petrel: Kinds.Species = {
	Name = "Ice Snow Petrel",
	Rig = "Bird",
	Way = "Wing",
	PerKm2 = 4,
	Count = { 5, 11 },
	Spread = 13,
	Roam = 110,
	Length = 0.36,
	Size = { 1, 1.15 },
	Speed = { 0.3, 0.6, 1.2 },
	Stride = { 0.14, 0.2, 0.3 },
	Lift = 0.02,
	Shy = 0,
	Reach = 380,
	Air = { Height = { 5, 19 }, Speed = 9, Beat = 4.2, Wedge = false },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.026,
		PatternColour = c(0.42, 0.44, 0.48),
		Roughness = 0.8,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			if part == "Horn" or part == "Eye" then
				return c(0.012, 0.012, 0.014)
			elseif part == "Leg" then
				return c(0.05, 0.055, 0.07)
			end
			local white = c(0.72, 0.72, 0.7)
			-- A dark smudge before the eye, and wings a little grey at the edge.
			if part == "Body" then
				local far = (Vector3.new(math.abs(p.X), p.Y, p.Z) - Vector3.new(0.018, 0.149, -0.142)).Magnitude
				return white:Lerp(c(0.05, 0.05, 0.06), soft(0.02, 0.008, far) * 0.8)
			end
			return white:Lerp(c(0.42, 0.45, 0.5), soft(0.03, 0.06, p.Z) * 0.6)
		end,
		Marks = function(p: Vector3, _out: Vector3, part: string): number
			return if part == "Leg" then 0 elseif part == "Body" then soft(-0.1, -0.05, p.Z) * 0.35 else 0.5
		end,
	},
	Build = function(body: any, level: number)
		body.Spine({ Head = 4, Neck = 6, Sides = ({ 12, 8, 5 })[level], Rows = {
			{ -0.168, 0.143, 0.007, 0.007, 0.007 },
			{ -0.152, 0.146, 0.018, 0.017, 0.016 },
			{ -0.124, 0.147, 0.025, 0.024, 0.024 },
			{ -0.096, 0.138, 0.027, 0.025, 0.028 },
			{ -0.068, 0.126, 0.034, 0.030, 0.036 },
			{ -0.020, 0.114, 0.044, 0.036, 0.044 },
			{ 0.040, 0.108, 0.044, 0.034, 0.041 },
			{ 0.095, 0.107, 0.031, 0.024, 0.027 },
			{ 0.140, 0.108, 0.010, 0.008, 0.008 },
		} })
		body.Horn({ Rows = {
			{ 0, 0.144, -0.160, 0.007, 0.009 },
			{ 0, 0.142, -0.178, 0.005, 0.007 },
			{ 0, 0.135, -0.192, 0.002, 0.002 },
		} })
		body.Eyes({ At = Vector3.new(0.021, 0.151, -0.136), Radius = 0.0052 })
		body.Legs({ Front = false, Knee = 2, Ankle = 3, Rows = {
			{ 0.090, 0.030, 0.010, 0.014, 0.014, 0.018 },
			{ 0.050, 0.040, 0.004, 0.005, 0.005, 0.018 },
			{ 0.010, 0.020, 0.004, 0.004, 0.004, 0.018 },
			{ 0.000, -0.020, 0.012, 0.002, 0.002, 0.018 },
		} })
		body.Tail({ Sway = 0.2, Rows = {
			{ 0.105, 0.110, 0.022, 0.010, 0.010 },
			{ 0.160, 0.110, 0.029, 0.005, 0.005 },
			{ 0.205, 0.110, 0.027, 0.002, 0.002 },
		} })
		body.Wings({
			Shoulder = Vector3.new(0.026, 0.130, -0.045),
			Elbow = { 0.110, -0.010 },
			Wrist = { 0.200, -0.045 },
			Tip = 0.440,
			Rows = {
				{ 0.0, -0.058, 0.036, 0.009 },
				{ 0.5, -0.044, 0.048, 0.009 },
				{ 1.0, -0.032, 0.054, 0.008 },
				{ 1.5, -0.052, 0.050, 0.007 },
				{ 2.0, -0.070, 0.040, 0.005 },
				{ 2.4, -0.056, 0.038, 0.004 },
				{ 2.8, -0.014, 0.044, 0.003 },
				{ 3.0, 0.034, 0.050, 0.001 },
			},
		})
	end,
}

return { Skua = Skua, Petrel = Petrel }
