--!strict
-- The seals that lie on the ice, and the white bear that walks between them.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local soft = require(script.Parent.Soft)

local c = Color3.new

-- A fat grey seal with pale spots and a small head, three metres long. It lies there, breathes, and humps on a little
-- now and then: the rig of a whale, whose beat goes up and down, is just that at a few centimetres.
local Seal: Kinds.Species = {
	Name = "Ice Weddell Seal",
	Rig = "Whale",
	Way = "Herd",
	PerKm2 = 7,
	Count = { 3, 7 },
	Spread = 13,
	Roam = 10,
	Length = 2.7,
	Size = { 0.88, 1.08 },
	Speed = { 0.4, 1, 2 },
	Stride = { 1.25, 1.5, 1.8 },
	Lift = 0.036,
	Lie = 0,
	Stay = 160,
	Lying = 1,
	Shy = 0,
	Reach = 420,
	Slope = 12,
	Variants = { { Share = 0.5 }, { Share = 0.32, Size = 0.94 }, { Share = 0.18, Size = 0.5 } },
	Coat = {
		Pattern = "Spots",
		PatternSize = 0.115,
		PatternColour = c(0.36, 0.34, 0.31),
		Roughness = 0.45,
		Shag = 0.5,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Eye" then
				return c(0.008, 0.006, 0.006)
			end
			local back = if variant == 3 then c(0.2, 0.16, 0.12) else c(0.062, 0.062, 0.068)
			local belly = if variant == 3 then c(0.36, 0.32, 0.26) else c(0.3, 0.285, 0.26)
			if part == "Flipper" then
				return back:Lerp(c(0.03, 0.03, 0.032), 0.5)
			end
			local colour = back:Lerp(belly, soft(0.15, -0.65, out.Y))
			-- A pale muzzle, and black nostrils at its end.
			colour = colour:Lerp(belly, soft(-1.2, -1.32, p.Z) * 0.8)
			return colour:Lerp(c(0.012, 0.011, 0.012), soft(-1.385, -1.41, p.Z) * soft(-0.4, 0, out.Y))
		end,
		Marks = function(p: Vector3, out: Vector3, part: string, variant: number): number
			if part ~= "Body" or variant == 3 then
				return 0
			end
			return soft(0.95, 0.1, out.Y) * soft(-1.2, -0.9, p.Z) * 0.85
		end,
	},
	Build = function(body: any, level: number, variant: number)
		local rows = {
			{ -1.425, 0.165, 0.040, 0.036, 0.036 },
			{ -1.370, 0.175, 0.084, 0.068, 0.076 },
			{ -1.260, 0.190, 0.112, 0.098, 0.116 },
			{ -1.120, 0.200, 0.126, 0.114, 0.146 },
			{ -0.930, 0.222, 0.176, 0.158, 0.206 },
			{ -0.660, 0.268, 0.290, 0.232, 0.262 },
			{ -0.250, 0.298, 0.392, 0.292, 0.300 },
			{ 0.150, 0.286, 0.384, 0.276, 0.288 },
			{ 0.550, 0.226, 0.282, 0.208, 0.230 },
			{ 0.880, 0.150, 0.164, 0.124, 0.150 },
			{ 1.100, 0.100, 0.092, 0.068, 0.090 },
			{ 1.200, 0.082, 0.036, 0.026, 0.030 },
		}
		-- One in three holds its head up and looks about.
		local up: { number } = if variant == 2 then { 0.42, 0.42, 0.40, 0.345, 0.235, 0.07 } else {}
		local back: { number } = if variant == 2 then { 0.215, 0.205, 0.175, 0.14, 0.09, 0.02 } else {}
		for index, more in up do
			rows[index][1] += back[index]
			rows[index][2] += more
		end
		body.Spine({ Head = 4, Neck = 6, Sides = ({ 18, 11, 7 })[level], Rows = rows })
		local eyeUp, eyeBack = up[3] or 0, back[3] or 0
		body.Eyes({ At = Vector3.new(0.092, 0.240 + eyeUp, -1.275 + eyeBack), Radius = 0.024 })
		if level < 3 then
			body.Eyes({ At = Vector3.new(0.022, 0.196 + eyeUp, -1.424 + eyeBack), Radius = 0.010 })
		end
		-- The fore flippers lie flat beside the breast, the hind ones out behind like two leaves.
		body.Horn({ Pair = true, Skin = 0, Part = "Flipper", Rows = {
			{ 0.250, 0.130, -0.640, 0.075, 0.050 },
			{ 0.375, 0.060, -0.560, 0.080, 0.026 },
			{ 0.470, 0.030, -0.430, 0.070, 0.016 },
			{ 0.510, 0.018, -0.300, 0.020, 0.006 },
		} })
		body.Horn({ Pair = true, Skin = 0, Part = "Flipper", Rows = {
			{ 0.040, 0.085, 1.120, 0.044, 0.040 },
			{ 0.090, 0.070, 1.270, 0.056, 0.030 },
			{ 0.140, 0.060, 1.410, 0.088, 0.020 },
			{ 0.165, 0.055, 1.510, 0.070, 0.006 },
		} })
	end,
}

