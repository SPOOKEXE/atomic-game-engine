--!strict
-- Raccoons: a high round back over short legs, a black mask between white brows and a white muzzle, and a thick tail with
-- black rings. Families nose along between the ferns on flat hands. The pale marks are what one sees of them in the shade.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Fur = require(script.Parent.Parent.PlanetLife.Fur)
local Tones = require(script.Parent.Tones)

local c, soft, uneven = Color3.new, Tones.Soft, Tones.Uneven

-- Metres of tail from one black ring to the next.
local RING = 0.050

local Raccoon: Kinds.Species = {
	Name = "Rainwood Raccoon",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 150,
	Count = { 2, 5 },
	Spread = 3.2,
	Roam = 35,
	Length = 0.58,
	Size = { 1.15, 1.4 },
	Speed = { 0.5, 1.4, 5.5 },
	Stride = { 0.36, 0.62, 1.15 },
	Lift = 0.035,
	Feed = { 0.72, -0.1, 0.16 },
	Lie = 0.08,
	Stay = 45,
	Feeding = 0.5,
	Lying = 0.08,
	Shy = 9,
	Reach = 110,
	Slope = 34,
	Wade = 0.1,
	Variants = { { Share = 0.55 }, { Share = 0.45, Size = 0.66 } },
	Coat = {
		Roughness = 0.9,
		Shag = 1.6,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local black, white = c(0.016, 0.014, 0.014), c(0.66, 0.62, 0.55)
			local grey, dark = c(0.235, 0.205, 0.165), c(0.075, 0.062, 0.050)
			if part == "Eye" then
				return c(0.012, 0.009, 0.008)
			elseif part == "Ear" then
				return white:Lerp(dark, soft(-0.3, 0.3, out.Z) * soft(0.350, 0.335, p.Y))
			elseif part == "Tail" then
				-- The last ring is the tip.
				local ring = math.abs(((p.Z - 0.497) / RING) % 1 - 0.5) * 2
				return c(0.36, 0.31, 0.235):Lerp(black, soft(0.42, 0.62, ring) * soft(0.262, 0.275, p.Z))
			end
			local colour = grey:Lerp(dark, uneven(p, 0.07) * 0.45)
			colour = colour:Lerp(dark, soft(0.75, 1, out.Y) * 0.35)
			colour = colour:Lerp(c(0.30, 0.25, 0.19), soft(-0.3, -0.8, out.Y) * 0.7)
			if part == "Lock" then
				return colour:Lerp(if uneven(p * 30, 0.3) > 0.5 then c(0.50, 0.46, 0.39) else dark, 0.55)
			elseif part == "Leg" then
				-- Dark arms, paler hands.
				colour = colour:Lerp(dark, soft(0.150, 0.095, p.Y) * 0.9)
				return colour:Lerp(c(0.26, 0.225, 0.18), soft(0.036, 0.020, p.Y) * 0.7)
			end
			if p.Z < -0.165 then
				-- The face, from the brow down: white, black, white, and the nose. A dark line runs up between the brows.
				local side, up = math.abs(p.X), p.Y - 0.262
				local slant = up + 0.16 * math.max(side - 0.018, 0) - 0.30 * (p.Z + 0.250)
				colour = colour:Lerp(white, soft(0.034, 0.028, slant) * soft(-0.185, -0.205, p.Z) * 0.95)
				colour = colour:Lerp(grey, soft(0.010, 0.004, side) * soft(0.0, 0.010, slant) * 0.8)
				local mask = soft(0.018, 0.012, slant) * soft(-0.020, -0.012, slant) * soft(-0.282, -0.272, p.Z)
				colour = colour:Lerp(black, mask * soft(-0.180, -0.198, p.Z))
				-- Nose and the line up from it.
				colour = colour:Lerp(black, soft(0.009, 0.004, side) * soft(0.2, 0.7, out.Y) * soft(-0.27, -0.28, p.Z) * 0.6)
				colour = colour:Lerp(black, soft(-0.313, -0.319, if variant == 2 then p.Z - 0.012 else p.Z))
			end
			return colour
		end,
	},
	Build = function(body: any, level: number, variant: number)
		local kit = variant == 2
		local short, big = if kit then 0.012 else 0, if kit then 1.12 else 1
		local rows = {
			{ -0.325 + short, 0.226, 0.006, 0.006, 0.006 },
			{ -0.318 + short, 0.228, 0.013, 0.012, 0.012 },
			{ -0.290 + short * 0.6, 0.238, 0.018, 0.018, 0.021 },
			{ -0.262, 0.252, 0.036 * big, 0.026 * big, 0.034 * big },
			{ -0.228, 0.262, 0.056 * big, 0.040 * big, 0.046 * big },
			{ -0.190, 0.265, 0.061 * big, 0.045 * big, 0.050 * big },
			{ -0.145, 0.256, 0.053, 0.049, 0.056 },
			{ -0.080, 0.242, 0.066, 0.064, 0.080 },
			{ 0.020, 0.240, 0.084, 0.086, 0.100 },
			{ 0.120, 0.244, 0.094, 0.096, 0.108 },
			{ 0.200, 0.228, 0.078, 0.080, 0.088 },
			{ 0.255, 0.202, 0.028, 0.034, 0.034 },
		}
		body.Spine({ Rows = rows, Head = 6, Neck = 8, Pivot = { 0.235, -0.065 } })
		body.Legs({ Front = true, Knee = 3, Ankle = 4, Rows = {
			{ 0.250, -0.056, 0.020, 0.050, 0.050, 0.040 },
			{ 0.175, -0.064, 0.027, 0.036, 0.036, 0.052 },
			{ 0.105, -0.084, 0.0175, 0.0195, 0.0205, 0.053 },
			{ 0.036, -0.088, 0.0125, 0.0135, 0.0145, 0.050 },
			{ 0.014, -0.102, 0.0165, 0.0240, 0.0150, 0.050 },
			{ 0.000, -0.102, 0.0165, 0.0310, 0.0130, 0.050 },
		} })
		body.Legs({ Front = false, Knee = 4, Ankle = 5, Rows = {
			{ 0.250, 0.160, 0.024, 0.066, 0.062, 0.044 },
			{ 0.175, 0.140, 0.038, 0.060, 0.058, 0.056 },
			{ 0.108, 0.150, 0.023, 0.030, 0.032, 0.058 },
			{ 0.054, 0.186, 0.0135, 0.0165, 0.0165, 0.055 },
			{ 0.024, 0.178, 0.0145, 0.0190, 0.0190, 0.055 },
			{ 0.011, 0.160, 0.0165, 0.0400, 0.0230, 0.055 },
			{ 0.000, 0.160, 0.0160, 0.0480, 0.0210, 0.055 },
		} })
		-- Rows close enough together that each ring of the tail has its own.
		local tail: { { number } } = {}
		for index = 0, if level == 1 then 10 else 5 do
			local t = index / (if level == 1 then 10 else 5)
			local thick = (0.020 + 0.026 * soft(0, 0.35, t)) * (1 - 0.75 * soft(0.82, 1, t))
			table.insert(tail, { 0.236 + 0.262 * t, 0.226 - 0.105 * t ^ 0.8, thick, thick, thick })
		end
		body.Tail({ Sway = 0.35, Lift = 0.6, Rows = tail })
		body.Ears({ Foot = Vector3.new(0.040, 0.295, -0.196) * Vector3.new(big, 1, 1), Tip = Vector3.new(0.064, 0.352, -0.190) * Vector3.new(big, 1, 1), Wide = 0.024 })
		body.Eyes({ At = Vector3.new(0.0290 * big, 0.2640, -0.2560), Radius = 0.0070 })
		Fur.Cover(body, rows, { Many = { 380, 0, 0 }, From = 6.6, To = 11, Low = -0.9, High = 1, Long = 0.050, Wide = 0.014, Lift = 0.006, Fall = 0.45, Seed = 77 })
	end,
}

return Raccoon
