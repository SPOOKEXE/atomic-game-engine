--!strict
-- The moose: a bull with palms on his head, a cow and a red-brown calf. Taller than a rider on a horse, legs longer than
-- the trunk is deep, a hump over the shoulders and a nose that hangs over the mouth.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tools = require(script.Parent.Tools)

local c, soft = Color3.new, Tools.Soft

-- The rim of the right palm as {x, z, how much it curls up}, from its inner front corner round to its inner back one.
local PALM = {
	{ 0.28, -1.28, 0 },
	{ 0.31, -1.55, 0.10 },
	{ 0.42, -1.38, 0 },
	{ 0.50, -1.60, 0.12 },
	{ 0.57, -1.38, 0 },
	{ 0.72, -1.50, 0.12 },
	{ 0.73, -1.27, 0.02 },
	{ 0.90, -1.30, 0.12 },
	{ 0.80, -1.12, 0.03 },
	{ 0.96, -1.08, 0.12 },
	{ 0.80, -0.96, 0.03 },
	{ 0.92, -0.85, 0.10 },
	{ 0.72, -0.83, 0.03 },
	{ 0.72, -0.68, 0.08 },
	{ 0.54, -0.78, 0.01 },
	{ 0.35, -1.06, 0 },
}

-- A palm is a bowl that rises outwards and to the back.
local function palm(x: number, z: number, curl: number): Vector3
	return Vector3.new(x, 1.96 + 0.50 * math.max(x - 0.28, 0) + 0.52 * math.max(z + 1.30, 0) + curl, z)
end

