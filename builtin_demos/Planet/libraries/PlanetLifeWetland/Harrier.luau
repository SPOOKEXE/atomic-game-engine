--!strict
-- A marsh harrier: long narrow wings and a long tail, low over the reeds and back again, more gliding than beating. The
-- hen is chocolate brown with a cream crown, the cock has grey in wings and tail and black tips.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tones = require(script.Parent.Tones)

local c, soft = Color3.new, Tones.Soft

local Harrier: Kinds.Species = {
	Name = "Wetland Harrier",
	Rig = "Bird",
	Way = "Circle",
	PerKm2 = 7,
	Count = { 1, 2 },
	Spread = 55,
	Roam = 160,
	Length = 0.45,
	Size = { 1.3, 1.45 },
	Speed = { 0.4, 0.9, 1.8 },
	Stride = { 0.28, 0.45, 0.7 },
	Lift = 0.04,
	Lie = 0.05,
	Shy = 0,
	Reach = 420,
	Air = { Height = { 5, 12 }, Speed = 7, Beat = 2.1 },
	Variants = { { Share = 0.5 }, { Share = 0.5, Size = 0.92 } },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.040,
		PatternColour = c(0.035, 0.022, 0.014),
		Roughness = 0.85,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local hen = variant == 1
			local brown, cream = c(0.095, 0.050, 0.026), c(0.55, 0.44, 0.27)
			local grey, black = c(0.27, 0.28, 0.30), c(0.014, 0.013, 0.014)
			if part == "Horn" then
				return black
			elseif part == "Eye" then
				return if hen then c(0.10, 0.05, 0.01) else c(0.50, 0.33, 0.03)
			elseif part == "Leg" then
				return c(0.16, 0.075, 0.035):Lerp(c(0.55, 0.36, 0.04), soft(0.085, 0.07, p.Y))
			elseif part == "Wing" then
				local span = math.abs(p.X)
				local tip = soft(0.40, 0.45, span)
				if hen then
					local front = soft(-0.035, -0.055, p.Z) * soft(0.30, 0.2, span)
					return Tones.Worn(brown, p, 0.08, 0.3):Lerp(cream, front * 0.6):Lerp(c(0.045, 0.028, 0.018), math.max(tip, soft(0.05, 0.08, p.Z)) * 0.7)
				end
				-- A grey hand and hind edge behind a brown shoulder.
				local shoulder = soft(0.26, 0.20, span) * soft(0.045, 0.02, p.Z)
				local plain = if out.Y > 0 then grey else c(0.50, 0.49, 0.47)
				return plain:Lerp(c(0.13, 0.066, 0.032), shoulder):Lerp(black, tip)
			elseif part == "Tail" then
				return if hen then c(0.17, 0.085, 0.040) else grey
			end
			local colour = Tones.Worn(if hen then brown else c(0.15, 0.072, 0.034), p, 0.06, 0.3)
			local head = soft(-0.115, -0.150, p.Z)
			if hen then
				-- Cream crown and throat with a dark band through the eye between them.
				local band = soft(0.013, 0.008, math.abs(p.Y - 0.240)) * soft(0.012, 0.018, math.abs(p.X))
				return colour:Lerp(cream, head * (1 - band))
			end
			return colour:Lerp(c(0.36, 0.27, 0.17), soft(-0.06, -0.12, p.Z) * 0.8)
		end,
		Marks = function(p: Vector3, _out: Vector3, part: string): number
			return if part == "Body" then soft(-0.13, -0.07, p.Z) * 0.5 elseif part == "Wing" or part == "Tail" then 0.45 else 0
		end,
	},
	Build = function(body: any)
		body.Spine({
			Rows = {
				{ -0.234, 0.234, 0.010, 0.010, 0.012 },
				{ -0.214, 0.241, 0.024, 0.022, 0.024 },
				{ -0.180, 0.246, 0.031, 0.029, 0.031 },
				{ -0.140, 0.238, 0.032, 0.031, 0.035 },
				{ -0.086, 0.222, 0.049, 0.043, 0.052 },
				{ -0.005, 0.206, 0.061, 0.050, 0.060 },
				{ 0.085, 0.200, 0.051, 0.040, 0.046 },
				{ 0.165, 0.197, 0.029, 0.023, 0.025 },
				{ 0.205, 0.196, 0.010, 0.009, 0.009 },
			},
			Head = 4,
			Neck = 5,
		})
		body.Horn({ Rows = {
			{ 0, 0.235, -0.226, 0.0100, 0.0125 },
			{ 0, 0.229, -0.246, 0.0072, 0.0100 },
			{ 0, 0.215, -0.256, 0.0020, 0.0040 },
		} })
		body.Eyes({ At = Vector3.new(0.0245, 0.249, -0.200), Radius = 0.0056 })
		body.Legs({ Front = false, Knee = 3, Ankle = 4, Rows = {
			{ 0.190, 0.015, 0.026, 0.038, 0.036, 0.032 },
			{ 0.125, 0.025, 0.013, 0.018, 0.018, 0.034 },
			{ 0.080, 0.034, 0.0070, 0.0080, 0.0080, 0.034 },
			{ 0.014, 0.010, 0.0066, 0.0070, 0.0070, 0.034 },
			{ 0.000, -0.034, 0.0170, 0.0040, 0.0040, 0.034 },
		} })
		body.Tail({ Sway = 0.12, Lift = 0, Rows = {
			{ 0.155, 0.198, 0.028, 0.014, 0.014 },
			{ 0.250, 0.196, 0.038, 0.007, 0.007 },
			{ 0.360, 0.193, 0.050, 0.004, 0.004 },
			{ 0.415, 0.191, 0.042, 0.002, 0.002 },
		} })
		body.Wings({
			Shoulder = Vector3.new(0.045, 0.232, -0.055),
			Elbow = { 0.215, 0.000 },
			Wrist = { 0.375, -0.068 },
			Tip = 0.66,
			Rows = {
				{ 0.0, -0.092, 0.080, 0.013 },
				{ 0.5, -0.066, 0.108, 0.014 },
				{ 1.0, -0.030, 0.118, 0.012 },
				{ 1.5, -0.066, 0.110, 0.010 },
				{ 2.0, -0.106, 0.092, 0.008 },
				{ 2.4, -0.096, 0.080, 0.006 },
				{ 2.8, -0.050, 0.066, 0.004 },
				{ 3.0, 0.008, 0.052, 0.002 },
			},
		})
	end,
}

return Harrier
