--!strict
-- Indian peafowl: cocks with a blue neck and a long green train, brown hens, and now and then a cock who has raised his
-- train to a fan of eyes. They walk and run, and leave the air to others. Half as large again as the real ones, or the
-- grass would hide them.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tones = require(script.Parent.Tones)

local c, soft, uneven, times, far = Color3.new, Tones.Soft, Tones.Uneven, Tones.Times, Tones.Far

-- Where the feathers of the fan grow, and how long they are.
local FAN, REACH = Vector3.new(0, 0.50, 0.255), 1.08

-- A place on the raised fan: `turn` from straight up, and how far out from 0 to 1. It leans back and cups forward.
local function fan(turn: number, out: number): Vector3
	local r = REACH * out
	local side, up = math.sin(turn) * r, math.cos(turn) * r
	return FAN + Vector3.new(side, up * 0.97, up * 0.16 - 0.20 * (math.abs(turn) / 1.9) ^ 2 * out * out)
end

-- The fan. It has to be built before the `Spine`: a point then has no neck near it to turn with, and stays with the trunk.
local function raise(body: any, level: number)
	local rays, wide = ({ 24, 16, 8 })[level], 1.86
	local rings = if level == 1 then { 0.03, 0.45, 0.80, 1 } elseif level == 2 then { 0.03, 0.6, 1 } else { 0.03, 1 }
	for _, front in { true, false } do
		local name = if not front then "FanBack" elseif level == 1 then "Fan" else "FanFar"
		local grid: { { number } } = {}
		for ray = 0, rays do
			local turn = (ray / rays * 2 - 1) * wide
			local line: { number } = {}
			for ring, out in rings do
				-- Every other feather is shorter, so the rim is ragged.
				local reach = if ring == #rings and ray % 2 == 1 then out * 0.93 else out
				local at = fan(turn, reach)
				local normal = (Vector3.new(-math.sin(turn) * 0.25, 0.10, -1)).Unit * (if front then 1 else -1)
				line[ring] = body.Point(at, normal, name)
			end
			grid[ray] = line
		end
		for ray = 0, rays - 1 do
			for ring = 1, #rings - 1 do
				local a, b, d, e = grid[ray][ring], grid[ray + 1][ring], grid[ray][ring + 1], grid[ray + 1][ring + 1]
				if front then
					body.Triangle(a, d, b)
					body.Triangle(b, d, e)
				else
					body.Triangle(a, b, d)
					body.Triangle(b, e, d)
				end
			end
		end
	end
	if level > 1 then
		return
	end
	-- The eyes, in rows that stand in each other's gaps: a copper ring with a blue heart.
	for row, out in { 0.40, 0.55, 0.70, 0.84, 0.955 } do
		local many = 6 + row * 3
		for index = 0, many - 1 do
			local turn = ((index + 0.5) / many * 2 - 1) * wide * 0.975
			local middle = fan(turn, out)
			local along = (fan(turn, out + 0.02) - middle).Unit
			local across = along:Cross(Vector3.zAxis).Unit
			for size = 1, 2 do
				local r = (0.024 + 0.0065 * row) * (if size == 1 then 1 else 0.56)
				local corners: { number } = {}
				for corner = 0, 5 do
					local a = corner / 6 * 2 * math.pi
					local at = middle + (along * (math.cos(a) * 1.15 - (if size == 2 then 0.2 else 0)) + across * math.sin(a)) * r - Vector3.zAxis * (0.004 + 0.004 * size)
					corners[corner] = body.Point(at, -Vector3.zAxis, if size == 1 then "Ring" else "Heart")
				end
				for corner = 1, 4 do
					body.Triangle(corners[0], corners[corner], corners[corner + 1])
				end
			end
		end
	end
end

