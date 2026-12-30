--!strict
-- Macaws: great parrots with tails longer than themselves, scarlet ones and blue and gold ones. Twos and threes of
-- them look for fallen fruit on the ground, where the crowns do not hide them, and fly on low between the trunks.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local soft = require(script.Parent.Tones).Soft

local c = Color3.new

local Macaw: Kinds.Species = {
	Name = "Rain Forest Macaw",
	Rig = "Bird",
	Way = "Flock",
	PerKm2 = 75,
	Count = { 2, 4 },
	Spread = 5,
	Roam = 55,
	Length = 0.45,
	Size = { 1.2, 1.35 },
	Speed = { 0.22, 0.5, 1.2 },
	Stride = { 0.15, 0.25, 0.40 },
	Lift = 0.03,
	Feed = { 0.36, -0.1, 0 },
	Lie = 0.02,
	Stay = 22,
	Feeding = 0.6,
	Shy = 7,
	Reach = 170,
	Slope = 30,
	Air = { Height = { 3.5, 7 }, Speed = 6.8, Beat = 2.6 },
	Variants = { { Share = 0.7 }, { Share = 0.3 } },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.028,
		PatternColour = c(0.05, 0.03, 0.03),
		Roughness = 0.7,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local black = c(0.014, 0.013, 0.014)
			if part == "Jaw" or part == "Eye" then
				return black
			elseif part == "Horn" then
				return if variant == 1 then c(0.66, 0.58, 0.45) else black
			elseif part == "Leg" then
				return c(0.05, 0.045, 0.045)
			end
			local face = c(0.70, 0.64, 0.58)
			local x = math.abs(p.X)
			if variant == 1 then
				local red, gold, blue = c(0.62, 0.018, 0.010), c(0.80, 0.40, 0.012), c(0.012, 0.085, 0.42)
				if part == "Wing" then
					-- Red at the shoulder, a band of gold, and blue feathers of flight. From below they are red.
					if out.Y < -0.1 then
						return red:Lerp(c(0.40, 0.045, 0.015), soft(0, 0.05, p.Z))
					end
					local behind = p.Z + 0.35 * math.max(x - 0.30, 0)
					local colour = red:Lerp(gold, soft(-0.050, -0.030, behind))
					colour = colour:Lerp(c(0.03, 0.16, 0.05), soft(-0.005, 0.010, behind))
					colour = colour:Lerp(blue, soft(0.012, 0.030, behind))
					return colour:Lerp(blue, soft(0.36, 0.42, x))
				elseif part == "Tail" then
					return red:Lerp(c(0.30, 0.012, 0.015), soft(0.25, 0.65, p.Z))
				end
				local rump = soft(0.10, 0.15, p.Z) * soft(-0.2, 0.3, out.Y)
				local colour = red:Lerp(c(0.02, 0.09, 0.30), rump * 0.85)
				return colour:Lerp(face, soft(-0.150, -0.165, p.Z) * soft(0.165, 0.152, p.Y) * soft(0.2, 0.6, math.abs(out.X)))
			end
			local blue, gold = c(0.010, 0.17, 0.50), c(0.82, 0.38, 0.010)
			if part == "Wing" or part == "Tail" then
				if out.Y < -0.1 then
					return gold:Lerp(c(0.45, 0.24, 0.03), 0.4)
				end
				return blue:Lerp(c(0.012, 0.05, 0.30), soft(0.02, 0.06, p.Z) * 0.8)
			end
			local colour = blue:Lerp(gold, soft(0.15, -0.15, out.Y + 0.25 * soft(-0.05, -0.15, p.Z)))
			colour = colour:Lerp(c(0.05, 0.25, 0.10), soft(-0.175, -0.20, p.Z) * soft(0.150, 0.165, p.Y))
			return colour:Lerp(face, soft(-0.150, -0.165, p.Z) * soft(0.165, 0.152, p.Y) * soft(0.2, 0.6, math.abs(out.X)))
		end,
		Marks = function(_p: Vector3, _out: Vector3, part: string): number
			return if part == "Wing" or part == "Tail" then 0.55 elseif part == "Body" then 0.3 else 0
		end,
	},
	Build = function(body: any, level: number)
		body.Spine({
			Rows = {
				{ -0.228, 0.132, 0.016, 0.018, 0.018 },
				{ -0.210, 0.137, 0.032, 0.034, 0.035 },
				{ -0.170, 0.143, 0.041, 0.044, 0.044 },
				{ -0.115, 0.136, 0.043, 0.046, 0.048 },
				{ -0.055, 0.126, 0.055, 0.050, 0.058 },
				{ 0.020, 0.118, 0.066, 0.053, 0.066 },
				{ 0.110, 0.115, 0.058, 0.045, 0.053 },
				{ 0.185, 0.114, 0.038, 0.027, 0.030 },
				{ 0.225, 0.113, 0.012, 0.010, 0.010 },
			},
			Head = 4,
			Neck = 6,
		})
		-- A hooked beak, half as long as the head and as deep.
		body.Horn({ Rows = {
			{ 0, 0.140, -0.205, 0.022, 0.026 },
			{ 0, 0.136, -0.245, 0.017, 0.024 },
			{ 0, 0.114, -0.276, 0.010, 0.014 },
			{ 0, 0.084, -0.282, 0.002, 0.003 },
		} })
		if level < 3 then
			body.Horn({ Part = "Jaw", Rows = {
				{ 0, 0.114, -0.205, 0.018, 0.015 },
				{ 0, 0.104, -0.238, 0.013, 0.012 },
				{ 0, 0.098, -0.258, 0.003, 0.003 },
			} })
		end
		body.Eyes({ At = Vector3.new(0.037, 0.152, -0.180), Radius = 0.006 })
		if level < 3 then
			-- Seen only from near by, drawn in under the tail.
			body.Legs({
				Front = false,
				Knee = 3,
				Ankle = 4,
				Rows = {
					{ 0.095, 0.030, 0.014, 0.018, 0.018, 0.026 },
					{ 0.065, 0.036, 0.010, 0.012, 0.012, 0.028 },
					{ 0.040, 0.040, 0.007, 0.008, 0.008, 0.028 },
					{ 0.010, 0.022, 0.007, 0.007, 0.007, 0.028 },
					{ 0.000, -0.012, 0.012, 0.005, 0.005, 0.028 },
				},
			})
		end
		body.Tail({ Sway = 0.12, Lift = 0.1, Rows = {
			{ 0.170, 0.116, 0.034, 0.016, 0.016 },
			{ 0.280, 0.110, 0.043, 0.008, 0.008 },
			{ 0.430, 0.102, 0.034, 0.005, 0.005 },
			{ 0.600, 0.092, 0.016, 0.004, 0.004 },
			{ 0.700, 0.086, 0.002, 0.002, 0.002 },
		} })
		body.Wings({
			Shoulder = Vector3.new(0.045, 0.148, -0.075),
			Elbow = { 0.175, -0.005 },
			Wrist = { 0.310, -0.070 },
			Tip = 0.600,
			Rows = {
				{ 0.0, -0.095, 0.075, 0.014 },
				{ 0.5, -0.085, 0.095, 0.014 },
				{ 1.0, -0.055, 0.110, 0.012 },
				{ 1.5, -0.080, 0.105, 0.010 },
				{ 2.0, -0.105, 0.090, 0.008 },
				{ 2.4, -0.095, 0.078, 0.006 },
				{ 2.8, -0.045, 0.062, 0.004 },
				{ 3.0, 0.015, 0.045, 0.001 },
			},
		})
	end,
}

return Macaw
