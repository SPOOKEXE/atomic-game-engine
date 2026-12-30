--!strict
-- The brown bear: a hump of muscle over the shoulders that is higher than head and rump, a wide head with a hollow face,
-- small round ears, and thick legs that stand on the whole sole. Alone, or a mother with her young.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tools = require(script.Parent.Tools)

local c, soft = Color3.new, Tools.Soft

local Bear: Kinds.Species = {
	Name = "Boreal Bear",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 7,
	Count = { 1, 3 },
	Spread = 6,
	Roam = 120,
	Length = 2,
	Size = { 0.95, 1.12 },
	Speed = { 1.0, 2.6, 11 },
	Stride = { 1.15, 1.9, 3.5 },
	Lift = 0.11,
	Feed = { 0.62, -0.1, 0.18 },
	Lie = 0.34,
	Stay = 70,
	Feeding = 0.65,
	Lying = 0.2,
	Shy = 14,
	Reach = 380,
	Slope = 32,
	Wade = 0.6,
	Variants = { { Share = 0.4, Size = 1.12 }, { Share = 0.3 }, { Share = 0.3, Size = 0.5 } },
	Coat = {
		Roughness = 0.92,
		Shag = 2.6,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Eye" then
				return c(0.014, 0.008, 0.005)
			end
			local dark = if variant == 2 then c(0.080, 0.042, 0.022) else c(0.042, 0.023, 0.014)
			local coat = if variant == 2 then c(0.205, 0.115, 0.056) elseif variant == 1 then c(0.105, 0.055, 0.028) else c(0.090, 0.048, 0.026)
			local tips = if variant == 2 then c(0.36, 0.245, 0.135) else c(0.235, 0.150, 0.082)
			if part == "Ear" then
				return coat:Lerp(dark, soft(0.2, -0.5, out.Z) * 0.8)
			elseif part == "Tail" then
				return coat
			end
			-- Bleached tips over the hump and along the back, dark below and down the legs.
			local colour = coat:Lerp(tips, soft(0.05, 0.85, out.Y + 0.3 * math.noise(p.Z * 5, p.X * 5, 2.2)) * (0.3 + 0.35 * soft(0.25, -0.2, p.Z)))
			colour = colour:Lerp(dark, soft(-0.15, -0.8, out.Y) * 0.7)
			colour = Tools.Locks(colour, p, 0.17, 0.6)
			if part == "Lock" then
				-- Single locks are lighter or darker than the coat they lie on.
				return colour:Lerp(if math.noise(p.X * 31, p.Y * 31, p.Z * 31) > 0 then tips else dark, 0.28)
			end
			if part == "Leg" then
				colour = colour:Lerp(Tools.Locks(dark, p, 0.10, 0.4), soft(0.62, 0.36, p.Y))
				-- Long pale claws before the toes.
				return colour:Lerp(c(0.20, 0.165, 0.12), soft(0.034, 0.016, p.Y) * soft(-0.45, -0.85, out.Z) * 0.8)
			end
			if p.Z < -0.66 then
				-- The face is lighter towards the muzzle, dark round the eyes, and the nose black.
				colour = colour:Lerp(tips:Lerp(coat, 0.35), soft(-0.86, -1.0, p.Z) * 0.75)
				local eye = (Vector3.new(math.abs(p.X), p.Y, p.Z) - Vector3.new(0.086, 0.850, -0.925)).Magnitude
				colour = colour:Lerp(dark, soft(0.075, 0.03, eye) * 0.75)
				colour = colour:Lerp(c(0.012, 0.010, 0.010), soft(-1.082, -1.096, p.Z) * soft(-0.8, -0.35, out.Y))
			end
			return colour
		end,
	},
	Build = function(body: any, level: number, variant: number)
		-- A cub has a shorter face on a larger head, and no hump to speak of.
		local cub = variant == 3
		local short, big, hump = if cub then 0.06 else 0, if cub then 1.18 else 1, if cub then 0.82 else 1
		local rows = {
			{ -1.112 + short, 0.738, 0.026 * big, 0.020 * big, 0.022 * big },
			{ -1.090 + short, 0.734, 0.052 * big, 0.042 * big, 0.052 * big },
			{ -1.020 + short, 0.742, 0.072 * big, 0.058 * big, 0.088 * big },
			{ -0.955 + short * 0.6, 0.766, 0.092 * big, 0.076 * big, 0.110 * big },
			{ -0.890, 0.812, 0.148 * big, 0.118 * big, 0.142 * big },
			{ -0.790, 0.830, 0.190 * big, 0.136 * big, 0.172 * big },
			{ -0.670, 0.805, 0.196, 0.172, 0.210 },
			{ -0.530, 0.780, 0.212, 0.250, 0.255 },
			{ -0.370, 0.780, 0.242, 0.350 * hump, 0.305 },
			{ -0.200, 0.780, 0.268, 0.385 * hump, 0.325 },
			{ 0.040, 0.755, 0.285, 0.325, 0.325 },
			{ 0.320, 0.750, 0.302, 0.295, 0.325 },
			{ 0.590, 0.750, 0.282, 0.290, 0.290 },
			{ 0.770, 0.715, 0.195, 0.235, 0.230 },
			{ 0.865, 0.660, 0.050, 0.080, 0.090 },
		}
		body.Spine({
			Rows = rows,
			Head = 6,
			Neck = 9,
			Pivot = { 0.72, -0.40 },
		})
		body.Legs({
			Front = true,
			Knee = 4,
			Ankle = 5,
			Rows = {
				{ 0.840, -0.330, 0.070, 0.190, 0.180, 0.140 },
				{ 0.640, -0.345, 0.112, 0.170, 0.170, 0.172 },
				{ 0.440, -0.365, 0.096, 0.122, 0.126, 0.180 },
				{ 0.210, -0.390, 0.076, 0.086, 0.088, 0.174 },
				{ 0.090, -0.385, 0.076, 0.082, 0.088, 0.172 },
				{ 0.045, -0.410, 0.090, 0.125, 0.090, 0.172 },
				{ 0.000, -0.412, 0.086, 0.145, 0.080, 0.172 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 4,
			Ankle = 5,
			Rows = {
				{ 0.840, 0.560, 0.090, 0.225, 0.190, 0.130 },
				{ 0.620, 0.500, 0.135, 0.215, 0.215, 0.155 },
				{ 0.410, 0.500, 0.100, 0.135, 0.140, 0.172 },
				{ 0.190, 0.590, 0.074, 0.088, 0.086, 0.170 },
				{ 0.085, 0.575, 0.066, 0.076, 0.080, 0.168 },
				{ 0.045, 0.540, 0.084, 0.160, 0.105, 0.168 },
				{ 0.000, 0.538, 0.080, 0.190, 0.090, 0.168 },
			},
		})
		body.Tail({ Sway = 0.2, Lift = 0.2, Rows = {
			{ 0.830, 0.760, 0.050, 0.040, 0.040 },
			{ 0.890, 0.690, 0.044, 0.036, 0.036 },
			{ 0.905, 0.620, 0.008, 0.008, 0.008 },
		} })
		if level == 1 then
			Tools.Fur(body, rows, -0.74, 0.70, 300, 0.17)
		end
		local lift = Vector3.new(big, if cub then 1.02 else 1, 1)
		body.Ears({ Foot = Vector3.new(0.112, 0.880, -0.765) * lift, Tip = Vector3.new(0.168, 1.000, -0.760) * lift, Wide = 0.072, Thick = 0.028, Flick = 0.4 })
		body.Eyes({ At = Vector3.new(0.082, 0.846, -0.932) * Vector3.new(big, 1, 1), Radius = 0.0145 })
	end,
}

return Bear