local Peafowl: Kinds.Species = {
	Name = "Dry Forest Peafowl",
	Rig = "Bird",
	Way = "Herd",
	PerKm2 = 26,
	Count = { 4, 8 },
	Spread = 9,
	Roam = 60,
	Length = 0.65,
	Size = { 1.42, 1.58 },
	Speed = { 0.55, 1.6, 4.6 },
	Stride = { 0.50, 0.90, 1.6 },
	Lift = 0.07,
	Feed = { 1.9, -0.35, 0.30 },
	Lie = 0.24,
	Stay = 60,
	Feeding = 0.25,
	Lying = 0,
	Shy = 8,
	Reach = 190,
	Slope = 26,
	Variants = { { Share = 0.34 }, { Share = 0.4, Size = 0.86 }, { Share = 0.26 } },
	Coat = {
		Roughness = 0.62,
		Shag = 0.4,
		-- The eyes of the train.
		Pattern = "Spots",
		PatternSize = 0.088,
		PatternColour = c(0.010, 0.040, 0.150),
		Marks = function(p: Vector3, out: Vector3, part: string, variant: number): number
			if variant == 1 and part == "Train" then
				return soft(0.40, 0.55, p.Z) * soft(-0.4, 0, out.Y)
			end
			return if part == "FanFar" then 1 else 0
		end,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local hen = variant == 2
			local black, white = c(0.014, 0.014, 0.014), c(0.62, 0.58, 0.50)
			if part == "Horn" then
				return c(0.21, 0.18, 0.14)
			elseif part == "Eye" then
				return c(0.012, 0.008, 0.006)
			elseif part == "Ring" then
				return c(0.33, 0.165, 0.030)
			elseif part == "Heart" then
				return c(0.012, 0.055, 0.260)
			elseif part == "Fan" or part == "FanFar" then
				-- Gold green in the middle, bronze between the eyes, green fringes.
				local r = (p - FAN).Magnitude / REACH
				local ray = math.noise(math.atan2(p.X, p.Y - FAN.Y) * 9, 1.7, 0.4)
				local colour = c(0.055, 0.170, 0.050):Lerp(c(0.105, 0.115, 0.030), soft(0.25, 0.65, r))
				colour = colour:Lerp(c(0.070, 0.205, 0.055), soft(0.86, 1, r))
				return times(colour, 1 + 0.6 * ray)
			elseif part == "FanBack" then
				return c(0.32, 0.25, 0.17):Lerp(c(0.150, 0.118, 0.082), soft(0.35, 0.9, (p - FAN).Magnitude / REACH))
			elseif part == "Leg" then
				return (if hen then c(0.24, 0.18, 0.12) else c(0.33, 0.235, 0.135)):Lerp(c(0.12, 0.10, 0.085), soft(0.30, 0.25, p.Y))
			end
			local mottled = uneven(p, 0.045)
			if part == "Crest" then
				return (if hen then c(0.10, 0.075, 0.045) else c(0.020, 0.090, 0.300)):Lerp(black, soft(1.020, 0.990, p.Y) * 0.8)
			elseif part == "Wing" then
				if hen then
					return c(0.175, 0.125, 0.082):Lerp(c(0.085, 0.062, 0.043), mottled * 0.8)
				end
				-- Buff with black bars, and chestnut flight feathers.
				local colour = c(0.50, 0.42, 0.30):Lerp(black, soft(0.50, 0.62, mottled) * 0.9)
				return colour:Lerp(c(0.27, 0.115, 0.035), soft(0.36, 0.46, math.abs(p.X)))
			elseif part == "Tail" then
				return c(0.120, 0.086, 0.058):Lerp(c(0.055, 0.042, 0.032), mottled)
			elseif part == "Train" then
				local colour = c(0.028, 0.105, 0.034):Lerp(c(0.095, 0.095, 0.026), soft(0.45, 0.95, p.Z) * 0.8)
				colour = times(colour, 0.72 + 0.6 * uneven(Vector3.new(p.X * 6, p.Y, p.Z * 0.6), 0.12))
				return colour:Lerp(c(0.10, 0.08, 0.05), soft(0, -0.6, out.Y) * 0.8)
			end
			local face = soft(-0.225, -0.245, p.Z) * soft(0.900, 0.915, p.Y)
			local bars = math.max(soft(0.014, 0.008, far(p, 0.022, 0.963, -0.258)), soft(0.016, 0.009, far(p, 0.022, 0.928, -0.252)))
			if hen then
				local colour = c(0.165, 0.115, 0.075):Lerp(c(0.095, 0.068, 0.047), mottled * 0.7)
				-- A green gloss down the neck, a white face, throat and belly.
				colour = colour:Lerp(c(0.050, 0.130, 0.055), soft(0.60, 0.68, p.Y) * soft(0.90, 0.80, p.Y) * 0.8)
				colour = colour:Lerp(white, soft(0.62, 0.52, p.Y) * soft(0.15, -0.5, out.Y) * 0.75)
				return colour:Lerp(white, math.max(face * soft(0.952, 0.940, p.Y) * 0.7, bars))
			end
			-- Blue down to the breast, green scales on the back, black below.
			local blue = c(0.006, 0.028, 0.220):Lerp(c(0.005, 0.085, 0.210), uneven(p, 0.10) * 0.8)
			local colour = blue:Lerp(c(0.012, 0.090, 0.060), soft(0.62, 0.52, p.Y) * soft(0.1, -0.3, out.Y) * 0.8)
			colour = colour:Lerp(c(0.055, 0.130, 0.032), soft(-0.13, -0.05, p.Z) * soft(0, 0.5, out.Y))
			colour = colour:Lerp(c(0.016, 0.030, 0.022), soft(-0.08, 0.06, p.Z) * soft(0.35, -0.05, out.Y) * 0.9)
			return colour:Lerp(white, bars)
		end,
	},
	Build = function(body: any, level: number, variant: number)
		local hen = variant == 2
		if variant == 3 then
			raise(body, level)
		end
		body.Spine({
			Rows = {
				{ -0.302, 0.934, 0.008, 0.008, 0.008 },
				{ -0.288, 0.938, 0.019, 0.019, 0.018 },
				{ -0.252, 0.946, 0.025, 0.026, 0.025 },
				{ -0.216, 0.930, 0.023, 0.024, 0.025 },
				{ -0.196, 0.862, 0.021, 0.022, 0.024 },
				{ -0.198, 0.760, 0.026, 0.027, 0.030 },
				{ -0.200, 0.655, 0.040, 0.041, 0.048 },
				{ -0.160, 0.560, 0.068, 0.066, 0.080 },
				{ -0.065, 0.500, 0.096, 0.084, 0.108 },
				{ 0.060, 0.480, 0.104, 0.084, 0.108 },
				{ 0.190, 0.482, 0.086, 0.072, 0.080 },
				{ 0.290, 0.492, 0.052, 0.046, 0.048 },
				{ 0.332, 0.494, 0.016, 0.016, 0.016 },
			},
			Head = 4,
			Neck = 8,
			Pivot = { 0.50, -0.12 },
			Sides = ({ 11, 7, 5 })[level],
		})
		body.Horn({ Sides = ({ 6, 4, 3 })[level], Rows = {
			{ 0, 0.934, -0.292, 0.0105, 0.0115 },
			{ 0, 0.926, -0.328, 0.0070, 0.0085 },
			{ 0, 0.908, -0.350, 0.0015, 0.0020 },
		} })
		body.Eyes({ At = Vector3.new(0.0205, 0.948, -0.262), Radius = 0.0062 })
		if level < 3 then
			-- A crest of single shafts with a small vane at the end of each.
			for index = -2, 2 do
				local foot = Vector3.new(0, 0.966, -0.245)
				local way = Vector3.new(0, math.cos(index * 0.36 + 0.25), math.sin(index * 0.36 + 0.25))
				local across = Vector3.new(0, -way.Z, way.Y)
				local long = 0.092 - 0.004 * math.abs(index)
				for side = -1, 1, 2 do
					local out = Vector3.xAxis * side
					local a = body.Point(foot, out, "Crest")
					local b = body.Point(foot + way * long * 0.80 + across * 0.0095, out, "Crest")
					local d = body.Point(foot + way * long * 0.80 - across * 0.0095, out, "Crest")
					local tip = body.Point(foot + way * long, out, "Crest")
					if side < 0 then
						body.Triangle(a, b, d)
						body.Triangle(b, tip, d)
					else
						body.Triangle(a, d, b)
						body.Triangle(b, d, tip)
					end
				end
			end
		end
		body.Legs({ Front = false, Knee = 4, Ankle = 6, Rows = {
			{ 0.470, 0.020, 0.036, 0.056, 0.056, 0.048 },
			{ 0.365, 0.030, 0.028, 0.038, 0.038, 0.055 },
			{ 0.280, 0.048, 0.0115, 0.014, 0.014, 0.055 },
			{ 0.220, 0.062, 0.0120, 0.013, 0.013, 0.054 },
			{ 0.125, 0.044, 0.0085, 0.009, 0.009, 0.053 },
			{ 0.028, 0.022, 0.0100, 0.010, 0.010, 0.052 },
			{ 0.010, -0.010, 0.0220, 0.006, 0.009, 0.052 },
			{ 0.000, -0.068, 0.0300, 0.004, 0.004, 0.052 },
		} })
		if variant == 1 then
			body.Tail({ Part = "Train", Sway = 0.10, Lift = 0, Rows = {
				{ 0.150, 0.530, 0.062, 0.030, 0.045 },
				{ 0.330, 0.520, 0.098, 0.038, 0.040 },
				{ 0.600, 0.440, 0.130, 0.034, 0.030 },
				{ 0.930, 0.300, 0.150, 0.024, 0.020 },
				{ 1.230, 0.175, 0.150, 0.016, 0.014 },
				{ 1.470, 0.100, 0.115, 0.010, 0.010 },
				{ 1.580, 0.080, 0.040, 0.005, 0.005 },
			} })
		else
			-- The brown tail, short on a hen, and the prop behind the fan of a cock.
			body.Tail({ Sway = 0.15, Lift = 0.1, Rows = {
				{ 0.270, 0.494, 0.046, 0.026, 0.026 },
				{ 0.420, if hen then 0.465 else 0.560, 0.064, 0.012, 0.012 },
				{ 0.600, if hen then 0.420 else 0.660, 0.056, 0.005, 0.005 },
				{ 0.640, if hen then 0.410 else 0.680, 0.016, 0.003, 0.003 },
			} })
		end
		body.Wings({
			Shoulder = Vector3.new(0.066, 0.560, -0.105),
			Elbow = { 0.230, 0.005 },
			Wrist = { 0.380, -0.065 },
			Tip = 0.720,
			Rows = {
				{ 0.0, -0.140, 0.100, 0.018 },
				{ 0.5, -0.110, 0.140, 0.019 },
				{ 1.0, -0.050, 0.165, 0.017 },
				{ 1.5, -0.080, 0.160, 0.014 },
				{ 2.0, -0.110, 0.145, 0.011 },
				{ 2.5, -0.085, 0.135, 0.007 },
				{ 3.0, 0.030, 0.110, 0.002 },
			},
		})
	end,
}

return Peafowl
