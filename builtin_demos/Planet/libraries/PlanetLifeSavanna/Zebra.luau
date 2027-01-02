--!strict
-- Zebras in a large herd, as tall as the largest there are, or the grass would hide them. The stripes of trunk and neck
-- are the shader's; those of the legs lie across them, so they are painted on ring by ring.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tones = require(script.Parent.Tones)

local c, soft = Color3.new, Tones.Soft

local WHITE, BLACK = c(0.50, 0.455, 0.385), c(0.020, 0.017, 0.016)

local FRONT = {
	{ 1.160, -0.390, 0.060, 0.110, 0.110, 0.060 },
	{ 1.000, -0.430, 0.076, 0.155, 0.155, 0.112 },
	{ 0.840, -0.455, 0.074, 0.142, 0.146, 0.120 },
	{ 0.680, -0.480, 0.062, 0.092, 0.100, 0.130 },
	{ 0.540, -0.500, 0.046, 0.056, 0.058, 0.136 },
	{ 0.420, -0.520, 0.043, 0.050, 0.044, 0.130 },
	{ 0.300, -0.500, 0.029, 0.031, 0.038, 0.126 },
	{ 0.200, -0.497, 0.027, 0.029, 0.037, 0.124 },
	{ 0.125, -0.505, 0.033, 0.034, 0.042, 0.124 },
	{ 0.060, -0.545, 0.033, 0.042, 0.040, 0.124 },
	{ 0.000, -0.570, 0.049, 0.068, 0.048, 0.124 },
}
local HIND = {
	{ 1.110, 0.420, 0.080, 0.140, 0.130, 0.090 },
	{ 0.950, 0.420, 0.102, 0.210, 0.205, 0.150 },
	{ 0.820, 0.420, 0.100, 0.198, 0.200, 0.146 },
	{ 0.700, 0.430, 0.082, 0.138, 0.140, 0.134 },
	{ 0.560, 0.500, 0.052, 0.074, 0.068, 0.138 },
	{ 0.430, 0.585, 0.041, 0.045, 0.052, 0.130 },
	{ 0.320, 0.570, 0.031, 0.034, 0.042, 0.127 },
	{ 0.210, 0.555, 0.028, 0.031, 0.039, 0.125 },
	{ 0.125, 0.540, 0.033, 0.034, 0.042, 0.125 },
	{ 0.060, 0.498, 0.033, 0.042, 0.040, 0.125 },
	{ 0.000, 0.475, 0.049, 0.068, 0.048, 0.125 },
}

-- Which level is being built: the bands of the legs are narrower than what the coarser meshes can hold.
local built = 1

