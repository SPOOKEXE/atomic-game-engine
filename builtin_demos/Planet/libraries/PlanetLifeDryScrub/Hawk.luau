--!strict
-- A broad-winged hawk of open country that circles over the bushes: brown above, pale and streaked below, dark at the
-- wing's front and tips, with a short fan of a tail in rust-red.

local Fur = require(script.Parent.Parent.PlanetLife.Fur)
local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)

local c, soft = Color3.new, Fur.Soft

-- The feathers of the hand: where the front of its root is along z, how far out it ends (as `Wings` counts places), and
-- where along z.
local FINGERS = {
	{ -0.118, 2.86, -0.128 },
	{ -0.080, 2.98, -0.070 },
	{ -0.042, 3.00, 0.000 },
	{ -0.004, 2.92, 0.062 },
	{ 0.034, 2.76, 0.112 },
}

local Hawk: Kinds.Species = {
	Name = "Scrub Hawk",
	Rig = "Bird",
	Way = "Circle",
	PerKm2 = 6,
	Count = { 1, 2 },
	Spread = 60,
	Roam = 170,
	Length = 0.44,
	Size = { 1.35, 1.6 },
	Speed = { 0.4, 0.9, 1.8 },
	Stride = { 0.28, 0.45, 0.7 },
	Lift = 0.04,
	Lie = 0.05,
	Shy = 0,
	Reach = 480,
	Air = { Height = { 13, 27 }, Speed = 8, Beat = 2.2 },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.042,
		PatternColour = c(0.050, 0.032, 0.020),
		Roughness = 0.85,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			local brown, dark, cream = c(0.150, 0.088, 0.046), c(0.030, 0.021, 0.016), c(0.56, 0.47, 0.35)
			if part == "Horn" then
				return c(0.035, 0.033, 0.035):Lerp(c(0.50, 0.34, 0.05), soft(-0.232, -0.224, p.Z))
			elseif part == "Eye" then
				return c(0.14, 0.065, 0.015)
			elseif part == "Leg" then
				return cream:Lerp(c(0.52, 0.34, 0.05), soft(0.085, 0.070, p.Y))
			elseif part == "Tail" then
				-- Rust with one dark bar before a pale edge.
				local rust = if out.Y > 0 then Fur.Worn(c(0.270, 0.098, 0.038), p, 0.03, 0.25) else c(0.50, 0.27, 0.155)
				return rust:Lerp(dark, soft(0.014, 0.007, math.abs(p.Z - 0.338)) * 0.8)
			elseif part == "Finger" then
				return if out.Y > 0 then dark else cream:Lerp(dark, soft(0.48, 0.55, math.abs(p.X)))
			elseif part == "Wing" then
				local far = math.abs(p.X)
				if out.Y > 0 then
					return Fur.Worn(brown, p, 0.07, 0.35):Lerp(dark, math.max(soft(0.04, 0.09, p.Z) * 0.65, soft(0.42, 0.48, far) * 0.7))
				end
				-- From below: a dark bar along the front of the arm, cream with thin bars behind it, and a dark hem.
				local bars = 0.5 + 0.5 * math.sin(p.Z * 210)
				local colour = cream:Lerp(c(0.24, 0.155, 0.09), bars * soft(0.0, 0.03, p.Z) * 0.55)
				colour = colour:Lerp(brown, soft(-0.050, -0.066, p.Z) * soft(0.36, 0.30, far))
				colour = colour:Lerp(dark, soft(0.105, 0.125, p.Z) * soft(0.45, 0.35, far) * 0.8)
				-- The mark at the wrist.
				return colour:Lerp(dark, soft(0.050, 0.030, (Vector3.new(far, 0, p.Z) - Vector3.new(0.40, 0, -0.085)).Magnitude) * 0.85)
			end
			-- Pale below with a band of streaks over the belly, a brown head.
			local colour = Fur.Worn(brown, p, 0.05, 0.35):Lerp(cream, soft(0.05, -0.35, out.Y) * soft(-0.165, -0.130, p.Z))
			local streak = soft(0.05, 0.3, math.noise(p.X * 90, p.Y * 40, p.Z * 22)) * soft(0.055, 0.025, math.abs(p.Z - 0.02)) * soft(0, -0.4, out.Y)
			return colour:Lerp(c(0.115, 0.064, 0.034), streak * 0.9)
		end,
		Marks = function(p: Vector3, out: Vector3, part: string): number
			return if part == "Body" then soft(-0.13, -0.07, p.Z) * soft(-0.2, 0.2, out.Y) * 0.6 elseif part == "Wing" and out.Y > 0 then 0.5 else 0.08
		end,
	},
	Build = function(body: any, level: number)
		body.Spine({
			Rows = {
				{ -0.226, 0.236, 0.012, 0.012, 0.014 },
				{ -0.206, 0.243, 0.028, 0.025, 0.028 },
				{ -0.172, 0.248, 0.036, 0.033, 0.036 },
				{ -0.130, 0.239, 0.038, 0.036, 0.042 },
				{ -0.076, 0.222, 0.061, 0.050, 0.064 },
				{ 0.005, 0.207, 0.074, 0.057, 0.072 },
				{ 0.090, 0.201, 0.060, 0.045, 0.054 },
				{ 0.165, 0.198, 0.033, 0.025, 0.029 },
				{ 0.200, 0.197, 0.011, 0.009, 0.010 },
			},
			Head = 4,
			Neck = 5,
		})
		body.Horn({ Rows = {
			{ 0, 0.238, -0.218, 0.0115, 0.0145 },
			{ 0, 0.232, -0.242, 0.0080, 0.0115 },
			{ 0, 0.214, -0.254, 0.0020, 0.0045 },
		} })
		body.Eyes({ At = Vector3.new(0.0280, 0.251, -0.192), Radius = 0.0062 })
		if level == 1 then
			body.Legs({ Front = false, Knee = 3, Ankle = 4, Rows = {
				{ 0.185, 0.015, 0.030, 0.042, 0.040, 0.036 },
				{ 0.120, 0.025, 0.016, 0.021, 0.021, 0.038 },
				{ 0.075, 0.034, 0.0080, 0.0090, 0.0090, 0.038 },
				{ 0.014, 0.010, 0.0075, 0.0080, 0.0080, 0.038 },
				{ 0.000, -0.036, 0.0190, 0.0045, 0.0045, 0.038 },
			} })
		end
		-- Spread as a fan.
		body.Tail({ Sway = 0.12, Lift = 0, Rows = {
			{ 0.110, 0.200, 0.046, 0.016, 0.016 },
			{ 0.210, 0.197, 0.070, 0.008, 0.008 },
			{ 0.310, 0.193, 0.116, 0.004, 0.004 },
			{ 0.360, 0.191, 0.124, 0.002, 0.002 },
			{ 0.376, 0.190, 0.080, 0.001, 0.001 },
		} })
		local shoulder, elbow, wrist, tip = Vector3.new(0.050, 0.238, -0.050), { 0.225, -0.012 }, { 0.390, -0.070 }, 0.70
		body.Wings({ Shoulder = shoulder, Elbow = elbow, Wrist = wrist, Tip = tip, Rows = {
			{ 0.00, -0.090, 0.112, 0.015 },
			{ 0.50, -0.074, 0.142, 0.016 },
			{ 1.00, -0.056, 0.156, 0.014 },
			{ 1.50, -0.086, 0.150, 0.011 },
			{ 2.00, -0.118, 0.128, 0.009 },
			{ 2.30, -0.117, 0.098, 0.006 },
			{ 2.50, -0.110, 0.066, 0.003 },
		} })
		for index, finger in FINGERS do
			-- Far off every second one makes the outline.
			if level > 2 and index % 2 == 0 then
				continue
			end
			local root, far, back = finger[1], finger[2], finger[3]
			local wide = if level > 2 then 0.060 else 0.040
			body.Wings({ Part = "Finger", Shoulder = shoulder, Elbow = elbow, Wrist = wrist, Tip = tip, Rows = {
				{ 2.35, root, root + wide, 0.0030 },
				{ 2.35 + (far - 2.35) * 0.6, root + (back - root) * 0.55, root + (back - root) * 0.55 + wide * 0.95, 0.0025 },
				{ far, back + wide * 0.35, back + wide * 0.6, 0.0010 },
			} })
		end
	end,
}

return Hawk
