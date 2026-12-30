--!strict
-- River otters, a mother and her young or a few friends, that swim along the shore with only head and back over the
-- water, dive in a bow, and come up again further on. A little larger than real ones.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tones = require(script.Parent.Tones)

local c, soft = Color3.new, Tones.Soft

local Otter: Kinds.Species = {
	Name = "Wetland Otter",
	Rig = "Whale",
	Way = "Swim",
	PerKm2 = 45,
	Count = { 2, 4 },
	Spread = 5,
	Roam = 30,
	Length = 1.2,
	Size = { 1.1, 1.3 },
	Speed = { 0.9, 1.7, 3.2 },
	Stride = { 0.9, 1.1, 1.3 },
	Lift = 0.075,
	Shy = 8,
	Reach = 140,
	Water = { Depth = { 0, 0.6 }, Under = 0.5, Breath = 34 },
	Variants = { { Share = 0.4 }, { Share = 0.6, Size = 0.82 } },
	Coat = {
		-- Wet fur shines.
		Roughness = 0.36,
		Shag = 0.9,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			if part == "Eye" then
				return c(0.008, 0.006, 0.005)
			elseif part == "Nose" then
				return c(0.020, 0.015, 0.014)
			end
			local colour = Tones.Worn(c(0.082, 0.045, 0.025), p, 0.09, 0.35)
			if part == "Body" then
				-- Pale from the lips down the throat.
				colour = colour:Lerp(c(0.42, 0.34, 0.25), soft(-0.05, -0.55, out.Y) * soft(-0.12, -0.32, p.Z) * 0.9)
				return colour:Lerp(c(0.20, 0.135, 0.085), soft(-0.2, -0.8, out.Y) * soft(-0.3, -0.1, p.Z) * 0.7)
			end
			return colour
		end,
	},
	Build = function(body: any, level: number)
		-- Built round the line of the water, which leaves only head and back dry. The tail is one with the back, as thick as it at its root.
		body.Spine({
			Rows = {
				{ -0.600, 0.002, 0.018, 0.014, 0.016 },
				{ -0.578, 0.010, 0.040, 0.026, 0.030 },
				{ -0.530, 0.018, 0.056, 0.038, 0.040 },
				{ -0.470, 0.012, 0.062, 0.042, 0.046 },
				{ -0.390, -0.020, 0.058, 0.046, 0.052 },
				{ -0.280, -0.050, 0.070, 0.056, 0.062 },
				{ -0.080, -0.060, 0.080, 0.066, 0.072 },
				{ 0.090, -0.062, 0.080, 0.064, 0.070 },
				{ 0.200, -0.072, 0.056, 0.046, 0.048 },
				{ 0.330, -0.084, 0.033, 0.027, 0.027 },
				{ 0.480, -0.092, 0.018, 0.015, 0.015 },
				{ 0.610, -0.096, 0.004, 0.004, 0.004 },
			},
			Head = 4,
			Neck = 6,
		})
		body.Eyes({ At = Vector3.new(0.040, 0.038, -0.552), Radius = 0.0085 })
		body.Ball({ At = Vector3.new(0, 0.016, -0.598), Radius = Vector3.new(0.017, 0.011, 0.010), Skin = 2, Part = "Nose" })
		if level < 3 then
			body.Ball({ At = Vector3.new(0.055, 0.042, -0.478), Radius = Vector3.new(0.010, 0.013, 0.008), Pair = true, Part = "Ear" })
			-- The paws lie back along the body.
			body.Horn({ Part = "Leg", Skin = 0, Pair = true, Rows = {
				{ 0.050, -0.090, -0.270, 0.024 },
				{ 0.078, -0.120, -0.200, 0.018 },
				{ 0.086, -0.132, -0.130, 0.021, 0.010 },
				{ 0.088, -0.136, -0.090, 0.012, 0.006 },
			} })
			body.Horn({ Part = "Leg", Skin = 0, Pair = true, Rows = {
				{ 0.050, -0.090, 0.110, 0.030 },
				{ 0.082, -0.110, 0.190, 0.021 },
				{ 0.094, -0.116, 0.270, 0.030, 0.010 },
				{ 0.096, -0.118, 0.330, 0.018, 0.006 },
			} })
		end
	end,
}

return Otter
