--!strict
-- The musk ox: a dark cloak of hair that hangs to the shins, a hump over the shoulders, a head carried low, and horns
-- that lie over the brow like parted hair, go down past the eyes and turn up at their ends. Bull, cow and calf,
-- a third larger than those of the Earth, to stand over the birches.

local Fur = require(script.Parent.Parent.PlanetLife.Fur)
local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)

local c, soft = Color3.new, Fur.Soft

local MuskOx: Kinds.Species = {
	Name = "Tundra Musk Ox",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 6,
	Count = { 6, 12 },
	Spread = 17,
	Roam = 60,
	Length = 2.2,
	Size = { 1.34, 1.5 },
	Speed = { 0.8, 2.6, 8 },
	Stride = { 1.15, 1.8, 3.0 },
	Lift = 0.09,
	Feed = { 0.78, 0.05, 0.03 },
	Lie = 0.36,
	Stay = 120,
	Feeding = 0.35,
	Lying = 0.08,
	Shy = 14,
	Reach = 420,
	Slope = 24,
	Variants = { { Share = 0.3 }, { Share = 0.5, Size = 0.86 }, { Share = 0.2, Size = 0.52 } },
	Coat = {
		Roughness = 0.94,
		Shag = 2.6,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Horn" then
				-- Pale boss, straw along the bow, black ends.
				local x = math.abs(p.X)
				return c(0.36, 0.29, 0.19):Lerp(c(0.42, 0.35, 0.245), soft(0.10, 0.19, x)):Lerp(c(0.03, 0.025, 0.02), soft(0.215, 0.270, x))
			elseif part == "Eye" then
				return c(0.012, 0.008, 0.005)
			end
			local dark, warm = c(0.066, 0.044, 0.031), c(0.120, 0.076, 0.047)
			local straw = c(0.34, 0.255, 0.155)
			if variant == 3 then
				dark, warm, straw = c(0.070, 0.045, 0.030), c(0.125, 0.082, 0.052), c(0.22, 0.16, 0.10)
			end
			if part == "Leg" then
				-- Pale stockings under the cloak, black hooves.
				local colour = dark:Lerp(c(0.245, 0.190, 0.130), soft(0.44, 0.30, p.Y))
				colour = Fur.Worn(colour, p, 0.1, 0.35)
				return colour:Lerp(c(0.02, 0.017, 0.015), soft(0.065, 0.045, p.Y))
			elseif part == "Ear" then
				return warm
			end
			-- Dark at the hem and the shoulders, browner over the hump.
			local colour = dark:Lerp(warm, soft(0.55, 1.15, p.Y))
			-- The straw saddle behind the hump, which is what one sees first.
			local ragged = 0.10 * math.noise(p.X * 7, p.Y * 6, p.Z * 7)
			local saddle = soft(-0.12, 0.10, p.Z + ragged) * soft(0.62, 0.36, p.Z + ragged) * soft(0.94, 1.10, p.Y + ragged)
			colour = colour:Lerp(straw, saddle * 0.85)
			colour = Fur.Worn(colour, p, 0.24, 0.5)
			if part == "Lock" then
				return colour:Lerp(straw, 0.10 + 0.14 * math.max(math.noise(p.X * 19, p.Y * 19, p.Z * 19), 0))
			elseif part == "Root" then
				return colour:Lerp(c(0.018, 0.013, 0.010), 0.4)
			end
			if p.Z < -0.9 then
				-- White lips and a pale ring over them, a black nose.
				colour = colour:Lerp(c(0.42, 0.37, 0.30), soft(-1.135, -1.19, p.Z + 0.02 * out.Y) * 0.85)
				colour = colour:Lerp(c(0.018, 0.015, 0.014), soft(-1.205, -1.222, p.Z) * soft(-0.4, 0.1, out.Y))
			end
			return colour
		end,
	},
	Build = function(body: any, level: number, variant: number)
		local calf = variant == 3
		-- The hump of a bull, and the skirt that a calf has not grown yet.
		local hump = if variant == 1 then 1 elseif calf then 0.84 else 0.94
		local hem = if calf then 0.74 else 1
		local rows = {
			{ -1.235, 0.640, 0.046, 0.040, 0.046 },
			{ -1.205, 0.668, 0.084, 0.076, 0.082 },
			{ -1.110, 0.745, 0.096, 0.094, 0.120 },
			{ -0.990, 0.850, 0.112, 0.112, 0.160 },
			{ -0.860, 0.935, 0.128, 0.130, 0.235 },
			{ -0.720, 0.975, 0.170, 0.190, 0.330 * hem },
			{ -0.540, 0.965, 0.235, 0.310 * hump, 0.430 * hem },
			{ -0.340, 0.950, 0.300, 0.410 * hump, 0.490 * hem },
			{ -0.080, 0.920, 0.325, 0.365 * hump, 0.490 * hem },
			{ 0.220, 0.890, 0.325, 0.335, 0.470 * hem },
			{ 0.500, 0.870, 0.310, 0.345, 0.440 * hem },
			{ 0.740, 0.830, 0.265, 0.320, 0.400 * hem },
			{ 0.900, 0.790, 0.170, 0.230, 0.320 * hem },
			{ 0.970, 0.760, 0.050, 0.090, 0.130 },
		}
		body.Spine({ Rows = rows, Head = 5, Neck = 8, Pivot = { 0.86, -0.42 }, Sides = ({ 12, 8, 5 })[level] })
		body.Legs({
			Front = true,
			Knee = 4,
			Ankle = 6,
			Rows = {
				{ 0.850, -0.330, 0.060, 0.110, 0.110, 0.110 },
				{ 0.620, -0.360, 0.078, 0.105, 0.105, 0.170 },
				{ 0.440, -0.385, 0.066, 0.074, 0.076, 0.175 },
				{ 0.340, -0.395, 0.056, 0.062, 0.058, 0.172 },
				{ 0.200, -0.380, 0.043, 0.044, 0.050, 0.168 },
				{ 0.105, -0.378, 0.047, 0.049, 0.056, 0.166 },
				{ 0.052, -0.400, 0.046, 0.056, 0.048, 0.166 },
				{ 0.000, -0.412, 0.064, 0.082, 0.052, 0.166 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 4,
			Ankle = 6,
			Rows = {
				{ 0.850, 0.560, 0.070, 0.130, 0.130, 0.110 },
				{ 0.620, 0.530, 0.088, 0.135, 0.135, 0.165 },
				{ 0.470, 0.560, 0.066, 0.086, 0.086, 0.170 },
				{ 0.380, 0.605, 0.053, 0.060, 0.060, 0.166 },
				{ 0.220, 0.582, 0.043, 0.046, 0.052, 0.162 },
				{ 0.105, 0.566, 0.047, 0.049, 0.056, 0.160 },
				{ 0.052, 0.542, 0.046, 0.056, 0.048, 0.160 },
				{ 0.000, 0.530, 0.063, 0.082, 0.052, 0.160 },
			},
		})
		-- Shorter hair over hump and back, longer down the flanks, and the hem that swings over the shins.
		local long = if calf then 0.6 else 1
		Fur.Hang(body, rows, { Many = { 200, 70, 24 }, From = -0.70, To = 0.92, Low = 0.15, High = 0.98, Long = 0.24 * long, Wide = 0.085, Lift = 0.05, Back = 0.45 })
		Fur.Hang(body, rows, { Many = { 205, 72, 30 }, From = -0.82, To = 0.94, Low = -0.55, High = 0.25, Long = 0.36 * long, Wide = 0.100, Lift = 0.035, Back = 0.12, Floor = 0.30 })
		Fur.Hang(body, rows, { Many = { 74, 36, 14 }, From = -0.86, To = 0.90, Low = -0.94, High = -0.5, Long = 0.30 * long, Wide = 0.110, Lift = 0.02, Back = 0.05, Floor = 0.27, Both = true })
		body.Ears({ Foot = Vector3.new(0.115, 0.985, -0.850), Tip = Vector3.new(0.235, 0.965, -0.790), Wide = 0.036 })
		body.Eyes({ At = Vector3.new(0.105, 0.895, -0.985), Radius = 0.018 })
		if not calf then
			local thick = if variant == 1 then 1 else 0.62
			body.Horn({ Pair = true, Sides = if level == 1 then 7 elseif level == 2 then 5 else 3, Rows = {
				{ 0.012, 1.040, -0.930, 0.050 * thick, 0.050 * thick },
				{ 0.080, 1.045, -0.935, 0.066 * thick, 0.060 * thick },
				{ 0.150, 0.985, -0.950, 0.050 * thick, 0.048 * thick },
				{ 0.190, 0.870, -0.975, 0.034, 0.034 },
				{ 0.215, 0.785, -1.030, 0.026, 0.026 },
				{ 0.255, 0.775, -1.110, 0.018, 0.018 },
				{ 0.290, 0.840, -1.165, 0.004, 0.004 },
			} })
		end
	end,
}

return MuskOx
