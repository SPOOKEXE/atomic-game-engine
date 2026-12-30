--!strict
-- The wild goat of dry hills: deep in the chest and short in the leg. The billy is silver-grey with a black stripe over
-- the shoulder, a beard, and horns like sabres that reach back over half his length. Nannies are fawn, with short horns.

local Fur = require(script.Parent.Parent.PlanetLife.Fur)
local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)

local c, soft = Color3.new, Fur.Soft
local BLACK = c()

-- The neck of a billy is thick with hair, that of a kid thin.
local function spine(variant: number): { { number } }
	local n = if variant == 1 then 1.16 elseif variant == 2 then 0.98 else 0.88
	return {
		{ -0.822, 1.002, 0.024, 0.022, 0.026 },
		{ -0.794, 1.014, 0.035, 0.032, 0.038 },
		{ -0.724, 1.054, 0.038, 0.045, 0.052 },
		{ -0.635, 1.112, 0.055, 0.058, 0.074 },
		{ -0.560, 1.126, 0.056, 0.056, 0.084 },
		{ -0.488, 1.040, 0.060 * n, 0.078 * n, 0.096 * n },
		{ -0.420, 0.920, 0.080 * n, 0.105 * n, 0.140 * n },
		{ -0.330, 0.795, 0.110 * n, 0.128 * n, 0.190 },
		{ -0.200, 0.720, 0.146, 0.198, 0.236 },
		{ -0.020, 0.690, 0.164, 0.162, 0.214 },
		{ 0.180, 0.690, 0.166, 0.158, 0.184 },
		{ 0.340, 0.715, 0.144, 0.160, 0.165 },
		{ 0.450, 0.690, 0.134, 0.168, 0.176 },
		{ 0.540, 0.660, 0.092, 0.124, 0.142 },
		{ 0.588, 0.645, 0.034, 0.050, 0.060 },
	}
end