-- Black and white by turns from ring to ring of the near mesh, whose rings lie as `Body` lays them: even shares of the
-- rows. 0 is white and 1 is black.
local function band(rows: { { number } }, height: number): number
	local steps = math.floor((#rows - 1) * 2.4 * 0.8 + 0.5)
	local index = 1
	while index < #rows - 1 and rows[index + 1][1] > height do
		index += 1
	end
	local above, below = rows[index][1], rows[index + 1][1]
	local ring = (index - 1 + math.clamp((above - height) / (above - below), 0, 1)) / (#rows - 1) * steps
	return math.floor(ring + 0.5) % 2
end

local Zebra: Kinds.Species = {
	Name = "Savanna Zebra",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 4,
	Count = { 8, 16 },
	Spread = 24,
	Roam = 110,
	Length = 2.15,
	Size = { 1.26, 1.40 },
	Speed = { 1.25, 3.5, 13 },
	Stride = { 1.5, 2.6, 5.0 },
	Lift = 0.10,
	Feed = { 1.46, -0.45 },
	Lie = 0.52,
	Stay = 85,
	Feeding = 0.45,
	Lying = 0.06,
	Shy = 22,
	Reach = 420,
	Slope = 20,
	Variants = { { Share = 0.8 }, { Share = 0.2, Size = 0.64 } },
	Coat = {
		Pattern = "Stripes",
		PatternSize = 0.135,
		PatternColour = BLACK,
		Roughness = 0.85,
		Shag = 0.5,
		Marks = function(p: Vector3, out: Vector3, part: string): number
			if part == "Leg" then
				return soft(0.70, 0.78, p.Y)
			elseif part == "Body" then
				-- Not on the muzzle, and out towards the belly.
				return soft(-1.32, -1.24, p.Z) * soft(0.92, 0.70, out.Z * soft(0, 0.1, p.Z)) * (1 - soft(-0.80, -0.97, out.Y) * soft(-0.6, -0.4, p.Z) * 0.85)
			end
			return 0
		end,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Eye" then
				return c(0.010, 0.007, 0.005)
			end
			-- White fur, yellowed on the back and dusty below. A foal is brown and white.
			local white = Tones.Worn(if variant == 2 then c(0.46, 0.37, 0.26) else WHITE, p, 0.2, 0.2)
			white = white:Lerp(c(0.36, 0.26, 0.155), soft(1.02, 1.26, p.Y) * soft(-0.5, -0.2, p.Z) * 0.4)
			white = white:Lerp(c(0.34, 0.25, 0.16), soft(0.45, 0.05, p.Y) * 0.45)
			if part == "Leg" then
				local rows = if p.Z < 0 then FRONT else HIND
				local much = soft(0.78, 0.70, p.Y) * soft(0.75, 0.2, -out.X * math.sign(p.X))
				local black = if built == 1 then band(rows, p.Y) else 0.42
				return white:Lerp(BLACK, black * much):Lerp(c(0.030, 0.025, 0.022), soft(0.075, 0.055, p.Y))
			elseif part == "Mane" then
				-- The stripes of the neck go on in it, and its edge is dark.
				return white:Lerp(BLACK, math.floor((p.Z + 1.06) / 0.08 + 0.5) % 2)
			elseif part == "Tail" then
				return white:Lerp(BLACK, soft(0.80, 0.70, p.Y))
			elseif part == "Ear" then
				return white:Lerp(BLACK, math.max(soft(1.70, 1.73, p.Y), soft(0.3, -0.3, -out.Z) * 0.5))
			end
			-- Behind, where the shader's stripes would run round the tail like a target, they lie level.
			white = white:Lerp(BLACK, soft(0.70, 0.92, out.Z * soft(0, 0.1, p.Z)) * soft(-0.3, 0.3, math.sin(p.Y * 46)))
			-- A black muzzle, with brown above it.
			white = white:Lerp(c(0.13, 0.075, 0.045), soft(-1.24, -1.31, p.Z))
			return white:Lerp(c(0.022, 0.018, 0.017), soft(-1.31, -1.35, p.Z))
		end,
	},
	Build = function(body: any, level: number, _variant: number)
		built = level
		body.Spine({
			Rows = {
				{ -1.420, 1.215, 0.044, 0.040, 0.048 },
				{ -1.370, 1.240, 0.060, 0.054, 0.066 },
				{ -1.250, 1.325, 0.056, 0.064, 0.078 },
				{ -1.100, 1.435, 0.082, 0.082, 0.122 },
				{ -0.980, 1.490, 0.078, 0.082, 0.150 },
				{ -0.870, 1.385, 0.080, 0.118, 0.148 },
				{ -0.720, 1.215, 0.096, 0.160, 0.195 },
				{ -0.510, 1.060, 0.160, 0.215, 0.300 },
				{ -0.260, 0.975, 0.215, 0.280, 0.345 },
				{ 0.080, 0.935, 0.262, 0.275, 0.335 },
				{ 0.380, 0.960, 0.250, 0.300, 0.325 },
				{ 0.590, 0.955, 0.210, 0.270, 0.290 },
				{ 0.740, 0.910, 0.090, 0.150, 0.160 },
			},
			Head = 5,
			Neck = 8,
			Pivot = { 0.94, -0.46 },
		})
		body.Legs({ Front = true, Knee = 6, Ankle = 9, Rows = FRONT })
		body.Legs({ Front = false, Knee = 6, Ankle = 9, Rows = HIND })
		body.Tail({ Rows = {
			{ 0.690, 1.100, 0.030, 0.026, 0.026 },
			{ 0.780, 0.960, 0.022, 0.020, 0.020 },
			{ 0.800, 0.740, 0.028, 0.030, 0.030 },
			{ 0.810, 0.560, 0.034, 0.036, 0.036 },
			{ 0.815, 0.360, 0.006, 0.006, 0.006 },
		} })
		body.Blade({ Part = "Mane", Thick = 0.020, Rows = {
			{ -1.060, 1.520, 1.590, -1.080 },
			{ -0.940, 1.540, 1.665, -0.915 },
			{ -0.780, 1.375, 1.500, -0.725 },
			{ -0.620, 1.255, 1.360, -0.560 },
			{ -0.440, 1.210, 1.265, -0.400 },
		} })
		body.Ears({ Foot = Vector3.new(0.052, 1.550, -0.985), Tip = Vector3.new(0.098, 1.740, -0.975), Wide = 0.042 })
		body.Eyes({ At = Vector3.new(0.074, 1.450, -1.125), Radius = 0.019 })
	end,
}

return Zebra
