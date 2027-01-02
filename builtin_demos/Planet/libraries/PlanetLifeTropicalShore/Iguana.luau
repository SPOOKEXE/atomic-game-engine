--!strict
-- A grey-green iguana of a metre and a half, two thirds of it tail, with a row of spines and a flap at the throat. It
-- basks for hours, and eats leaves in between.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local soft = require(script.Parent.Tone).Soft

local c = Color3.new

local Iguana: Kinds.Species = {
	Name = "Shore Iguana",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 130,
	Count = { 1, 3 },
	Spread = 4,
	Roam = 14,
	Length = 0.5,
	Size = { 0.95, 1.35 },
	Speed = { 0.3, 0.9, 3.6 },
	Stride = { 0.24, 0.34, 0.52 },
	Lift = 0.025,
	Feed = { 0.34, 0.1 },
	Lie = 0.035,
	Stay = 70,
	Feeding = 0.3,
	Lying = 0.45,
	Shy = 7,
	Reach = 80,
	Slope = 34,
	Coat = {
		Pattern = "Stripes",
		PatternSize = 0.105,
		PatternColour = c(0.028, 0.030, 0.020),
		Roughness = 0.62,
		Shag = 0,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			local green, grey, dark = c(0.125, 0.150, 0.066), c(0.23, 0.225, 0.165), c(0.030, 0.032, 0.022)
			local rust, pale = c(0.36, 0.145, 0.035), c(0.44, 0.42, 0.30)
			if part == "Eye" then
				return c(0.10, 0.045, 0.01)
			elseif part == "Crest" then
				return grey:Lerp(rust, 0.3)
			elseif part == "Flap" then
				return grey:Lerp(rust, 0.35)
			elseif part == "Leg" then
				-- The colour of the flank at the hip, rusty at the elbow and knee, dark at the toes.
				local out_ = math.abs(p.X)
				return green:Lerp(rust, soft(0.05, 0.11, out_) * 0.24):Lerp(dark, soft(0.05, 0.008, p.Y) * 0.75)
			elseif part == "Tail" then
				return green:Lerp(grey, soft(0.25, 0.6, p.Z))
			end
			-- The head is pale.
			local colour = green:Lerp(grey, soft(-0.12, -0.17, p.Z) * 0.8)
			colour = colour:Lerp(pale, soft(-0.2, -0.8, out.Y) * 0.8)
			-- The large round scale on the jaw.
			local jaw = (Vector3.new(0, p.Y, p.Z) - Vector3.new(0, 0.176, -0.176)).Magnitude
			return colour:Lerp(c(0.55, 0.54, 0.44), soft(0.0145, 0.0105, jaw) * soft(0.3, 0.6, math.abs(out.X)))
		end,
		-- Broad dark rings all down the tail, and bars on the flanks that end over the belly.
		Marks = function(p: Vector3, out: Vector3, part: string): number
			if part == "Tail" then
				return 0.45 + 0.5 * soft(0.25, 0.4, p.Z)
			end
			return if part == "Body" then soft(-0.10, -0.04, p.Z) * soft(-0.4, 0.1, out.Y) * 0.55 else 0
		end,
	},
	Build = function(body: any, level: number)
		body.Spine({
			Rows = {
				{ -0.280, 0.184, 0.011, 0.011, 0.010 },
				{ -0.264, 0.187, 0.022, 0.020, 0.019 },
				{ -0.228, 0.195, 0.029, 0.028, 0.027 },
				{ -0.185, 0.198, 0.036, 0.035, 0.038 },
				{ -0.148, 0.178, 0.032, 0.036, 0.040 },
				{ -0.105, 0.146, 0.036, 0.040, 0.046 },
				{ -0.055, 0.118, 0.046, 0.046, 0.050 },
				{ 0.040, 0.112, 0.062, 0.050, 0.060 },
				{ 0.130, 0.106, 0.056, 0.047, 0.054 },
				{ 0.200, 0.100, 0.039, 0.037, 0.037 },
				{ 0.240, 0.095, 0.027, 0.029, 0.026 },
			},
			Head = 4,
			Neck = 7,
		})
		body.Tail({ Sway = 0.7, Lift = 0, Rows = {
			{ 0.165, 0.103, 0.043, 0.0385, 0.042 },
			{ 0.330, 0.076, 0.026, 0.028, 0.027 },
			{ 0.550, 0.042, 0.014, 0.018, 0.017 },
			{ 0.820, 0.020, 0.009, 0.012, 0.011 },
			{ 1.120, 0.010, 0.003, 0.004, 0.004 },
		} })
		body.Legs({ Front = true, Knee = 3, Ankle = 5, Sprawl = 1, Rows = {
			{ 0.105, -0.070, 0.018, 0.022, 0.022, 0.032 },
			{ 0.102, -0.055, 0.015, 0.018, 0.018, 0.070 },
			{ 0.086, -0.038, 0.012, 0.014, 0.014, 0.100 },
			{ 0.046, -0.058, 0.009, 0.011, 0.011, 0.112 },
			{ 0.012, -0.078, 0.008, 0.010, 0.010, 0.120 },
			{ 0.000, -0.122, 0.006, 0.013, 0.013, 0.138 },
		} })
		body.Legs({ Front = false, Knee = 3, Ankle = 5, Sprawl = 1, Rows = {
			{ 0.096, 0.170, 0.024, 0.030, 0.030, 0.030 },
			{ 0.098, 0.140, 0.021, 0.026, 0.026, 0.080 },
			{ 0.088, 0.112, 0.015, 0.018, 0.018, 0.118 },
			{ 0.048, 0.150, 0.011, 0.013, 0.013, 0.126 },
			{ 0.012, 0.178, 0.008, 0.010, 0.010, 0.132 },
			{ 0.000, 0.108, 0.006, 0.014, 0.014, 0.158 },
		} })
		body.Eyes({ At = Vector3.new(0.0285, 0.206, -0.230), Radius = 0.0068 })
		body.Blade({ Part = "Flap", Thick = 0.003, Rows = {
			{ -0.235, 0.174, 0.168, -0.235 },
			{ -0.195, 0.168, 0.112, -0.210 },
			{ -0.155, 0.150, 0.086, -0.170 },
			{ -0.110, 0.114, 0.092, -0.118 },
		} })
		if level == 1 then
			-- Spines that lean back, longest on the neck.
			for index = 0, 23 do
				local z = -0.185 + index * 0.0172
				local tall = 0.036 * (1 - index / 30)
				local foot = if z < -0.055 then 0.232 - (z + 0.185) * 0.52 else 0.164 - (z + 0.055) * 0.10
				body.Horn({ Part = "Crest", Skin = 0, Sides = 3, Rows = {
					{ 0, foot - 0.008, z, 0.0036, 0.011 },
					{ 0, foot + tall * 0.55, z + tall * 0.4, 0.0024, 0.007 },
					{ 0, foot + tall, z + tall * 0.85, 0.0005, 0.001 },
				} })
			end
		else
			body.Blade({ Part = "Crest", Thick = 0.003, Rows = {
				{ -0.185, 0.228, 0.252, -0.165 },
				{ -0.120, 0.192, 0.224, -0.095 },
				{ -0.050, 0.160, 0.186, -0.030 },
				{ 0.080, 0.150, 0.168, 0.095 },
				{ 0.220, 0.130, 0.138, 0.230 },
			} })
		end
	end,
}

return Iguana
