--!strict
-- Red deer: a stag with a dark mane and branched antlers, red-brown hinds, and spotted calves. As high at the withers as
-- the trunk is long, legs longer than the chest is deep, and a cream rump that shows as they run.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Fur = require(script.Parent.Parent.PlanetLife.Fur)
local Tones = require(script.Parent.Tones)

local c, soft, uneven, times, far = Color3.new, Tones.Soft, Tones.Uneven, Tones.Times, Tones.Far

-- Where the head is held, against the place its rows, antlers and colours are written for.
local HEAD = Vector3.new(0, -0.10, 0.065)

local Deer: Kinds.Species = {
	Name = "Temperate Red Deer",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 13,
	Count = { 5, 9 },
	Spread = 16,
	Roam = 90,
	Length = 1.95,
	Size = { 0.95, 1.08 },
	Speed = { 1.15, 3.2, 12 },
	Stride = { 1.35, 2.5, 4.6 },
	Lift = 0.12,
	Feed = { 1.57, -0.5, 0.1 },
	Lie = 0.55,
	Stay = 80,
	Feeding = 0.55,
	Lying = 0.15,
	Shy = 20,
	Reach = 400,
	Slope = 28,
	Wade = 0.4,
	Variants = { { Share = 0.18, Size = 1.1 }, { Share = 0.6, Size = 0.92 }, { Share = 0.22, Size = 0.6 } },
	Coat = {
		Roughness = 0.9,
		Shag = 1.3,
		Pattern = "Spots",
		PatternSize = 0.13,
		PatternColour = c(0.62, 0.52, 0.38),
		Marks = function(p: Vector3, out: Vector3, part: string, variant: number): number
			-- Only a calf has spots, on back and flanks.
			return if variant == 3 and (part == "Body" or part == "Root" or part == "Lock") then soft(-0.55, -0.35, p.Z) * soft(-0.25, 0.1, out.Y) * 0.8 else 0
		end,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local black = c(0.014, 0.012, 0.011)
			if part == "Eye" then
				return c(0.012, 0.008, 0.006)
			elseif part == "Horn" then
				-- Dark and grained at the foot, worn pale at the ends of the points.
				p -= HEAD
				local tip = math.max(soft(2.25, 2.5, p.Y), soft(-1.07, -1.17, p.Z), soft(0.40, 0.47, math.abs(p.X)))
				return c(0.115, 0.072, 0.040):Lerp(c(0.20, 0.135, 0.080), soft(1.8, 2.2, p.Y)):Lerp(c(0.52, 0.45, 0.33), tip)
			end
			local red = if variant == 1 then c(0.215, 0.098, 0.043) elseif variant == 2 then c(0.255, 0.122, 0.052) else c(0.24, 0.110, 0.045)
			local dull, pale = c(0.125, 0.072, 0.042), c(0.42, 0.335, 0.235)
			local colour = red:Lerp(dull, uneven(p, 0.2) * 0.5)
			if part == "Lock" then
				-- The foot of a lock has the colour of the skin it grows from, so only its end is seen.
				colour = times(colour, 0.72 + 0.62 * uneven(p * 7, 0.3))
			end
			if part == "Leg" then
				-- Greyer below, dark down the front, pale on the inner side.
				colour = colour:Lerp(c(0.20, 0.135, 0.085), soft(0.72, 0.45, p.Y) * 0.7)
				colour = colour:Lerp(pale, soft(0, -0.8, out.X * math.sign(p.X)) * 0.45)
				colour = colour:Lerp(dull, soft(0.62, 0.42, p.Y) * soft(0.2, -0.7, out.Z) * 0.65)
				return colour:Lerp(black, soft(0.062, 0.048, p.Y))
			elseif part == "Ear" then
				return dull:Lerp(red, 0.4):Lerp(pale, soft(0.0, -0.5, out.Z) * 0.8)
			elseif part == "Tail" then
				return c(0.30, 0.165, 0.075)
			end
			-- A dark line down the back, a dull belly, a cream rump with a dark rim.
			colour = colour:Lerp(dull, soft(0.8, 1, out.Y) * 0.65)
			local trunk = soft(-0.5, -0.3, p.Z)
			colour = colour:Lerp(if variant == 1 then dull else c(0.30, 0.215, 0.14), soft(-0.35, -0.85, out.Y) * 0.75 * trunk)
			local rump = p.Z + 0.12 * math.min(p.Y - 1.02, 0)
			colour = colour:Lerp(dull, soft(0.545, 0.58, rump) * 0.6)
			colour = colour:Lerp(c(0.37, 0.235, 0.12), soft(0.60, 0.64, rump))
			if variant == 1 then
				-- The mane: brown-grey, darkest under the throat.
				local mane = soft(-0.36, -0.52, p.Z) * soft(-0.865, -0.785, p.Z)
				local shade = c(0.105, 0.066, 0.043):Lerp(c(0.060, 0.041, 0.030), soft(0.2, -0.7, out.Z))
				colour = colour:Lerp(if part == "Lock" then shade:Lerp(c(0.26, 0.17, 0.105), uneven(p * 9, 0.3) * 0.75) else shade, mane * 0.82)
			end
			p -= HEAD
			if p.Z < -0.88 and p.Y > 1.42 then
				-- A grey face with pale lips, a dark brow and tear line, and a black wet nose.
				local nose = if variant == 3 then p.Z - 0.06 else p.Z
				colour = colour:Lerp(c(0.185, 0.125, 0.080), soft(-0.90, -1.03, p.Z) * 0.75)
				colour = colour:Lerp(pale, soft(-0.2, -0.75, out.Y) * soft(-1.02, -1.14, p.Z) * 0.9)
				colour = colour:Lerp(pale, soft(0.065, 0.040, far(p, 0.062, 1.690, -0.985)) * 0.35)
				colour = colour:Lerp(c(0.045, 0.028, 0.020), math.max(soft(0.036, 0.022, far(p, 0.060, 1.668, -1.010)), soft(0.026, 0.014, far(p, 0.055, 1.645, -1.045)) * 0.7))
				colour = colour:Lerp(pale, soft(-1.200, -1.225, nose) * soft(-1.262, -1.245, nose) * 0.6)
				colour = colour:Lerp(black, soft(-1.248, -1.262, nose) * soft(-0.6, -0.1, out.Y))
			end
			return colour
		end,
	},
	Build = function(body: any, level: number, variant: number)
		-- A stag has a thick neck; a calf a shallow belly, a thin neck and a short face.
		local stag, calf = variant == 1, variant == 3
		local neck = if stag then 1.42 elseif calf then 0.98 else 1.06
		local belly = if calf then 0.82 elseif stag then 1 else 0.98
		local short = if calf then 0.06 else 0
		local rows = {
			{ -1.278 + short, 1.522, 0.016, 0.014, 0.014 },
			{ -1.262 + short, 1.527, 0.047, 0.039, 0.048 },
			{ -1.165 + short * 0.6, 1.574, 0.050, 0.048, 0.066 },
			{ -1.050, 1.634, 0.059, 0.057, 0.080 },
			{ -0.945, 1.668, 0.073, 0.066, 0.100 },
			{ -0.860, 1.645, 0.066, 0.072, 0.098 },
			{ -0.785, 1.550, 0.070 * neck, 0.084 * neck, 0.100 * neck },
			{ -0.680, 1.395, 0.086 * neck, 0.102 * neck, 0.128 * neck },
			{ -0.560, 1.225, 0.118 * neck, 0.130, 0.180 * neck },
			{ -0.400, 1.075, 0.158, 0.175, 0.225 },
			{ -0.200, 0.995, 0.182, 0.230, 0.262 * belly },
			{ 0.050, 0.980, 0.200, 0.225, 0.262 * belly },
			{ 0.280, 0.990, 0.192, 0.228, 0.222 * belly },
			{ 0.470, 1.005, 0.172, 0.222, 0.190 },
			{ 0.610, 0.990, 0.125, 0.180, 0.165 },
			{ 0.682, 0.965, 0.035, 0.070, 0.080 },
		}
		-- The head goes where it is held, and the upper neck some of the way with it.
		for index, share in { 1, 1, 1, 1, 1, 1, 0.75, 0.35 } do
			rows[index][1] += HEAD.Z * share
			rows[index][2] += HEAD.Y * share
		end
		body.Spine({ Rows = rows, Head = 6, Neck = 10, Pivot = { 0.99, -0.36 }, Sides = if level > 1 then nil elseif stag then 10 else 12 })
		body.Legs({ Front = true, Knee = 4, Ankle = 6, Rows = {
			{ 1.050, -0.340, 0.045, 0.165, 0.160, 0.095 },
			{ 0.850, -0.375, 0.060, 0.105, 0.115, 0.118 },
			{ 0.670, -0.420, 0.037, 0.047, 0.052, 0.115 },
			{ 0.405, -0.450, 0.030, 0.036, 0.030, 0.104 },
			{ 0.270, -0.436, 0.0185, 0.020, 0.023, 0.102 },
			{ 0.125, -0.428, 0.0225, 0.022, 0.029, 0.100 },
			{ 0.058, -0.472, 0.0210, 0.030, 0.024, 0.100 },
			{ 0.000, -0.476, 0.0300, 0.045, 0.030, 0.100 },
		} })
		body.Legs({ Front = false, Knee = 5, Ankle = 7, Rows = {
			{ 1.060, 0.480, 0.060, 0.180, 0.150, 0.092 },
			{ 0.870, 0.450, 0.080, 0.155, 0.150, 0.115 },
			{ 0.700, 0.480, 0.054, 0.082, 0.083, 0.118 },
			{ 0.565, 0.565, 0.033, 0.044, 0.041, 0.114 },
			{ 0.480, 0.618, 0.030, 0.035, 0.038, 0.110 },
			{ 0.300, 0.596, 0.0205, 0.022, 0.026, 0.107 },
			{ 0.125, 0.578, 0.0235, 0.022, 0.030, 0.105 },
			{ 0.058, 0.532, 0.0210, 0.030, 0.024, 0.105 },
			{ 0.000, 0.528, 0.0300, 0.045, 0.030, 0.105 },
		} })
		body.Tail({ Sway = 0.4, Lift = 1.6, Rows = {
			{ 0.655, 1.085, 0.030, 0.024, 0.024 },
			{ 0.705, 1.015, 0.032, 0.022, 0.022 },
			{ 0.715, 0.930, 0.007, 0.006, 0.006 },
		} })
		body.Ears({ Foot = HEAD + Vector3.new(0.056, 1.712, -0.872), Tip = HEAD + Vector3.new(0.205, 1.800, -0.820), Wide = 0.052 })
		body.Eyes({ At = HEAD + Vector3.new(0.0600, 1.672, -1.000), Radius = 0.0205 })

		-- Short hair laid back over trunk and haunches, and the long mane of a stag.
		Fur.Cover(body, rows, { Many = { if stag then 66 else 640, 0, 0 }, From = if stag then 9.6 else 6.6, To = 15.1, Low = -0.75, High = 1, Long = 0.10, Wide = 0.030, Lift = 0.005, Out = 0.006, Fall = 0.35, Seed = 21 })
		if not stag then
			return
		end
		Fur.Cover(body, rows, { Many = { 200, 90, 0 }, From = 6.4, To = 9.9, Low = -1, High = 0.95, Long = 0.21, Wide = 0.048, Lift = 0.030, Fall = 0.35, Seed = 5 })

		-- The antlers: brow point and beam in one piece. The other points begin at the burr, inside the beam, as what hangs on
		-- one foot turns as one.
		local function antler(line: { { number } }, sides: number)
			for _, row in line do
				row[2] += HEAD.Y
				row[3] += HEAD.Z
			end
			body.Horn({ Pair = true, Sides = sides, Rows = line })
		end
		antler({
			{ 0.135, 1.880, -1.165, 0.003 },
			{ 0.095, 1.765, -1.045, 0.012 },
			{ 0.042, 1.720, -0.910, 0.025 },
			{ 0.095, 1.830, -0.835, 0.020 },
			{ 0.215, 2.010, -0.765, 0.018 },
			{ 0.330, 2.210, -0.775, 0.016 },
			{ 0.375, 2.370, -0.835, 0.012 },
			{ 0.360, 2.510, -0.890, 0.003 },
		}, if level == 1 then 5 else 3)
		antler({ { 0.042, 1.720, -0.910, 0.010 }, { 0.215, 2.000, -0.765, 0.014 }, { 0.280, 2.045, -0.910, 0.012 }, { 0.305, 2.160, -1.000, 0.003 } }, 3)
		antler({ { 0.042, 1.720, -0.910, 0.010 }, { 0.350, 2.290, -0.800, 0.014 }, { 0.420, 2.390, -0.750, 0.011 }, { 0.490, 2.500, -0.735, 0.003 } }, 3)
		if level < 3 then
			antler({ { 0.042, 1.720, -0.910, 0.010 }, { 0.350, 2.290, -0.800, 0.013 }, { 0.330, 2.400, -0.730, 0.011 }, { 0.290, 2.500, -0.690, 0.003 } }, 3)
		end
	end,
}

return Deer