-- The white bear: long neck, low flat head, high rump, feet like plates. Yellower than the snow, so that it is seen.
-- Mostly alone, else a mother with her cub.
local Bear: Kinds.Species = {
	Name = "Ice White Bear",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 1.4,
	Count = { 1, 2 },
	Spread = 6,
	Roam = 260,
	Length = 2.35,
	Size = { 0.92, 1.08 },
	Speed = { 1.15, 2.8, 8 },
	Stride = { 1.45, 2.2, 3.4 },
	Lift = 0.09,
	Feed = { 0.95, -0.35, 0.12 },
	Lie = 0.52,
	Stay = 45,
	Feeding = 0.4,
	Lying = 0.15,
	Shy = 12,
	Reach = 600,
	Slope = 24,
	Variants = { { Share = 0.51 }, { Share = 0.49, Size = 0.48 } },
	Coat = {
		Roughness = 0.92,
		Shag = 2.4,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			local dark = c(0.012, 0.011, 0.012)
			if part == "Eye" or part == "Nose" then
				return dark
			end
			local cream, shade = c(0.57, 0.465, 0.3), c(0.27, 0.195, 0.105)
			if part == "Ear" then
				return cream:Lerp(c(0.16, 0.12, 0.08), soft(0, -0.7, out.Z) * 0.6)
			elseif part == "Leg" then
				local colour = cream:Lerp(shade, soft(0.75, 0.15, p.Y) * 0.4 + soft(0, -0.8, out.X * math.sign(p.X)) * 0.35)
				-- Black claws in front, black soles.
				local toes = if p.Z < 0 then soft(-0.615, -0.655, p.Z) else soft(0.455, 0.42, p.Z)
				return colour:Lerp(c(0.03, 0.026, 0.024), toes * soft(0.05, 0.03, p.Y) * soft(0.4, -0.2, out.Y))
			end
			local colour = cream:Lerp(shade, soft(0.05, -0.85, out.Y) * 0.6)
			colour = colour:Lerp(c(0.64, 0.56, 0.41), soft(0.6, 1, out.Y) * 0.6)
			-- Thin hair on the muzzle lets the dark skin through, and round the eye.
			colour = colour:Lerp(shade, soft(-1.22, -1.4, p.Z) * 0.55)
			local eye = (Vector3.new(math.abs(p.X), p.Y, p.Z) - Vector3.new(0.090, 1.090, -1.225)).Magnitude
			return colour:Lerp(dark, soft(0.045, 0.02, eye) * 0.8)
		end,
	},
	Build = function(body: any, level: number, variant: number)
		local rows = {
			{ -1.415, 0.988, 0.052, 0.044, 0.050 },
			{ -1.365, 0.994, 0.076, 0.060, 0.078 },
			{ -1.265, 1.014, 0.092, 0.076, 0.104 },
			{ -1.150, 1.054, 0.136, 0.106, 0.134 },
			{ -1.010, 1.070, 0.156, 0.122, 0.168 },
			{ -0.840, 1.052, 0.172, 0.150, 0.216 },
			{ -0.660, 1.018, 0.228, 0.208, 0.286 },
			{ -0.430, 0.975, 0.308, 0.290, 0.360 },
			{ -0.100, 0.950, 0.345, 0.300, 0.410 },
			{ 0.260, 0.955, 0.366, 0.335, 0.425 },
			{ 0.560, 0.975, 0.345, 0.350, 0.375 },
			{ 0.790, 0.905, 0.245, 0.270, 0.290 },
			{ 0.920, 0.830, 0.090, 0.120, 0.130 },
		}
		if variant == 2 then
			-- A cub has a round head and no long back.
			for index, row in rows do
				local more = if index < 7 then 1.28 else 1.1
				row[3], row[4], row[5] = row[3] * more, row[4] * more, row[5] * more
			end
		end
		body.Spine({ Head = 5, Neck = 8, Pivot = { 0.92, -0.46 }, Sides = ({ 18, 11, 6 })[level], Rows = rows })
		if level < 3 then
			body.Ball({ At = Vector3.new(0, 1.002, -1.418), Radius = Vector3.new(0.040, 0.030, 0.026), Skin = 1, Part = "Nose" })
		end
		local wide = if variant == 2 then 1.22 else 1
		body.Eyes({ At = Vector3.new(0.090 * wide, 1.090 + 0.075 * (wide - 1), -1.228), Radius = if variant == 2 then 0.02 else 0.0145 })
		body.Ears({ Foot = Vector3.new(0.108 * wide, 1.138 + 0.1 * (wide - 1), -1.020), Tip = Vector3.new(0.146 * wide, 1.244 + 0.18 * (wide - 1), -1.000), Wide = 0.054, Thick = 0.026, Flick = 0.4 })
		-- The upper ends lie deep in the trunk, so that no edge of them comes out at the shoulder.
		body.Legs({ Front = true, Knee = 3, Ankle = 5, Rows = {
			{ 0.960, -0.460, 0.080, 0.170, 0.170, 0.150 },
			{ 0.780, -0.445, 0.116, 0.185, 0.185, 0.188 },
			{ 0.610, -0.420, 0.126, 0.158, 0.152, 0.206 },
			{ 0.360, -0.460, 0.104, 0.116, 0.118, 0.210 },
			{ 0.140, -0.500, 0.096, 0.098, 0.094, 0.208 },
			{ 0.058, -0.550, 0.120, 0.070, 0.056, 0.208 },
			{ 0.004, -0.665, 0.124, 0.024, 0.012, 0.208 },
		} })
		body.Legs({ Front = false, Knee = 3, Ankle = 5, Rows = {
			{ 0.980, 0.540, 0.090, 0.230, 0.200, 0.170 },
			{ 0.760, 0.520, 0.134, 0.235, 0.225, 0.196 },
			{ 0.560, 0.480, 0.136, 0.180, 0.180, 0.208 },
			{ 0.320, 0.550, 0.104, 0.122, 0.116, 0.208 },
			{ 0.130, 0.610, 0.096, 0.094, 0.086, 0.204 },
			{ 0.052, 0.560, 0.112, 0.060, 0.052, 0.204 },
			{ 0.004, 0.410, 0.118, 0.024, 0.012, 0.204 },
		} })
		body.Tail({ Sway = 0.15, Lift = 0, Rows = {
			{ 0.840, 0.900, 0.060, 0.060, 0.060 },
			{ 0.940, 0.830, 0.054, 0.050, 0.050 },
			{ 0.985, 0.740, 0.014, 0.014, 0.014 },
		} })
	end,
}

return { Seal = Seal, Bear = Bear }
