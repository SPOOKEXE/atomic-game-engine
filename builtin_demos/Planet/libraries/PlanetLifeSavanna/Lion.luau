--!strict
-- A pride of lions: one male with a dark mane, lionesses and cubs. They lie half of the day, and walk on through the grass.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tones = require(script.Parent.Tones)

local c, soft = Color3.new, Tones.Soft

local Lion: Kinds.Species = {
	Name = "Savanna Lion",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 5,
	Count = { 4, 7 },
	Spread = 11,
	Roam = 90,
	Length = 2.0,
	Size = { 1.15, 1.25 },
	Speed = { 1.05, 2.9, 13 },
	Stride = { 1.2, 2.1, 4.4 },
	Lift = 0.08,
	-- It only lowers its head a little.
	Feed = { 0.32, -0.15 },
	Lie = 0.42,
	Stay = 100,
	Feeding = 0.25,
	Lying = 0.4,
	Shy = 8,
	Reach = 300,
	Slope = 24,
	Variants = { { Share = 0.2 }, { Share = 0.55, Size = 0.88 }, { Share = 0.25, Size = 0.48 } },
	Coat = {
		Roughness = 0.93,
		Shag = 0.9,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local dark = c(0.022, 0.016, 0.013)
			if part == "Eye" then
				return c(0.050, 0.022, 0.006)
			end
			-- The mane: tawny round the face, then brown, black on neck and chest. Where it ends, it ends in locks.
			local maned = if part == "Mane" then 1 elseif part == "Body" and variant == 1 then soft(-0.945, -0.905, p.Z) * soft(-0.46, -0.50, p.Z + 0.5 * soft(0.95, 1.15, p.Y) * 0.1) else 0
			local hair = c(0.225, 0.120, 0.050):Lerp(c(0.085, 0.042, 0.021), soft(-0.93, -0.74, p.Z)):Lerp(dark, soft(0.95, 0.70, p.Y) * 0.7)
			hair = Tones.Worn(hair, p, 0.05, 0.55)
			if maned >= 1 then
				return hair
			end
			local sand = if variant == 1 then c(0.255, 0.148, 0.066) elseif variant == 2 then c(0.275, 0.170, 0.084) else c(0.34, 0.225, 0.12)
			local pale = c(0.50, 0.39, 0.26)
			local colour = Tones.Worn(sand, p, 0.2, 0.28)
			colour = colour:Lerp(c(0.145, 0.078, 0.036), soft(0.92, 1.06, p.Y) * soft(-0.75, -0.5, p.Z) * 0.5)
			if part == "Leg" then
				colour = colour:Lerp(pale, soft(0.0, -0.7, out.X * math.sign(p.X)) * soft(0.8, 0.6, p.Y) * 0.3)
				return colour:Lerp(pale, soft(0.10, 0.03, p.Y) * 0.35)
			elseif part == "Ear" then
				-- Black behind.
				return colour:Lerp(dark, soft(-0.1, 0.4, out.Z) * soft(1.16, 1.21, p.Y) * 0.9)
			elseif part == "Tail" then
				return colour:Lerp(dark, soft(0.99, 1.04, p.Z))
			elseif part == "Snout" then
				return c(0.05, 0.030, 0.026)
			end
			colour = colour:Lerp(pale, soft(-0.45, -0.85, out.Y + 0.25 * math.noise(p.Z * 8, p.X * 5, 1.3)) * 0.8)
			if variant == 3 and p.Z > -0.6 then
				-- A cub is spotted.
				colour = colour:Lerp(c(0.17, 0.09, 0.04), soft(0.12, 0.3, math.noise(p.X * 11, p.Y * 11, p.Z * 11)) * 0.7)
			end
			if p.Z < -0.95 then
				-- White chin and lips, a dark line under the eye, a dark nose.
				colour = colour:Lerp(c(0.50, 0.42, 0.32), soft(-1.06, -1.13, p.Z) * soft(-0.05, -0.6, out.Y) * 0.75)
				local side = Vector3.new(math.abs(p.X), p.Y, p.Z)
				colour = colour:Lerp(pale, soft(0.045, 0.025, (side - Vector3.new(0.080, 1.080, -1.085)).Magnitude) * 0.8)
				colour = colour:Lerp(dark, soft(0.034, 0.018, (side - Vector3.new(0.078, 1.110, -1.085)).Magnitude) * 0.85)
			end
			return colour:Lerp(hair, maned)
		end,
	},
	Build = function(body: any, level: number, variant: number)
		-- The mane of the male is part of the skin of his neck.
		local mane = variant == 1
		body.Spine({
			Rows = {
				{ -1.215, 1.022, 0.026, 0.020, 0.040 },
				{ -1.196, 1.026, 0.060, 0.042, 0.076 },
				{ -1.130, 1.046, 0.076, 0.062, 0.104 },
				{ -1.050, 1.085, 0.098, 0.092, 0.140 },
				{ -0.955, 1.100, 0.126, 0.100, 0.160 },
				if mane then { -0.890, 1.080, 0.205, 0.195, 0.255 } else { -0.880, 1.090, 0.120, 0.106, 0.150 },
				if mane then { -0.720, 1.010, 0.215, 0.225, 0.350 } else { -0.720, 1.015, 0.115, 0.125, 0.170 },
				if mane then { -0.540, 0.925, 0.190, 0.205, 0.320 } else { -0.540, 0.925, 0.148, 0.180, 0.245 },
				{ -0.300, 0.870, 0.176, 0.190, 0.275 },
				{ 0.030, 0.845, 0.172, 0.160, 0.225 },
				{ 0.300, 0.860, 0.152, 0.156, 0.190 },
				{ 0.500, 0.835, 0.150, 0.155, 0.200 },
				{ 0.680, 0.790, 0.066, 0.095, 0.115 },
			},
			Head = 6,
			Neck = 8,
			Pivot = { 0.88, -0.50 },
		})
		body.Legs({
			Front = true,
			Knee = 5,
			Ankle = 6,
			Rows = {
				{ 1.000, -0.380, 0.045, 0.080, 0.080, 0.060 },
				{ 0.870, -0.410, 0.066, 0.122, 0.120, 0.112 },
				{ 0.710, -0.430, 0.062, 0.112, 0.116, 0.114 },
				{ 0.530, -0.435, 0.057, 0.078, 0.086, 0.114 },
				{ 0.310, -0.478, 0.047, 0.051, 0.052, 0.114 },
				{ 0.066, -0.500, 0.050, 0.056, 0.050, 0.114 },
				{ 0.026, -0.560, 0.060, 0.078, 0.058, 0.114 },
				{ 0.000, -0.575, 0.060, 0.080, 0.058, 0.114 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 6,
			Ankle = 7,
			Rows = {
				{ 0.940, 0.410, 0.050, 0.090, 0.090, 0.055 },
				{ 0.830, 0.415, 0.070, 0.148, 0.146, 0.090 },
				{ 0.700, 0.415, 0.072, 0.146, 0.148, 0.094 },
				{ 0.560, 0.415, 0.066, 0.112, 0.108, 0.108 },
				{ 0.420, 0.510, 0.043, 0.058, 0.054, 0.110 },
				{ 0.325, 0.580, 0.037, 0.041, 0.046, 0.110 },
				{ 0.062, 0.520, 0.046, 0.052, 0.048, 0.110 },
				{ 0.026, 0.465, 0.056, 0.074, 0.056, 0.110 },
				{ 0.000, 0.448, 0.056, 0.076, 0.056, 0.110 },
			},
		})
		body.Tail({ Rows = {
			{ 0.640, 0.850, 0.036, 0.034, 0.034 },
			{ 0.790, 0.700, 0.025, 0.023, 0.023 },
			{ 0.880, 0.480, 0.018, 0.018, 0.018 },
			{ 1.080, 0.290, 0.036, 0.036, 0.036 },
			{ 1.170, 0.300, 0.004, 0.004, 0.004 },
		} })
		body.Ears({ Foot = Vector3.new(0.082, 1.165, -0.965), Tip = Vector3.new(0.138, 1.255, -0.955), Wide = 0.050, Thick = 0.022 })
		body.Eyes({ At = Vector3.new(0.074, 1.112, -1.090), Radius = 0.0165 })
		if level < 3 then
			-- The nose.
			body.Horn({ Skin = 0, Part = "Snout", Sides = 5, Rows = { { 0, 1.072, -1.175, 0.016, 0.010 }, { 0, 1.040, -1.224, 0.030, 0.018 } } })
		end
		if mane and level < 3 then
			-- Locks that lie on the mane, back and down, and break its edge.
			local many = if level == 1 then 8 else 5
			for ring = 1, 3 do
				local z = ({ -0.900, -0.760, -0.600 })[ring]
				local y, wide, up, down = ({ 1.080, 1.030, 0.955 })[ring], ({ 0.205, 0.216, 0.200 })[ring], ({ 0.195, 0.224, 0.212 })[ring], ({ 0.255, 0.335, 0.340 })[ring]
				for index = 1, many do
					local angle = (index + 0.33 * ring) / many * 2 * math.pi
					local x, high = math.sin(angle), math.cos(angle)
					local own = math.noise(index * 1.73, ring * 3.31, 0.5)
					local long = 0.17 + 0.08 * own + 0.05 * math.max(-high, 0)
					local tall = if high > 0 then up else down
					local foot = Vector3.new(x * wide * 0.90, y + high * tall * 0.90, z)
					local tip = Vector3.new(x * (wide + 0.022), y + high * (tall + 0.030) - long * 0.45, z + long)
					-- Flat, with its broad side out.
					local flat = math.abs(x)
					body.Horn({ Skin = 0, Part = "Mane", Sides = 4, Rows = {
						{ foot.X, foot.Y, foot.Z, 0.085 - 0.060 * flat, 0.025 + 0.060 * flat },
						{ tip.X, tip.Y, tip.Z, 0.010, 0.010 },
					} })
				end
			end
		end
	end,
}

return Lion
