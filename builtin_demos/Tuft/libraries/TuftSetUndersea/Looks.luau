--!strict
-- The light of the two shots under water. The murk itself is `Water`; this is what falls on things in it.

local rgb = Color3.fromRGB

local ARCH = {
	-- The same way as `SUN` in `Water`.
	Sun = Vector3.new(0.58, 0.76, -0.28), Power = 1,
	Ambient = rgb(40, 84, 78), Outdoor = rgb(70, 130, 118),
	Zenith = rgb(110, 190, 180), Horizon = rgb(56, 128, 122), Ground = rgb(10, 36, 38), Air = 0,
	Bloom = { Intensity = 0.5, Threshold = 0.85, Radius = 8 },
	Lens = { Range = 0.9, Radius = 3 },
	Exposure = 1, Saturation = 0.8, Contrast = 1.05,
	Warm = Vector3.new(1.04, 1.02, 0.96), Cool = Vector3.new(0.94, 1.02, 1), Vignette = 0.3, Far = 200,
	-- So far from the middle of the world depth is rough, the more so the nearer this plane lies, and the fur can bite into the
	-- eyes. Only a few specks come closer to the lens than 1 m, Tuft's hand does not.
	Near = 1,
}

local CLOSE = table.clone(ARCH)
-- From before Tuft as well as above, so that the face has a lit side and a shaded one. As `more.y` in the set.
CLOSE.Sun = Vector3.new(0.58, 0.76, 0.5)
CLOSE.Power = 1.6
CLOSE.Ambient = rgb(52, 94, 87)
CLOSE.Outdoor = rgb(70, 126, 115)
CLOSE.Lens = { Range = 0.55, Radius = 3.5 }

return { SeaArch = ARCH, SeaClose = CLOSE }