local Moose: Kinds.Species = {
	Name = "Boreal Moose",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 16,
	Count = { 1, 3 },
	Spread = 12,
	Roam = 90,
	Length = 2.7,
	Size = { 0.95, 1.08 },
	Speed = { 1.3, 3.6, 11 },
	Stride = { 1.75, 3.1, 5.0 },
	Lift = 0.2,
	Feed = { 0.8, -0.2, 0.25 },
	Lie = 0.78,
	Stay = 90,
	Feeding = 0.65,
	Lying = 0.2,
	Shy = 20,
	Reach = 400,
	Slope = 26,
	Wade = 0.9,
	Variants = { { Share = 0.4 }, { Share = 0.4, Size = 0.9 }, { Share = 0.2, Size = 0.55 } },
	Coat = {
		Roughness = 0.88,
		Shag = 2,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			if part == "Horn" then
				return c(0.30, 0.215, 0.125):Lerp(c(0.46, 0.38, 0.26), soft(0.6, 0.9, math.abs(p.X)))
			elseif part == "Eye" then
				return c(0.012, 0.008, 0.005)
			end
			local calf = variant == 3
			local dark = if calf then c(0.20, 0.095, 0.042) else c(0.048, 0.031, 0.021)
			local warm = if calf then c(0.27, 0.14, 0.065) elseif variant == 2 then c(0.115, 0.072, 0.045) else c(0.088, 0.053, 0.032)
			local pale = if calf then c(0.32, 0.20, 0.12) else c(0.27, 0.225, 0.17)
			if part == "Leg" then
				-- Dark thighs, and long stockings of pale grey.
				local colour = Tools.Locks(dark:Lerp(warm, soft(-0.2, 0.65, out.Y)), p, 0.22, 0.55)
				colour = colour:Lerp(pale, soft(1.02, 0.72, p.Y + 0.1 * math.noise(p.Z * 9, p.X * 9)) * 0.92)
				colour = colour:Lerp(pale:Lerp(dark, 0.6), soft(0.62, 0.52, p.Y) * soft(0.1, -0.8, out.Z) * 0.5)
				return colour:Lerp(c(0.018, 0.015, 0.013), soft(0.10, 0.075, p.Y))
			elseif part == "Ear" then
				return warm:Lerp(pale, soft(0.1, -0.5, out.Z) * 0.75)
			elseif part == "Tail" then
				return dark
			end
			-- Nearly black on belly and shoulder, browner along the back, grizzled over the hump.
			local colour = dark:Lerp(warm, soft(-0.2, 0.65, out.Y))
			local hump = soft(0.25, -0.1, p.Z) * soft(-0.95, -0.5, p.Z) * soft(0.3, 0.9, out.Y)
			colour = colour:Lerp(c(0.17, 0.125, 0.085), hump * (if calf then 0.15 else 0.4))
			colour = colour:Lerp(pale, soft(-0.7, -0.95, out.Y) * soft(0.25, 0.6, p.Z) * 0.6)
			colour = Tools.Locks(colour, p, 0.22, 0.55)
			if part == "Lock" then
				return colour:Lerp(if math.noise(p.X * 27, p.Y * 27, p.Z * 27) > 0 then warm else dark, 0.4)
			end
			-- The long face is greyer towards the nose, with a black slit for the nostril.
			if p.Z < -1.2 then
				colour = colour:Lerp(c(0.155, 0.115, 0.085), soft(-1.35, -1.72, p.Z) * 0.8)
				local hole = (Vector3.new(math.abs(p.X), p.Y, p.Z) - Vector3.new(0.074, 1.420, -1.785)).Magnitude
				colour = colour:Lerp(c(0.01, 0.008, 0.007), soft(0.05, 0.025, hole))
				colour = colour:Lerp(dark, soft(0.10, 0.05, (Vector3.new(math.abs(p.X), p.Y, p.Z) - Vector3.new(0.085, 1.755, -1.33)).Magnitude) * 0.6)
			end
			return colour
		end,
	},
	Build = function(body: any, level: number, variant: number)
		local calf = variant == 3
		-- A calf has a short face and hardly a hump.
		local nose = if calf then 0.17 else 0
		local hump = if calf then 0.72 elseif variant == 2 then 0.92 else 1
		local rows = {
			{ -1.840 + nose, 1.330 + nose * 0.6, 0.030, 0.035, 0.035 },
			{ -1.815 + nose, 1.375 + nose * 0.6, 0.082, 0.085, 0.085 },
			{ -1.700 + nose * 0.8, 1.480 + nose * 0.5, 0.098, 0.098, 0.150 },
			{ -1.550 + nose * 0.5, 1.590 + nose * 0.3, 0.070, 0.078, 0.128 },
			{ -1.350, 1.705, 0.086, 0.094, 0.150 },
			{ -1.190, 1.780, 0.098, 0.094, 0.165 },
			{ -1.040, 1.735, 0.102, 0.158, 0.185 },
			{ -0.850, 1.620, 0.142, 0.268, 0.270 },
			{ -0.620, 1.500, 0.195, 0.400 * hump, 0.380 },
			{ -0.380, 1.470, 0.240, 0.470 * hump, 0.445 },
			{ -0.060, 1.430, 0.270, 0.440 * hump, 0.445 },
			{ 0.280, 1.410, 0.262, 0.370, 0.385 },
			{ 0.560, 1.405, 0.235, 0.325, 0.310 },
			{ 0.760, 1.365, 0.150, 0.250, 0.260 },
			{ 0.860, 1.310, 0.040, 0.090, 0.110 },
		}
		body.Spine({
			Rows = rows,
			Head = 7,
			Neck = 9,
			Pivot = { 1.36, -0.56 },
		})
		body.Legs({
			Front = true,
			Knee = 5,
			Ankle = 7,
			Rows = {
				{ 1.480, -0.400, 0.050, 0.200, 0.190, 0.130 },
				{ 1.200, -0.435, 0.085, 0.165, 0.165, 0.165 },
				{ 0.940, -0.470, 0.058, 0.075, 0.088, 0.168 },
				{ 0.740, -0.495, 0.043, 0.052, 0.054, 0.160 },
				{ 0.580, -0.508, 0.042, 0.052, 0.044, 0.156 },
				{ 0.320, -0.488, 0.026, 0.028, 0.032, 0.152 },
				{ 0.170, -0.480, 0.031, 0.031, 0.040, 0.150 },
				{ 0.078, -0.522, 0.034, 0.046, 0.034, 0.150 },
				{ 0.000, -0.524, 0.048, 0.086, 0.036, 0.150 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 5,
			Ankle = 7,
			Rows = {
				{ 1.500, 0.540, 0.060, 0.230, 0.200, 0.120 },
				{ 1.210, 0.490, 0.112, 0.225, 0.230, 0.145 },
				{ 0.980, 0.510, 0.075, 0.130, 0.125, 0.160 },
				{ 0.810, 0.600, 0.047, 0.066, 0.060, 0.156 },
				{ 0.690, 0.665, 0.041, 0.048, 0.052, 0.152 },
				{ 0.370, 0.636, 0.027, 0.029, 0.034, 0.147 },
				{ 0.170, 0.612, 0.031, 0.031, 0.040, 0.145 },
				{ 0.078, 0.570, 0.034, 0.046, 0.034, 0.145 },
				{ 0.000, 0.568, 0.047, 0.086, 0.036, 0.145 },
			},
		})
		body.Tail({ Sway = 0.4, Rows = {
			{ 0.810, 1.480, 0.040, 0.034, 0.034 },
			{ 0.880, 1.390, 0.034, 0.030, 0.030 },
			{ 0.900, 1.310, 0.006, 0.006, 0.006 },
		} })
		if level == 1 then
			Tools.Fur(body, rows, -1.0, 0.35, 92, 0.21)
		end
		body.Ears({ Foot = Vector3.new(0.075, 1.865, -1.145), Tip = Vector3.new(0.255, 2.020, -1.060), Wide = 0.062 })
		body.Eyes({ At = Vector3.new(0.079, 1.752, -1.335), Radius = 0.019 })
		if calf then
			return
		end
		-- The bell that hangs from the throat.
		body.Ball({ At = Vector3.new(0, if variant == 1 then 1.510 else 1.570, -1.130), Radius = if variant == 1 then Vector3.new(0.034, 0.190, 0.062) else Vector3.new(0.022, 0.110, 0.036) })
		if variant == 1 then
			body.Horn({ Pair = true, Sides = if level == 1 then 6 else 3, Rows = {
				{ 0.050, 1.850, -1.230, 0.034, 0.034 },
				{ 0.180, 1.905, -1.255, 0.031, 0.034 },
				{ 0.310, 1.965, -1.245, 0.028, 0.050 },
				{ 0.480, 2.125, -1.160, 0.014, 0.080 },
			} })
			for side = -1, 1, 2 do
				local turn = Vector3.new(side, 1, 1)
				local rim: { Vector3 } = {}
				for index, one in PALM do
					rim[index] = palm(one[1], one[2], one[3]) * turn
				end
				Tools.Plate(body, palm(0.58, -1.10, -0.02) * turn, rim, 0.016)
			end
		end
	end,
}

return Moose
