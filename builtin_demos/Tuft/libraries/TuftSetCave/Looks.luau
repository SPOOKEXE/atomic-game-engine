--!strict
-- The light of the cave's shots. What hangs in the air and glows is `Air`; this is the sun, the shade and the grade.

local rgb = Color3.fromRGB

-- So far from the middle of the world depth is rough, the more so the nearer the near plane lies, and fur bites into Tuft's eyes.
-- In none of the three shots does anything come closer to the lens than this.
local NEAR = 1

-- Moonlight from ahead and above, which finds the wet tops of stones and the edges of Tuft's fur.
local BLUE = {
	Sun = Vector3.new(0.3, 0.72, -0.62), Power = 0.85,
	Ambient = rgb(40, 62, 80), Outdoor = rgb(34, 58, 78),
	Zenith = rgb(30, 60, 100), Horizon = rgb(30, 60, 100), Ground = rgb(8, 14, 26), Air = 0,
	Bloom = { Intensity = 0.7, Threshold = 0.8, Radius = 7 },
	Lens = { Range = 1, Radius = 2.5 },
	Exposure = 1, Saturation = 1.08, Contrast = 1.08,
	Warm = Vector3.new(0.98, 1, 1.03), Cool = Vector3.new(0.84, 1, 1.1), Vignette = 0.35, Far = 200, Near = NEAR,
}

local FRONT = table.clone(BLUE)
FRONT.Sun = Vector3.new(-0.18, 0.62, -0.76)
FRONT.Power = 0.9

-- Out of the dark into the evening sun, which stands low at the right edge of the mouth.
local MOUTH = {
	Sun = Vector3.new(0.45, 0.26, -0.86), Power = 1.2,
	Ambient = rgb(46, 56, 66), Outdoor = rgb(66, 78, 90),
	Zenith = rgb(66, 66, 150), Horizon = rgb(158, 138, 188), Ground = rgb(92, 104, 62), Air = 0.1,
	Clouds = { Cover = 0.5, Density = 1, Color = rgb(255, 236, 206) },
	Bloom = { Intensity = 0.4, Threshold = 1.5, Radius = 7 },
	-- Nearly white: a yellow light laid over black roots turns red where it is weak, once the grade adds its contrast.
	Rays = { Strength = 0.22, Reach = 0.9, Color = rgb(255, 244, 226) },
	Lens = { Range = 1, Radius = 1.4 },
	Exposure = 1, Saturation = 1.1, Contrast = 1.05,
	Warm = Vector3.new(1.05, 1.01, 0.92), Cool = Vector3.new(0.88, 0.99, 1.08), Vignette = 0.32, Far = 1500, Near = NEAR,
}

return { CaveDeep = BLUE, CaveFront = FRONT, CaveOut = MOUTH }
