--!strict
-- A poison frog with a scarlet back and blue legs. Real ones are as long as a thumb: this relative of theirs is as long as
-- a finger, or nobody would see it.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local soft = require(script.Parent.Tones).Soft

local c = Color3.new

local Frog: Kinds.Species = {
	Name = "Rain Forest Poison Frog",
	Rig = "Legs",
	Way = "Herd",
	Hops = true,
	PerKm2 = 300,
	Count = { 3, 6 },
	Spread = 2.2,
	Roam = 5,
	Length = 0.11,
	Size = { 0.9, 1.15 },
	Speed = { 0.22, 0.6, 1.4 },
	Stride = { 0.16, 0.24, 0.36 },
	Lift = 0.02,
	Feed = { 0.2, -0.1 },
	Lie = 0.004,
	Stay = 40,
	Feeding = 0.3,
	Shy = 1.6,
	Reach = 26,
	Slope = 35,
	Coat = {
		Pattern = "Spots",
		PatternSize = 0.013,
		PatternColour = c(0.012, 0.010, 0.012),
		Roughness = 0.24,
		Shag = 0,
		Paint = function(_p: Vector3, out: Vector3, part: string): Color3
			if part == "Eye" then
				return c(0.008, 0.008, 0.008)
			elseif part == "Leg" then
				return c(0.012, 0.055, 0.34)
			end
			return c(0.70, 0.045, 0.008):Lerp(c(0.60, 0.16, 0.03), soft(-0.3, -0.8, out.Y))
		end,
		Marks = function(_p: Vector3, out: Vector3, part: string): number
			return if part == "Leg" then 0.8 elseif part == "Body" then 0.9 * soft(-0.1, 0.4, out.Y) else 0
		end,
	},
	Build = function(body: any)
		body.Spine({
			Rows = {
				{ -0.053, 0.0340, 0.006, 0.004, 0.004 },
				{ -0.047, 0.0355, 0.015, 0.009, 0.009 },
				{ -0.032, 0.0400, 0.022, 0.014, 0.015 },
				{ -0.013, 0.0410, 0.023, 0.017, 0.020 },
				{ 0.012, 0.0360, 0.025, 0.019, 0.020 },
				{ 0.035, 0.0280, 0.021, 0.016, 0.016 },
				{ 0.051, 0.0205, 0.011, 0.010, 0.009 },
				{ 0.057, 0.0180, 0.003, 0.003, 0.003 },
			},
			Head = 4,
			Neck = 5,
		})
		body.Legs({
			Front = true,
			Knee = 3,
			Ankle = 5,
			Sprawl = 1,
			Rows = {
				{ 0.0320, -0.016, 0.0070, 0.0080, 0.0080, 0.017 },
				{ 0.0280, -0.010, 0.0055, 0.0060, 0.0060, 0.029 },
				{ 0.0220, -0.008, 0.0045, 0.0050, 0.0050, 0.037 },
				{ 0.0120, -0.016, 0.0036, 0.0040, 0.0040, 0.040 },
				{ 0.0040, -0.022, 0.0040, 0.0040, 0.0040, 0.041 },
				{ 0.0000, -0.035, 0.0085, 0.0035, 0.0020, 0.044 },
			},
		})
		body.Legs({
			Front = false,
			Knee = 3,
			Ankle = 5,
			Sprawl = 1,
			Rows = {
				{ 0.0240, 0.040, 0.0080, 0.0110, 0.0110, 0.013 },
				{ 0.0300, 0.022, 0.0070, 0.0085, 0.0085, 0.031 },
				{ 0.0270, 0.004, 0.0052, 0.0060, 0.0060, 0.043 },
				{ 0.0160, 0.026, 0.0045, 0.0050, 0.0050, 0.044 },
				{ 0.0060, 0.046, 0.0038, 0.0040, 0.0040, 0.041 },
				{ 0.0020, 0.030, 0.0050, 0.0030, 0.0030, 0.047 },
				{ 0.0000, 0.012, 0.0095, 0.0030, 0.0020, 0.052 },
			},
		})
		body.Eyes({ At = Vector3.new(0.0170, 0.0470, -0.033), Radius = 0.0046 })
	end,
}

return Frog
