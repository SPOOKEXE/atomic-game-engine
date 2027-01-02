--!strict
-- The black bear of the coast: no hump, the rump higher than the shoulders, a long straight face with a pale muzzle, and
-- tall round ears. One in some of these woods is cream from nose to tail, which is no albino: here it is more than one in
-- three, as only that one is seen from afar under the trees. Alone, or a mother with young.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Fur = require(script.Parent.Parent.PlanetLife.Fur)
local Tones = require(script.Parent.Tones)

local c, soft, uneven, times, far = Color3.new, Tones.Soft, Tones.Uneven, Tones.Times, Tones.Far

local Bear: Kinds.Species = {
	Name = "Rainwood Black Bear",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 70,
	Count = { 1, 3 },
	Spread = 8,
	Roam = 80,
	Length = 1.6,
	Size = { 0.95, 1.1 },
	Speed = { 0.95, 2.4, 11 },
	Stride = { 1.0, 1.7, 3.1 },
	Lift = 0.10,
	Feed = { 0.78, -0.05, 0.18 },
	Lie = 0.26,
	Stay = 65,
	Feeding = 0.55,
	Lying = 0.15,
	Shy = 13,
	Reach = 160,
	Slope = 34,
	Wade = 0.5,
	Variants = { { Share = 0.38, Size = 1.05 }, { Share = 0.36 }, { Share = 0.26, Size = 0.52 } },
	Coat = {
		Roughness = 0.62,
		Shag = 1.8,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Eye" then
				return c(0.016, 0.009, 0.005)
			end
			-- 1 is the cream one, 2 the black one, 3 a cub, black too.
			local cream = variant == 1
			local coat = if cream then c(0.52, 0.405, 0.255) else c(0.020, 0.018, 0.018)
			local shade = if cream then c(0.30, 0.195, 0.100) else c(0.009, 0.008, 0.009)
			local tips = if cream then c(0.64, 0.545, 0.39) else c(0.052, 0.046, 0.044)
			if part == "Ear" then
				return coat:Lerp(shade, soft(0.2, -0.5, out.Z) * 0.6)
			elseif part == "Tail" then
				return coat
			end
			local colour = coat:Lerp(tips, soft(-0.1, 0.8, out.Y) * 0.6)
			colour = colour:Lerp(shade, soft(-0.1, -0.8, out.Y) * 0.65)
			colour = colour:Lerp(shade, uneven(p, 0.17) * 0.45 + (if part == "Leg" then 0.12 else 0))
			if part == "Lock" then
				colour = colour:Lerp(if uneven(p * 9, 0.3) > 0.5 then tips else shade, 0.4)
			elseif part == "Leg" then
				-- Darker feet, and claws before the toes.
				colour = colour:Lerp(shade, soft(0.40, 0.12, p.Y) * 0.6)
				return colour:Lerp(if cream then c(0.10, 0.08, 0.06) else c(0.085, 0.075, 0.065), soft(0.028, 0.014, p.Y) * soft(-0.45, -0.85, out.Z) * 0.8)
			end
			if p.Z < -0.54 then
				-- A tan muzzle on a black face, a rusty one on a cream face, and a black nose.
				local face = if variant == 3 then p.Z - 0.04 else p.Z
				colour = colour:Lerp(if cream then c(0.50, 0.33, 0.18) else c(0.31, 0.190, 0.095), soft(-0.70, -0.765, p.Z) * soft(0.95, 0.5, out.Y + 0.3 * soft(-0.78, -0.68, p.Z)) * 0.92)
				colour = colour:Lerp(shade, soft(0.040, 0.018, far(p, 0.083, 0.804, -0.712)) * (if cream then 0.75 else 0.4))
				colour = colour:Lerp(c(0.012, 0.010, 0.010), soft(-0.834, -0.846, face) * soft(-0.75, -0.3, out.Y))
			elseif variant == 2 then
				-- A white mark on the breast.
				colour = colour:Lerp(c(0.50, 0.44, 0.34), soft(-0.33, -0.38, p.Z) * soft(0.62, 0.59, p.Y - 0.5 * math.abs(p.X)) * soft(0.50, 0.53, p.Y - 0.5 * math.abs(p.X)) * soft(0.075, 0.045, math.abs(p.X)) * soft(-0.1, -0.35, out.Z))
			end
			return colour
		end,
	},
	Build = function(body: any, level: number, variant: number)
		-- A cub has a shorter face on a larger head, and longer legs for its trunk.
		local cub = variant == 3
		local short, big, belly = if cub then 0.04 else 0, if cub then 1.10 else 1, if cub then 0.84 else 1
		local rows = {
			{ -0.862 + short, 0.722, 0.024, 0.022, 0.022 },
			{ -0.848 + short, 0.725, 0.045, 0.038, 0.049 },
			{ -0.792 + short * 0.6, 0.742, 0.056, 0.046, 0.071 },
			{ -0.728, 0.772, 0.082, 0.064, 0.098 },
			{ -0.648, 0.796, 0.132 * big, 0.098 * big, 0.130 * big },
			{ -0.550, 0.786, 0.146 * big, 0.110 * big, 0.146 * big },
			{ -0.455, 0.744, 0.156, 0.134, 0.182 },
			{ -0.360, 0.698, 0.172, 0.166, 0.220 },
			{ -0.250, 0.650, 0.178, 0.205, 0.245 },
			{ -0.060, 0.620, 0.202, 0.212, 0.262 * belly },
			{ 0.180, 0.615, 0.216, 0.222, 0.264 * belly },
			{ 0.400, 0.630, 0.212, 0.236, 0.245 * belly },
			{ 0.560, 0.610, 0.168, 0.205, 0.190 },
			{ 0.662, 0.560, 0.050, 0.085, 0.085 },
		}
		body.Spine({ Rows = rows, Head = 6, Neck = 9, Pivot = { 0.62, -0.26 } })
		body.Legs({ Front = true, Knee = 4, Ankle = 5, Rows = {
			{ 0.700, -0.235, 0.055, 0.140, 0.140, 0.105 },
			{ 0.530, -0.245, 0.085, 0.125, 0.125, 0.128 },
			{ 0.370, -0.262, 0.069, 0.082, 0.086, 0.132 },
			{ 0.185, -0.285, 0.051, 0.057, 0.058, 0.128 },
			{ 0.078, -0.278, 0.052, 0.056, 0.060, 0.126 },
			{ 0.036, -0.300, 0.064, 0.090, 0.064, 0.126 },
			{ 0.000, -0.302, 0.061, 0.104, 0.058, 0.126 },
		} })
		body.Legs({ Front = false, Knee = 4, Ankle = 5, Rows = {
			{ 0.700, 0.405, 0.070, 0.165, 0.155, 0.100 },
			{ 0.525, 0.365, 0.102, 0.165, 0.165, 0.118 },
			{ 0.350, 0.375, 0.076, 0.098, 0.100, 0.130 },
			{ 0.165, 0.452, 0.050, 0.060, 0.060, 0.128 },
			{ 0.072, 0.440, 0.046, 0.054, 0.058, 0.126 },
			{ 0.036, 0.410, 0.060, 0.115, 0.076, 0.126 },
			{ 0.000, 0.408, 0.057, 0.136, 0.066, 0.126 },
		} })
		body.Tail({ Sway = 0.2, Lift = 0.2, Rows = {
			{ 0.600, 0.680, 0.034, 0.028, 0.028 },
			{ 0.668, 0.630, 0.032, 0.026, 0.026 },
			{ 0.685, 0.570, 0.006, 0.006, 0.006 },
		} })
		body.Ears({ Foot = Vector3.new(0.092 * big, 0.856 * (0.9 + 0.1 * big), -0.575), Tip = Vector3.new(0.150 * big, 0.948 * (0.9 + 0.1 * big), -0.562), Wide = 0.060, Thick = 0.030, Flick = 0.4 })
		body.Eyes({ At = Vector3.new(0.0835, 0.804, -0.712) * Vector3.new(if cub then 1.05 else 1, 1, 1), Radius = 0.0125 })
		Fur.Cover(body, rows, { Many = { 460, 0, 0 }, From = 6.2, To = 12.3, Low = -0.95, High = 1, Long = 0.105, Wide = 0.030, Lift = 0.012, Out = 0.004, Fall = 0.45, Seed = 14 })
	end,
}

return Bear