local Goat: Kinds.Species = {
	Name = "Scrub Wild Goat",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 7,
	Count = { 8, 15 },
	Spread = 18,
	Roam = 90,
	Length = 1.3,
	Size = { 1.2, 1.34 },
	Speed = { 0.95, 2.7, 9.5 },
	Stride = { 0.94, 1.7, 3.2 },
	Lift = 0.075,
	Feed = { 1.62, -0.62 },
	Lie = 0.35,
	Stay = 60,
	Feeding = 0.45,
	Lying = 0.2,
	Shy = 20,
	Reach = 390,
	Slope = 38,
	Variants = { { Share = 0.26, Size = 1.08 }, { Share = 0.52, Size = 0.9 }, { Share = 0.22, Size = 0.6 } },
	Coat = {
		Roughness = 0.93,
		Shag = 1.3,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local billy = variant == 1
			local dark, pale = c(0.030, 0.021, 0.016), c(0.54, 0.47, 0.37)
			if part == "Eye" then
				-- Amber.
				return c(0.16, 0.085, 0.02)
			elseif part == "Horn" then
				return Fur.Worn(c(0.105, 0.082, 0.062), p, 0.035, 0.45)
			elseif part == "BeardRoot" or part == "BeardLock" then
				return if billy then c(0.050, 0.034, 0.024) else c(0.20, 0.125, 0.07)
			end
			local back = if billy then c(0.255, 0.205, 0.150) elseif variant == 2 then c(0.300, 0.180, 0.090) else c(0.34, 0.215, 0.12)
			local colour = Fur.Worn(back, p, 0.13, 0.28)
			if part == "Leg" then
				-- Dark down the front as far as the knee, white bands under it, black hooves.
				colour = colour:Lerp(pale, soft(0.0, -0.7, out.X * math.sign(p.X)) * soft(0.62, 0.45, p.Y) * 0.7)
				colour = colour:Lerp(pale, soft(0.33, 0.27, p.Y) * 0.65)
				colour = colour:Lerp(dark, soft(0.15, -0.5, out.Z) * soft(0.52, 0.42, p.Y) * soft(0.06, 0.12, p.Y) * (if billy then 0.92 else 0.7))
				if billy then
					colour = colour:Lerp(dark, soft(0.62, 0.50, p.Y) * soft(0.36, 0.44, p.Y) * soft(0, -0.1, p.Z) * 0.6)
				end
				return colour:Lerp(c(0.022, 0.018, 0.016), soft(0.050, 0.036, p.Y))
			elseif part == "Tail" then
				return dark:Lerp(back, 0.12)
			elseif part == "Ear" then
				return colour:Lerp(pale, soft(0.1, -0.5, out.Z) * 0.5)
			end
			local trunk = soft(-0.42, -0.26, p.Z)
			-- White below, with a dark line along the flank over it.
			local edge = 0.545 + 0.02 * math.noise(p.Z * 8, 2.1)
			colour = colour:Lerp(pale, soft(edge + 0.02, edge - 0.03, p.Y) * trunk * soft(0.52, 0.42, p.Z))
			local flank = soft(0.034, 0.014, math.abs(p.Y - edge - 0.012)) * soft(-0.16, -0.08, p.Z) * soft(0.36, 0.24, p.Z)
			colour = colour:Lerp(dark, flank * (if billy then 0.85 else 0.45))
			-- The black line of the spine, and the stripe that comes down from it before the shoulder to the breast.
			local along = soft(0.036, 0.016, math.abs(p.X)) * soft(0.3, 0.7, out.Y) * soft(-0.46, -0.38, p.Z)
			colour = colour:Lerp(dark, along * (if billy then 0.95 else 0.7))
			if billy then
				local line = -0.235 - 0.30 * math.max(0.82 - p.Y, 0) ^ 1.1 + 0.012 * math.noise(p.Y * 22, 7.1)
				local wide = 0.030 + 0.06 * soft(0.85, 0.55, p.Y)
				colour = colour:Lerp(dark, soft(wide + 0.022, wide - 0.012, math.abs(p.Z - line)) * soft(0.98, 0.90, p.Y) * 0.93)
			end
			if part == "Lock" then
				return colour:Lerp(pale, 0.16)
			elseif part == "Root" then
				return BLACK:Lerp(colour, 0.70)
			end
			if p.Z < -0.48 and p.Y > 0.86 then
				-- A dark face with a pale ring round the eye, pale lips.
				local face = soft(-0.52, -0.62, p.Z)
				colour = colour:Lerp(if billy then c(0.075, 0.050, 0.035) else c(0.19, 0.105, 0.052), face * soft(-0.2, 0.7, out.Y) * 0.85)
				local side = Vector3.new(math.abs(p.X), p.Y, p.Z)
				colour = colour:Lerp(pale, soft(0.040, 0.022, (side - Vector3.new(0.052, 1.124, -0.640)).Magnitude) * 0.45)
				colour = colour:Lerp(pale, soft(-0.765, -0.800, p.Z) * soft(0.2, -0.3, out.Y) * 0.8)
				colour = colour:Lerp(dark, soft(-0.800, -0.818, p.Z) * soft(-0.4, 0.1, out.Y))
			end
			return colour
		end,
	},
	Build = function(body: any, level: number, variant: number)
		local rows = spine(variant)
		body.Spine({ Sides = ({ 13, 8, 5 })[level], Rows = rows, Head = 5, Neck = 8, Pivot = { 0.68, -0.27 } })
		body.Legs({ Front = true, Knee = 5, Ankle = 7, Rows = {
			{ 0.810, -0.190, 0.038, 0.056, 0.056, 0.044 },
			{ 0.695, -0.212, 0.052, 0.088, 0.086, 0.090 },
			{ 0.585, -0.232, 0.048, 0.080, 0.080, 0.092 },
			{ 0.460, -0.254, 0.035, 0.048, 0.054, 0.085 },
			{ 0.340, -0.268, 0.028, 0.032, 0.029, 0.078 },
			{ 0.230, -0.255, 0.0190, 0.020, 0.024, 0.075 },
			{ 0.110, -0.250, 0.0215, 0.021, 0.027, 0.073 },
			{ 0.050, -0.270, 0.0190, 0.022, 0.022, 0.073 },
			{ 0.000, -0.286, 0.0270, 0.037, 0.027, 0.073 },
		} })
		body.Legs({ Front = false, Knee = 6, Ankle = 8, Rows = {
			{ 0.800, 0.355, 0.046, 0.070, 0.070, 0.048 },
			{ 0.690, 0.348, 0.058, 0.124, 0.120, 0.088 },
			{ 0.585, 0.344, 0.056, 0.114, 0.114, 0.091 },
			{ 0.485, 0.350, 0.045, 0.074, 0.074, 0.085 },
			{ 0.388, 0.398, 0.029, 0.038, 0.033, 0.083 },
			{ 0.332, 0.430, 0.0255, 0.027, 0.031, 0.080 },
			{ 0.215, 0.412, 0.0190, 0.020, 0.024, 0.077 },
			{ 0.110, 0.398, 0.0215, 0.021, 0.027, 0.075 },
			{ 0.050, 0.375, 0.0190, 0.022, 0.022, 0.075 },
			{ 0.000, 0.358, 0.0270, 0.037, 0.027, 0.075 },
		} })
		-- Short and half raised.
		body.Tail({ Sway = 0.7, Lift = 0.4, Rows = {
			{ 0.550, 0.750, 0.024, 0.016, 0.016 },
			{ 0.615, 0.748, 0.026, 0.014, 0.014 },
			{ 0.675, 0.700, 0.006, 0.005, 0.005 },
		} })
		body.Ears({ Foot = Vector3.new(0.046, 1.150, -0.560), Tip = Vector3.new(0.150, 1.160, -0.520), Wide = 0.027 })
		body.Eyes({ At = Vector3.new(0.0500, 1.126, -0.640), Radius = 0.0145 })
		if variant == 1 then
			body.Horn({ Pair = true, Sides = ({ 6, 5, 3 })[level], Rows = {
				{ 0.027, 1.150, -0.600, 0.024, 0.040 },
				{ 0.036, 1.300, -0.600, 0.0225, 0.038 },
				{ 0.058, 1.450, -0.545, 0.0200, 0.034 },
				{ 0.090, 1.560, -0.430, 0.0175, 0.029 },
				{ 0.122, 1.605, -0.280, 0.0145, 0.023 },
				{ 0.142, 1.580, -0.130, 0.0110, 0.017 },
				{ 0.145, 1.510, -0.010, 0.0030, 0.005 },
			} })
		elseif variant == 2 then
			body.Horn({ Pair = true, Sides = ({ 7, 4, 3 })[level], Rows = {
				{ 0.024, 1.155, -0.595, 0.014, 0.019 },
				{ 0.034, 1.265, -0.570, 0.011, 0.015 },
				{ 0.046, 1.345, -0.490, 0.003, 0.004 },
			} })
		end
		if variant < 3 then
			-- The beard.
			local random = Random.new(3)
			local many = if variant == 1 then ({ 22, 10, 4 })[level] else ({ 9, 0, 0 })[level]
			local long = if variant == 1 then 0.20 else 0.085
			for index = 1, many do
				local t = (index - 0.5) / many
				local side = if index % 2 == 0 then 1 else -1
				local root = Vector3.new(side * 0.014 * random:NextNumber(0.3, 1.2), 1.003 + 0.045 * t, -0.755 + 0.110 * t)
				local tip = root + Vector3.new(side * 0.006, -long * random:NextNumber(0.7, 1.1), 0.05 * random:NextNumber(0.4, 1.4))
				Fur.Lock(body, root, tip, Vector3.new(side, 0, 0.1).Unit, 0.026 * math.sqrt(26 / math.max(many, 9)), true, "Beard")
			end
		end
		-- The coat is short on the trunk, long over neck, breast and withers.
		Fur.Cover(body, rows, {
			Many = { if variant == 1 then 126 else 130, if variant == 1 then 60 else 0, 0 },
			From = 5.7, To = 9.2, Low = -1, High = 0.98, Long = if variant == 1 then 0.115 else 0.080, Wide = 0.028,
			Lift = 0.010, Fall = 0.75, Seed = 22,
		})
	end,
}

return Goat
