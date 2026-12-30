--!strict
-- Wild boar: a wedge from a high shoulder to a low rump, a third of it head, on short thin legs. A boar with tusks, sows,
-- and rust-coloured young with cream stripes from neck to tail.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Fur = require(script.Parent.Fur)
local Tones = require(script.Parent.Tones)

local c, soft, uneven, times, far = Color3.new, Tones.Soft, Tones.Uneven, Tones.Times, Tones.Far

local Boar: Kinds.Species = {
	Name = "Temperate Wild Boar",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 22,
	Count = { 5, 9 },
	Spread = 9,
	Roam = 60,
	Length = 1.55,
	Size = { 0.95, 1.1 },
	Speed = { 0.9, 2.6, 9 },
	Stride = { 0.92, 1.7, 3.0 },
	Lift = 0.06,
	Feed = { 0.50, -0.05, 0.06 },
	Lie = 0.3,
	Stay = 70,
	Feeding = 0.75,
	Lying = 0.15,
	Shy = 14,
	Reach = 260,
	Slope = 30,
	Wade = 0.3,
	Variants = { { Share = 0.16, Size = 1.1 }, { Share = 0.4, Size = 0.92 }, { Share = 0.44, Size = 0.42 } },
	Coat = {
		Roughness = 0.94,
		Shag = 2,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local black = c(0.016, 0.014, 0.013)
			if part == "Eye" then
				return c(0.012, 0.007, 0.005)
			elseif part == "Horn" then
				return c(0.56, 0.50, 0.38)
			end
			local young = variant == 3
			local dark = if young then c(0.115, 0.058, 0.028) elseif variant == 1 then c(0.042, 0.033, 0.026) else c(0.066, 0.046, 0.032)
			local warm = if young then c(0.205, 0.108, 0.048) elseif variant == 1 then c(0.105, 0.078, 0.055) else c(0.150, 0.102, 0.064)
			local grizzled = if young then c(0.27, 0.16, 0.08) else c(0.31, 0.245, 0.165)
			local colour = dark:Lerp(warm, uneven(p, 0.13) * 0.65 + 0.35 * soft(-0.3, 0.6, out.Y))
			if part == "Lock" then
				-- Bristles split at their ends, and the split ends are pale.
				colour = colour:Lerp(grizzled, soft(0.35, 1, uneven(p * 9, 0.25)) * 0.8)
			elseif part == "Crest" then
				return dark:Lerp(if young then warm else black, 0.55)
			elseif part == "Leg" then
				return colour:Lerp(black, soft(0.42, 0.22, p.Y) * (if young then 0.35 else 0.9))
			elseif part == "Ear" then
				return times(dark, 0.8):Lerp(warm, soft(0, -0.6, out.Z) * 0.4)
			elseif part == "Tail" then
				return colour:Lerp(black, soft(0.42, 0.34, p.Y))
			end
			colour = colour:Lerp(if young then c(0.30, 0.21, 0.13) else dark, soft(-0.3, -0.8, out.Y) * 0.7)
			if young then
				-- Three cream stripes on each flank, by the height round the trunk.
				local round = math.asin(math.clamp(out.Y, -1, 1))
				local wave = math.sin(round * 6.4 - 0.5 + 0.35 * math.noise(p.Z * 6, p.Y * 3))
				local lies = soft(-0.46, -0.34, p.Z) * soft(0.60, 0.50, p.Z) * soft(-0.75, -0.45, round) * soft(1.52, 1.35, round)
				colour = colour:Lerp(c(0.46, 0.33, 0.18), soft(0.25, 0.85, wave) * lies * 0.85)
				colour = colour:Lerp(times(dark, 0.7), soft(0.0, -0.8, wave) * lies * 0.6)
			end
			if p.Z < -0.5 then
				-- Greyer cheeks, a dark mask to the snout, a bare grey-pink disc.
				local x = math.abs(p.X)
				colour = colour:Lerp(grizzled, soft(-0.52, -0.62, p.Z) * soft(-0.78, -0.68, p.Z) * soft(0.45, -0.25, out.Y) * 0.5)
				colour = colour:Lerp(black, soft(-0.68, -0.80, p.Z) * 0.7)
				colour = colour:Lerp(black, soft(0.045, 0.022, far(p, 0.071, 0.640, -0.655)) * 0.8)
				colour = colour:Lerp(c(0.070, 0.048, 0.042), soft(-0.880, -0.890, p.Z))
				colour = colour:Lerp(black, soft(0.012, 0.007, (Vector3.new(x, p.Y, 0) - Vector3.new(0.017, 0.464, 0)).Magnitude) * soft(-0.885, -0.893, p.Z))
			end
			return colour
		end,
	},
	Build = function(body: any, level: number, variant: number)
		-- A boar is all shoulder, a sow is long and level, and the young are round with a short snout.
		local male, young = variant == 1, variant == 3
		local hump = if male then 1.12 elseif young then 0.82 else 0.94
		local belly = if young then 0.90 elseif male then 0.95 else 1.05
		local short = if young then 0.09 else 0
		local rows = {
			{ -0.898 + short, 0.462, 0.040, 0.038, 0.038 },
			{ -0.886 + short, 0.464, 0.045, 0.044, 0.044 },
			{ -0.855 + short, 0.475, 0.041, 0.047, 0.051 },
			{ -0.765 + short * 0.7, 0.520, 0.052, 0.062, 0.080 },
			{ -0.675 + short * 0.3, 0.570, 0.073, 0.083, 0.112 },
			{ -0.590, 0.610, 0.102, 0.106, 0.142 },
			{ -0.490, 0.640, 0.122, 0.132, 0.165 },
			{ -0.370, 0.655, 0.142, 0.185 * hump, 0.200 },
			{ -0.220, 0.655, 0.160, 0.242 * hump, 0.232 },
			{ -0.050, 0.648, 0.172, 0.248 * hump, 0.240 * belly },
			{ 0.140, 0.636, 0.176, 0.222, 0.235 * belly },
			{ 0.330, 0.620, 0.166, 0.200, 0.195 * belly },
			{ 0.470, 0.595, 0.136, 0.172, 0.165 },
			{ 0.565, 0.560, 0.080, 0.112, 0.118 },
			{ 0.600, 0.540, 0.022, 0.032, 0.036 },
		}
		if young then
			-- Stripes need more points round it, so there are fewer along it.
			for _, index in { 14, 11, 3 } do
				table.remove(rows, index)
			end
		end
		body.Spine({ Rows = rows, Head = if young then 6 else 7, Neck = if young then 8 else 9, Pivot = { 0.60, -0.20 }, Sides = if young then ({ 24, 14, 5 })[level] elseif level == 1 then 12 else nil })
		-- The legs of the young are longer for their size.
		body.Legs({ Front = true, Knee = 4, Ankle = 6, Rows = {
			{ 0.690, -0.200, 0.045, 0.145, 0.140, 0.092 },
			{ 0.530, -0.225, 0.060, 0.092, 0.096, 0.108 },
			{ 0.380, -0.250, 0.038, 0.050, 0.052, 0.108 },
			{ 0.250, -0.266, 0.027, 0.032, 0.030, 0.102 },
			{ 0.150, -0.256, 0.0195, 0.022, 0.024, 0.100 },
			{ 0.075, -0.250, 0.0220, 0.022, 0.028, 0.098 },
			{ 0.036, -0.268, 0.0210, 0.026, 0.023, 0.098 },
			{ 0.000, -0.282, 0.0260, 0.036, 0.026, 0.098 },
		} })
		body.Legs({ Front = false, Knee = 5, Ankle = 7, Rows = {
			{ 0.660, 0.375, 0.050, 0.155, 0.130, 0.080 },
			{ 0.510, 0.350, 0.072, 0.135, 0.130, 0.100 },
			{ 0.385, 0.365, 0.047, 0.068, 0.070, 0.106 },
			{ 0.290, 0.425, 0.028, 0.037, 0.035, 0.102 },
			{ 0.245, 0.447, 0.025, 0.030, 0.033, 0.100 },
			{ 0.150, 0.430, 0.0195, 0.022, 0.025, 0.098 },
			{ 0.072, 0.420, 0.0220, 0.022, 0.028, 0.097 },
			{ 0.034, 0.404, 0.0210, 0.026, 0.023, 0.097 },
			{ 0.000, 0.392, 0.0260, 0.036, 0.026, 0.097 },
		} })
		body.Tail({ Sway = 0.9, Lift = 1.8, Rows = {
			{ 0.580, 0.640, 0.018, 0.018, 0.018 },
			{ 0.622, 0.560, 0.012, 0.012, 0.012 },
			{ 0.632, 0.420, 0.010, 0.010, 0.010 },
			{ 0.636, 0.360, 0.020, 0.020, 0.020 },
			{ 0.638, 0.290, 0.003, 0.003, 0.003 },
		} })
		body.Ears({ Foot = Vector3.new(0.072, 0.735, -0.545), Tip = Vector3.new(0.135, 0.865, -0.510), Wide = 0.046 })
		body.Eyes({ At = Vector3.new(0.0730, 0.640, -0.655), Radius = 0.0125 })
		if young then
			-- Their coat is short, and locks would blur the stripes.
			Fur.Cover(body, rows, { Many = { 90, 0, 0 }, From = 6, To = 11.3, Low = -0.6, High = 1, Long = 0.060, Wide = 0.020, Lift = 0.006, Fall = 0.2, Seed = 4 })
			return
		end
		Fur.Cover(body, rows, { Many = { 410, 110, 0 }, From = 6.6, To = 14.2, Low = -0.85, High = 0.9, Long = 0.125, Wide = 0.024, Lift = 0.016, Out = 0.006, Fall = 0.30, Seed = 11 })
		if level < 3 then
			-- The comb of long bristles, highest over the shoulders.
			local random = Random.new(9)
			local many = if level == 1 then 62 else 26
			for index = 1, many do
				local t = 7 + 5.2 * (index - 0.5) / many
				local row = math.floor(t)
				local a, b, k = rows[row], rows[row + 1], t - row
				local z = a[1] + (b[1] - a[1]) * k
				local top = a[2] + a[4] + (b[2] + b[4] - a[2] - a[4]) * k
				local tall = (if male then 0.115 else 0.075) * (1 - 0.75 * ((index - 0.5) / many) ^ 1.6) * random:NextNumber(0.7, 1.2)
				local x = random:NextNumber(-0.028, 0.028)
				local foot = Vector3.new(x, top - 0.018, z)
				local tip = foot + Vector3.new(x * 0.6, tall, tall * 0.75)
				local wide = Vector3.new(0, 0, if level == 1 then 0.030 else 0.05)
				local out = Vector3.new(if x < 0 then -1 else 1, 0.35, 0).Unit
				for side = -1, 1, 2 do
					local away = Vector3.new(side, 0.35, 0).Unit
					local one, two = body.Point(foot - wide, away, "Crest"), body.Point(foot + wide, away, "Crest")
					local three = body.Point(tip, out, "Lock")
					if side > 0 then
						body.Triangle(one, three, two)
					else
						body.Triangle(one, two, three)
					end
				end
			end
		end
		if level < 3 and male then
			body.Horn({ Pair = true, Sides = 4, Rows = {
				{ 0.042, 0.462, -0.765, 0.011 },
				{ 0.068, 0.492, -0.785, 0.0100 },
				{ 0.076, 0.540, -0.775, 0.002 },
			} })
		end
	end,
}

return Boar
