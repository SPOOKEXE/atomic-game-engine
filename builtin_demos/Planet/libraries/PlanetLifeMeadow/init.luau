--!strict
-- The animals of the biome Meadow: a herd of shaggy long-horned cattle, roe deer, hares, swallows that hunt low over the
-- grass, and butterflies. The grass is half a metre high, so the backs of the large ones stand well over it.

local Kinds = require(script.Parent.PlanetLife.Kinds)
local Fur = require(script.Parent.PlanetLife.Fur)

local c = Color3.new

local function soft(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- 0 to 1, uneven over patches of `size` metres.
local function uneven(p: Vector3, size: number): number
	return math.clamp(0.5 + math.noise(p.X / size + 3.1, p.Y / size + 7.7, p.Z / size + 1.3) * 0.9, 0, 1)
end

local function times(colour: Color3, by: number): Color3
	return c(colour.R * by, colour.G * by, colour.B * by)
end

-- --- cattle -------------------------------------------------------------------

-- Large cattle in a long coat, as those of the Scottish hills with the height of an aurochs cow: a black bull, red cows
-- and pale calves. Their horns go out to the sides and then up.
local Longhorn: Kinds.Species = {
	Name = "Meadow Longhorn",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 5,
	Count = { 6, 13 },
	Spread = 21,
	Roam = 70,
	Length = 2.35,
	Size = { 0.95, 1.08 },
	Speed = { 0.95, 2.6, 7.5 },
	Stride = { 1.4, 2.3, 3.9 },
	Lift = 0.09,
	Feed = { 1.3, -0.45 },
	Lie = 0.5,
	Stay = 100,
	Feeding = 0.72,
	Lying = 0.25,
	Shy = 12,
	Reach = 420,
	Slope = 20,
	Wade = 0.4,
	Variants = { { Share = 0.12, Size = 1.08 }, { Share = 0.66 }, { Share = 0.22, Size = 0.56 } },
	Coat = {
		Roughness = 0.95,
		Shag = 3,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Eye" then
				return c(0.012, 0.008, 0.005)
			elseif part == "Horn" then
				-- Pale, with dark tips.
				return c(0.46, 0.38, 0.25):Lerp(c(0.05, 0.04, 0.032), soft(0.40, 0.56, math.abs(p.X)))
			end
			local base = if variant == 1 then c(0.042, 0.028, 0.02) elseif variant == 2 then c(0.195, 0.082, 0.030) else c(0.36, 0.19, 0.075)
			local light = if variant == 1 then c(0.12, 0.066, 0.036) elseif variant == 2 then c(0.39, 0.18, 0.07) else c(0.55, 0.36, 0.18)
			-- Bleached on the back by the sun, and in streaks.
			local colour = base:Lerp(light, uneven(p, 0.24) * 0.5 + soft(0.2, 1, out.Y) * 0.3)
			if part == "Root" then
				return times(colour, 0.42)
			elseif part == "Lock" then
				return colour:Lerp(light, 0.15 + 0.85 * uneven(p * 7, 0.31))
			elseif part == "Leg" then
				colour = times(colour, 0.6 + 0.4 * soft(0.3, 0.7, p.Y))
				return colour:Lerp(c(0.022, 0.018, 0.015), soft(0.085, 0.06, p.Y))
			elseif part == "Tail" then
				return times(colour, 0.75)
			elseif part == "Ear" then
				return times(colour, 0.85)
			end
			-- The skin shows between the locks as shadow. Bare nose with a pale ring behind it.
			colour = times(colour, 0.78 + 0.22 * soft(-0.9, 0.2, out.Y))
			if p.Z < -1.2 then
				colour = colour:Lerp(light, soft(-1.27, -1.35, p.Z) * 0.6)
				colour = colour:Lerp(if variant == 1 then c(0.02, 0.018, 0.018) else c(0.17, 0.095, 0.08), soft(-1.375, -1.405, p.Z))
			end
			return colour
		end,
	},
	Build = function(body: any, level: number, variant: number)
		-- A bull has a crest on his neck, and a calf less belly and so more leg.
		local crest = if variant == 1 then 0.06 else 0
		local belly = if variant == 3 then 0.84 elseif variant == 1 then 1.03 else 1
		local rows = {
			{ -1.425, 0.895, 0.080, 0.068, 0.062 },
			{ -1.390, 0.910, 0.106, 0.096, 0.094 },
			{ -1.270, 0.980, 0.094, 0.104, 0.118 },
			{ -1.100, 1.085, 0.124, 0.120, 0.165 },
			{ -0.985, 1.140, 0.125, 0.115, 0.190 },
			{ -0.840, 1.115, 0.148, 0.155 + crest * 0.7, 0.270 },
			{ -0.680, 1.065, 0.200, 0.235 + crest, 0.365 },
			{ -0.500, 1.015, 0.275, 0.325 + crest * 0.5, 0.415 * belly },
			{ -0.200, 0.985, 0.325, 0.315, 0.400 * belly },
			{ 0.150, 0.965, 0.350, 0.325, 0.420 * belly },
			{ 0.480, 0.990, 0.325, 0.325, 0.360 * belly },
			{ 0.730, 1.010, 0.270, 0.300, 0.290 },
			{ 0.880, 0.995, 0.170, 0.225, 0.240 },
			{ 0.935, 0.970, 0.060, 0.110, 0.130 },
		}
		body.Spine({ Rows = rows, Head = 5, Neck = 8, Pivot = { 0.93, -0.50 }, Sides = if level == 1 then 12 else nil })
		body.Legs({
			Front = true,
			Knee = 3,
			Ankle = 5,
			Rows = {
				{ 0.880, -0.540, 0.080, 0.160, 0.150, 0.165 },
				{ 0.640, -0.580, 0.080, 0.098, 0.105, 0.180 },
				{ 0.430, -0.620, 0.058, 0.062, 0.058, 0.168 },
				{ 0.280, -0.610, 0.042, 0.043, 0.046, 0.162 },
				{ 0.135, -0.600, 0.048, 0.046, 0.054, 0.160 },
				{ 0.065, -0.628, 0.046, 0.052, 0.048, 0.160 },
				{ 0.000, -0.645, 0.060, 0.074, 0.058, 0.160 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 4,
			Ankle = 6,
			Rows = {
				{ 0.980, 0.590, 0.115, 0.240, 0.210, 0.150 },
				{ 0.760, 0.570, 0.125, 0.185, 0.205, 0.185 },
				{ 0.610, 0.640, 0.082, 0.105, 0.108, 0.185 },
				{ 0.490, 0.725, 0.054, 0.062, 0.058, 0.176 },
				{ 0.300, 0.708, 0.042, 0.047, 0.047, 0.172 },
				{ 0.135, 0.685, 0.048, 0.046, 0.054, 0.170 },
				{ 0.065, 0.655, 0.046, 0.052, 0.048, 0.170 },
				{ 0.000, 0.635, 0.060, 0.074, 0.058, 0.170 },
			},
		})
		body.Tail({ Rows = {
			{ 0.900, 1.120, 0.045, 0.040, 0.040 },
			{ 0.975, 0.980, 0.030, 0.028, 0.028 },
			{ 0.990, 0.620, 0.026, 0.026, 0.026 },
			{ 0.995, 0.420, 0.055, 0.055, 0.055 },
			{ 1.000, 0.250, 0.008, 0.008, 0.008 },
		} })
		body.Ears({ Foot = Vector3.new(0.110, 1.185, -0.975), Tip = Vector3.new(0.330, 1.110, -0.930), Wide = 0.062 })
		if variant == 3 then
			body.Eyes({ At = Vector3.new(0.112, 1.095, -1.145), Radius = 0.024 })
		else
			body.Eyes({ At = Vector3.new(0.108, 1.085, -1.150), Radius = 0.019 })
			local wide = if variant == 1 then 1 else 1.08
			local thick = if variant == 1 then 1.25 else 1
			body.Horn({ Pair = true, Sides = if level == 1 then 7 else nil, Rows = {
				{ 0.075, 1.225, -0.990, 0.044 * thick },
				{ 0.250 * wide, 1.235, -1.010, 0.037 * thick },
				{ 0.430 * wide, 1.265, -1.085, 0.028 * thick },
				{ 0.545 * wide, 1.385, -1.130, 0.018 * thick },
				{ 0.590 * wide, 1.545, -1.105, 0.005 },
			} })
		end

		-- The coat: neck, flanks and the tops of the legs, which stand out of the trunk, the curtain under belly and throat,
		-- and the fringe over the face.
		local coat = table.clone(rows)
		coat[7] = { -0.680, 1.065, 0.285, 0.250 + crest, 0.365 }
		coat[8] = { -0.500, 1.015, 0.320, 0.330 + crest * 0.5, 0.415 * belly }
		coat[11] = { 0.480, 0.990, 0.335, 0.330, 0.360 * belly }
		coat[12] = { 0.730, 1.010, 0.305, 0.300, 0.290 }
		Fur.Hang(body, coat, { Many = { 345, 130, 34 }, From = -0.98, To = 0.89, Low = -0.6, High = 0.97, Long = 0.23, Wide = 0.088, Lift = 0.034, Back = 0.45, Seed = 5 })
		Fur.Hang(body, rows, { Many = { 60, 32, 10 }, From = -0.95, To = 0.60, Low = -0.93, High = -0.55, Long = 0.15, Wide = 0.10, Lift = 0, Back = 0.12, Seed = 8, Both = true })
		if level < 3 then
			local random = Random.new(3)
			for index = 1, if level == 1 then 30 else 12 do
				-- Combed forwards and to both sides, a finger over the brow.
				local x = random:NextNumber(-0.1, 0.1)
				local z = random:NextNumber(-1.30, -1.17)
				local face = 1.205 - (-1.10 - z) * 0.72
				local root = Vector3.new(x, 1.285 - math.abs(x) * 0.35, -1.0 - random:NextNumber(0, 0.07))
				local tip = Vector3.new(x * 1.35, face + 0.085 - math.abs(x) * 0.5, z)
				Fur.Lock(body, root, tip, Vector3.new(x * 4, 0.75, -0.6).Unit, 0.055, false)
			end
		end
	end,
}

-- --- deer ---------------------------------------------------------------------

-- A roe deer in its red summer coat, slender and higher behind than in front, with a pale rump and no tail to speak of. The
-- buck has short antlers with three points, the fawn white spots.
local Roe: Kinds.Species = {
	Name = "Meadow Roe",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 12,
	Count = { 3, 6 },
	Spread = 12,
	Roam = 90,
	Length = 1.13,
	-- Larger than the real one, whose back would hardly show over the bushes and the grass.
	Size = { 1.18, 1.32 },
	Speed = { 0.85, 2.6, 11 },
	Stride = { 0.85, 1.6, 3.1 },
	Lift = 0.085,
	Feed = { 1.75, -0.6 },
	Lie = 0.3,
	Stay = 70,
	Feeding = 0.5,
	Lying = 0.08,
	Shy = 24,
	Reach = 330,
	Slope = 26,
	Variants = { { Share = 0.3 }, { Share = 0.5, Size = 0.95 }, { Share = 0.2, Size = 0.7 } },
	Coat = {
		Roughness = 0.9,
		Shag = 1.1,
		Pattern = "Spots",
		PatternSize = 0.075,
		PatternColour = c(0.62, 0.54, 0.42),
		Marks = function(p: Vector3, out: Vector3, part: string, variant: number): number
			-- Only a fawn has spots, on back and flanks.
			return if variant == 3 and (part == "Body" or part == "Root" or part == "Lock") then soft(-0.30, -0.16, p.Z) * soft(-0.25, 0.1, out.Y) * 0.85 else 0
		end,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Eye" then
				return c(0.012, 0.008, 0.006)
			elseif part == "Horn" then
				return c(0.085, 0.055, 0.035):Lerp(c(0.42, 0.36, 0.27), soft(1.14, 1.21, p.Y))
			end
			local red = if variant == 3 then c(0.23, 0.105, 0.042) else c(0.255, 0.115, 0.045)
			local dull, pale = c(0.15, 0.085, 0.045), c(0.56, 0.47, 0.35)
			local colour = red:Lerp(dull, uneven(p, 0.11) * 0.45)
			if part == "Root" or part == "Lock" then
				colour = times(colour, if part == "Root" then 0.8 else 0.92 + 0.3 * uneven(p * 7, 0.2))
			end
			if part == "Leg" then
				colour = colour:Lerp(pale, soft(0, -0.8, out.X * math.sign(p.X)) * 0.5)
				colour = colour:Lerp(dull, soft(0.4, 0.15, p.Y) * soft(0.3, -0.7, out.Z) * 0.7)
				return colour:Lerp(c(0.015, 0.013, 0.012), soft(0.046, 0.034, p.Y))
			elseif part == "Ear" then
				-- Pale in the hollow, black along the edge.
				return dull:Lerp(pale, soft(0.0, -0.5, out.Z) * 0.75):Lerp(c(0.02, 0.016, 0.014), soft(1.075, 1.11, p.Y))
			end
			-- Dark along the back, pale under the belly and on the rump.
			colour = colour:Lerp(dull, soft(0.72, 1, out.Y) * 0.6)
			local trunk = soft(-0.32, -0.18, p.Z)
			colour = colour:Lerp(pale, soft(-0.35, -0.85, out.Y) * (0.3 + 0.5 * trunk))
			colour = colour:Lerp(c(0.68, 0.61, 0.50), soft(0.352, 0.392, p.Z + 0.10 * math.min(p.Y - 0.58, 0)) * soft(0.70, 0.67, p.Y))
			if p.Z < -0.48 and p.Y > 0.84 then
				-- A grey face, a white chin and a black nose with a white spot beside it.
				colour = colour:Lerp(c(0.20, 0.145, 0.095), 0.65)
				colour = colour:Lerp(pale, soft(-0.655, -0.675, p.Z) * 0.8)
				colour = colour:Lerp(pale, soft(-0.2, -0.7, out.Y) * soft(-0.56, -0.62, p.Z))
				colour = colour:Lerp(c(0.012, 0.011, 0.012), soft(-0.688, -0.700, p.Z) * soft(-0.5, 0, out.Y))
			end
			return colour
		end,
	},
	Build = function(body: any, level: number, variant: number)
		local rows = {
			{ -0.712, 0.884, 0.013, 0.013, 0.013 },
			{ -0.690, 0.892, 0.024, 0.022, 0.024 },
			{ -0.625, 0.922, 0.029, 0.030, 0.036 },
			{ -0.550, 0.955, 0.043, 0.040, 0.054 },
			{ -0.490, 0.962, 0.041, 0.042, 0.058 },
			{ -0.440, 0.890, 0.038, 0.046, 0.054 },
			{ -0.390, 0.790, 0.044, 0.056, 0.064 },
			{ -0.310, 0.680, 0.064, 0.078, 0.108 },
			{ -0.190, 0.590, 0.092, 0.106, 0.138 },
			{ 0.000, 0.580, 0.104, 0.106, 0.130 },
			{ 0.170, 0.602, 0.097, 0.110, 0.108 },
			{ 0.300, 0.615, 0.086, 0.107, 0.105 },
			{ 0.390, 0.600, 0.056, 0.080, 0.085 },
			{ 0.424, 0.590, 0.018, 0.034, 0.040 },
		}
		body.Spine({
			Rows = rows,
			Head = 5,
			Neck = 9,
			Pivot = { 0.565, -0.205 },
		})
		body.Legs({
			Front = true,
			Knee = 4,
			Ankle = 6,
			Rows = {
				{ 0.560, -0.205, 0.024, 0.056, 0.056, 0.050 },
				{ 0.440, -0.222, 0.026, 0.036, 0.038, 0.055 },
				{ 0.340, -0.240, 0.0165, 0.020, 0.021, 0.052 },
				{ 0.265, -0.248, 0.0150, 0.018, 0.016, 0.050 },
				{ 0.180, -0.240, 0.0100, 0.011, 0.012, 0.049 },
				{ 0.088, -0.236, 0.0120, 0.012, 0.015, 0.048 },
				{ 0.040, -0.252, 0.0105, 0.013, 0.012, 0.048 },
				{ 0.000, -0.265, 0.0160, 0.023, 0.016, 0.048 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 5,
			Ankle = 7,
			Rows = {
				{ 0.605, 0.270, 0.034, 0.088, 0.080, 0.046 },
				{ 0.490, 0.255, 0.042, 0.072, 0.075, 0.057 },
				{ 0.395, 0.282, 0.028, 0.040, 0.040, 0.057 },
				{ 0.330, 0.326, 0.0185, 0.024, 0.022, 0.055 },
				{ 0.290, 0.350, 0.0165, 0.019, 0.019, 0.053 },
				{ 0.190, 0.338, 0.0110, 0.012, 0.013, 0.052 },
				{ 0.090, 0.328, 0.0125, 0.012, 0.015, 0.051 },
				{ 0.040, 0.312, 0.0105, 0.013, 0.012, 0.051 },
				{ 0.000, 0.298, 0.0160, 0.023, 0.016, 0.051 },
			},
		})
		body.Ears({ Foot = Vector3.new(0.034, 0.985, -0.485), Tip = Vector3.new(0.118, 1.110, -0.460), Wide = 0.034 })
		body.Eyes({ At = Vector3.new(0.037, 0.966, -0.568), Radius = 0.0125 })
		if level == 3 then
			body.Horn({ Pair = true, Sides = 3, Skin = 0, Part = "Ear", Rows = { { 0.034, 0.985, -0.485, 0.026 }, { 0.118, 1.110, -0.460, 0.006 } } })
		end
		-- Short hair, laid back over the places where the legs come out of the trunk.
		Fur.Hang(body, rows, { Many = { 400, 0, 0 }, From = -0.23, To = 0.38, Low = -0.62, High = 0.9, Long = 0.065, Wide = 0.030, Lift = 0.001, Back = 1.1, Seed = 21 })
		if variant == 1 then
			body.Horn({ Pair = true, Sides = 6, Rows = {
				{ 0.022, 0.990, -0.510, 0.0135 },
				{ 0.034, 1.060, -0.505, 0.0115 },
				{ 0.052, 1.140, -0.500, 0.0085 },
				{ 0.046, 1.215, -0.475, 0.0025 },
			} })
			if level < 3 then
				body.Horn({ Pair = true, Sides = 4, Rows = { { 0.044, 1.100, -0.504, 0.008 }, { 0.050, 1.155, -0.560, 0.002 } } })
				body.Horn({ Pair = true, Sides = 4, Rows = { { 0.051, 1.140, -0.498, 0.007 }, { 0.060, 1.190, -0.440, 0.002 } } })
			end
		end
	end,
}

-- --- hare ---------------------------------------------------------------------

-- A brown hare: an arched back, great haunches, and long ears with black tips, which are what one sees over the grass.
local Hare: Kinds.Species = {
	Name = "Meadow Hare",
	Rig = "Legs",
	Way = "Herd",
	Hops = true,
	PerKm2 = 130,
	Count = { 1, 3 },
	Spread = 6,
	Roam = 30,
	Length = 0.61,
	Size = { 1.0, 1.2 },
	Speed = { 0.7, 2.6, 11 },
	Stride = { 0.5, 0.95, 2 },
	Lift = 0.05,
	Feed = { 0.95, -0.3, 0.15 },
	Lie = 0.07,
	Stay = 60,
	Feeding = 0.5,
	Lying = 0.1,
	Shy = 11,
	Reach = 110,
	Slope = 28,
	Coat = {
		Roughness = 0.95,
		Shag = 2.2,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			if part == "Eye" then
				return c(0.05, 0.022, 0.006)
			end
			local black = c(0.018, 0.015, 0.013)
			local warm, grey, pale = c(0.27, 0.155, 0.07), c(0.12, 0.085, 0.055), c(0.60, 0.55, 0.46)
			if part == "Ear" then
				return warm:Lerp(pale, soft(0, -0.6, out.Z) * 0.4):Lerp(black, soft(0.462, 0.478, p.Y))
			elseif part == "Tail" then
				return pale:Lerp(black, soft(0.1, 0.6, out.Y))
			end
			-- Salt and pepper on the back, rusty on neck and legs, white below.
			local colour = warm:Lerp(grey, uneven(p, 0.035) * 0.75 * soft(-0.2, 0.7, out.Y))
			if part == "Root" or part == "Lock" then
				-- Black at the foot of the hair, and pale at some of the tips.
				colour = if part == "Root" then times(colour, 0.7) else colour:Lerp(pale, soft(0.45, 0.9, uneven(p * 9, 0.2)) * 0.35)
			end
			if part == "Leg" then
				return warm:Lerp(grey, uneven(p, 0.04) * 0.4):Lerp(pale, soft(0, -0.8, out.X * math.sign(p.X)) * 0.6)
			end
			colour = colour:Lerp(pale, soft(-0.35, -0.8, out.Y))
			if p.Z < -0.2 then
				-- A pale ring round the eye, and the cheek.
				local eye = (Vector3.new(math.abs(p.X), p.Y, p.Z) - Vector3.new(0.035, 0.343, -0.262)).Magnitude
				colour = colour:Lerp(pale, soft(0.024, 0.014, eye) * 0.3)
				colour = colour:Lerp(c(0.10, 0.06, 0.045), soft(-0.319, -0.325, p.Z))
			end
			return colour
		end,
	},
	Build = function(body: any, level: number)
		local rows = {
			{ -0.327, 0.304, 0.012, 0.014, 0.014 },
			{ -0.315, 0.308, 0.025, 0.025, 0.028 },
			{ -0.282, 0.324, 0.033, 0.034, 0.036 },
			{ -0.235, 0.334, 0.037, 0.038, 0.042 },
			{ -0.192, 0.320, 0.034, 0.036, 0.044 },
			{ -0.152, 0.284, 0.042, 0.043, 0.054 },
			{ -0.085, 0.250, 0.058, 0.058, 0.070 },
			{ 0.020, 0.250, 0.068, 0.078, 0.080 },
			{ 0.120, 0.242, 0.078, 0.094, 0.090 },
			{ 0.200, 0.212, 0.070, 0.084, 0.084 },
			{ 0.250, 0.178, 0.044, 0.052, 0.050 },
			{ 0.272, 0.165, 0.012, 0.016, 0.016 },
		}
		body.Spine({ Head = 5, Neck = 7, Pivot = { 0.235, -0.085 }, Rows = rows })
		body.Legs({ Front = true, Knee = 3, Ankle = 4, Rows = {
			{ 0.225, -0.095, 0.017, 0.034, 0.034, 0.034 },
			{ 0.160, -0.090, 0.018, 0.023, 0.023, 0.042 },
			{ 0.105, -0.080, 0.0135, 0.015, 0.015, 0.041 },
			{ 0.025, -0.100, 0.0115, 0.012, 0.012, 0.038 },
			{ 0.000, -0.135, 0.0145, 0.013, 0.007, 0.038 },
		} })
		body.Legs({ Front = false, Knee = 3, Ankle = 5, Rows = {
			{ 0.215, 0.140, 0.031, 0.076, 0.070, 0.046 },
			{ 0.160, 0.100, 0.036, 0.062, 0.064, 0.060 },
			{ 0.110, 0.080, 0.023, 0.032, 0.034, 0.064 },
			{ 0.068, 0.140, 0.0155, 0.019, 0.019, 0.062 },
			{ 0.030, 0.185, 0.0130, 0.015, 0.015, 0.060 },
			{ 0.013, 0.140, 0.0165, 0.011, 0.013, 0.060 },
			{ 0.000, 0.060, 0.0165, 0.009, 0.009, 0.060 },
		} })
		body.Tail({ Sway = 0.3, Rows = {
			{ 0.240, 0.200, 0.018, 0.018, 0.018 },
			{ 0.278, 0.220, 0.024, 0.024, 0.024 },
			{ 0.306, 0.243, 0.006, 0.006, 0.006 },
		} })
		body.Ears({ Foot = Vector3.new(0.017, 0.355, -0.212), Tip = Vector3.new(0.042, 0.508, -0.170), Wide = 0.023 })
		body.Eyes({ At = Vector3.new(0.032, 0.342, -0.262), Radius = 0.0095 })
		if level == 3 then
			body.Horn({ Pair = true, Sides = 3, Skin = 0, Part = "Ear", Rows = { { 0.017, 0.350, -0.212, 0.018 }, { 0.036, 0.450, -0.186, 0.016 }, { 0.042, 0.508, -0.170, 0.004 } } })
		end
		local coat = table.clone(rows)
		coat[7] = { -0.085, 0.250, 0.064, 0.060, 0.070 }
		coat[9] = { 0.120, 0.242, 0.090, 0.095, 0.090 }
		coat[10] = { 0.200, 0.212, 0.080, 0.085, 0.084 }
		Fur.Hang(body, coat, { Many = { 520, 90, 0 }, From = -0.20, To = 0.26, Low = -0.8, High = 0.98, Long = 0.042, Wide = 0.017, Lift = 0.005, Back = 1.0, Seed = 34 })
	end,
}

-- --- swallow ------------------------------------------------------------------

-- Swallows on the hunt in small rings, some metres over the grass: blue-black above, cream below, a rusty throat, wings like
-- sickles and a tail with two long points. A little larger than life, or nobody would see them.
local Swallow: Kinds.Species = {
	Name = "Meadow Swallow",
	Rig = "Bird",
	Way = "Circle",
	PerKm2 = 55,
	Count = { 5, 11 },
	-- Their rings are level, so a wide one would cut into a slope.
	Spread = 15,
	Roam = 8,
	Length = 0.155,
	Size = { 1.35, 1.6 },
	Speed = { 0.2, 0.5, 1 },
	Stride = { 0.05, 0.08, 0.12 },
	Shy = 0,
	Reach = 130,
	Air = { Height = { 4.5, 10 }, Speed = 10, Beat = 4.5 },
	Coat = {
		Roughness = 0.45,
		Shag = 0,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			local blue, cream = c(0.013, 0.018, 0.042), c(0.60, 0.50, 0.38)
			if part == "Eye" or part == "Horn" or part == "Leg" then
				return c(0.012, 0.011, 0.012)
			elseif part == "Wing" then
				-- Cream only on the lining of the arm.
				return blue:Lerp(cream, soft(-0.2, -0.6, out.Y) * soft(0.085, 0.055, math.abs(p.X)) * 0.8)
			elseif part == "Fork" then
				return blue
			end
			local colour = blue:Lerp(cream, soft(0.05, -0.3, out.Y))
			-- Throat and brow are red, with a dark band under them.
			local throat = soft(0.2, -0.2, out.Y) * soft(-0.036, -0.044, p.Z)
			colour = colour:Lerp(blue, soft(-0.024, -0.030, p.Z) * soft(-0.046, -0.038, p.Z))
			colour = colour:Lerp(c(0.20, 0.042, 0.018), math.max(throat, soft(-0.058, -0.063, p.Z)))
			return colour:Lerp(c(0.012, 0.011, 0.012), soft(-0.0675, -0.0695, p.Z))
		end,
	},
	Build = function(body: any)
		body.Spine({ Head = 5, Neck = 6, Rows = {
			{ -0.078, 0.0600, 0.0020, 0.0020, 0.0020 },
			{ -0.070, 0.0610, 0.0055, 0.0040, 0.0045 },
			{ -0.065, 0.0620, 0.0100, 0.0090, 0.0085 },
			{ -0.056, 0.0630, 0.0135, 0.0130, 0.0125 },
			{ -0.038, 0.0615, 0.0140, 0.0140, 0.0145 },
			{ -0.014, 0.0570, 0.0175, 0.0150, 0.0175 },
			{ 0.016, 0.0530, 0.0165, 0.0130, 0.0160 },
			{ 0.046, 0.0505, 0.0100, 0.0085, 0.0095 },
			{ 0.072, 0.0495, 0.0050, 0.0035, 0.0035 },
		} })
		body.Eyes({ At = Vector3.new(0.0115, 0.0645, -0.0615), Radius = 0.0022 })
		body.Legs({ Front = false, Knee = 2, Ankle = 3, Rows = {
			{ 0.040, 0.004, 0.0040, 0.0050, 0.0050, 0.007 },
			{ 0.024, 0.008, 0.0016, 0.0018, 0.0018, 0.007 },
			{ 0.004, 0.003, 0.0013, 0.0014, 0.0014, 0.007 },
			{ 0.000, -0.006, 0.0030, 0.0010, 0.0010, 0.007 },
		} })
		body.Wings({
			Shoulder = Vector3.new(0.012, 0.0655, -0.022),
			Elbow = { 0.042, -0.026 },
			Wrist = { 0.072, -0.034 },
			Tip = 0.170,
			Rows = {
				{ 0.0, -0.034, 0.024, 0.0040 },
				{ 1.0, -0.036, 0.020, 0.0034 },
				{ 2.0, -0.042, 0.010, 0.0026 },
				{ 2.4, -0.028, 0.012, 0.0018 },
				{ 2.7, -0.006, 0.022, 0.0012 },
				{ 3.0, 0.040, 0.044, 0.0004 },
			},
		})
		-- The fork: a short web and a long outer feather on each side, seen from above and from below.
		for side = -1, 1, 2 do
			local function flat(up: number)
				local n = Vector3.yAxis * up
				local y = 0.0495 + up * 0.0006
				local a = body.Point(Vector3.new(0, y, 0.050), n, "Fork")
				local b = body.Point(Vector3.new(0, y, 0.082), n, "Fork")
				local d = body.Point(Vector3.new(side * 0.017, y, 0.100), n, "Fork")
				local e = body.Point(Vector3.new(side * 0.009, y, 0.052), n, "Fork")
				local f = body.Point(Vector3.new(side * 0.034, y, 0.152), n, "Fork")
				for _, t in { { a, b, d }, { a, d, e }, { e, d, f } } do
					if side * up > 0 then
						body.Triangle(t[1], t[2], t[3])
					else
						body.Triangle(t[1], t[3], t[2])
					end
				end
			end
			flat(1)
			flat(-1)
		end
	end,
}

-- --- butterflies --------------------------------------------------------------

-- What `Motes` asks `Paint` for comes in order: eight points for each butterfly, the first two of each four on its body.
local asked = 0
local WINGS = {
	{ c(0.05, 0.16, 0.66), c(0.30, 0.40, 0.70) },
	{ c(0.70, 0.68, 0.58), c(0.12, 0.11, 0.10) },
	{ c(0.62, 0.17, 0.02), c(0.05, 0.025, 0.015) },
	{ c(0.72, 0.56, 0.06), c(0.70, 0.60, 0.15) },
}

-- Butterflies over the flowers, blue ones, whites, small coppers and yellow ones together.
local Butterflies: Kinds.Species = {
	Name = "Meadow Butterflies",
	Rig = "Swarm",
	Way = "Hover",
	PerKm2 = 300,
	Count = { 1, 3 },
	Spread = 9,
	Roam = 0,
	Length = 1.6,
	Size = { 0.9, 1.1 },
	Speed = { 1, 2, 3 },
	Stride = { 1, 1, 1 },
	Shy = 0,
	Reach = 60,
	Air = { Height = { 0.95, 1.5 }, Speed = 1, Beat = 1 },
	Coat = {
		Roughness = 0.8,
		Shag = 0,
		Paint = function(): Color3
			local pair = WINGS[asked // 8 % #WINGS + 1]
			local corner = asked % 4
			asked += 1
			return if corner == 3 then pair[2] elseif corner == 2 then pair[1]:Lerp(pair[2], 0.35) else pair[1]
		end,
	},
	Build = function(body: any)
		asked = 0
		body.Motes({ Count = 18, Size = 0.052, Room = Vector3.new(1.9, 0.35, 1.9), Fly = 0.35 })
	end,
}

local ANIMALS: { Kinds.Species } = { Longhorn, Roe, Hare, Swallow, Butterflies }

return ANIMALS
