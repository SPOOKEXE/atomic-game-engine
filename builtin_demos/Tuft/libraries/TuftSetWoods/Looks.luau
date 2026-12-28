--!strict
-- The light of the wood's three shots.
--
-- `Near` is larger than usual. So far from the middle of the world thin layers, such as the borders of the eyes, cut
-- through each other, and less so the further off the picture begins. No plant of 5 and 10 comes within a metre of the
-- lens; the ferns at the end of 8 come within three quarters of one.

local Looks = require(script.Parent.Parent.TuftShow.Looks)
local Types = require(script.Parent.Parent.TuftShow.Types)

local rgb = Color3.fromRGB
local toward = Looks.Direction

local WoodsLooks: Types.Looks = {
	-- 5: the sun stands ahead and to the right, so the shadows of the trunks run over the path towards us.
	WoodsPath = {
		Sun = toward(32, 50), Power = 4.6, SunSize = 0.05,
		Ambient = rgb(82, 92, 76), Outdoor = rgb(166, 186, 162),
		Zenith = rgb(56, 104, 168), Horizon = rgb(172, 194, 202), Ground = rgb(40, 52, 34), Air = 0.18,
		Clouds = { Cover = 0.5, Density = 0.6, Color = rgb(252, 250, 244) },
		Fog = { Color = rgb(150, 172, 146), Haze = 120 },
		Bloom = { Intensity = 0.45, Threshold = 1, Radius = 5 },
		Rays = { Strength = 0.6, Reach = 0.7 },
		Lens = { Range = 1.1, Radius = 2.5 },
		Exposure = 1.6, Saturation = 0.88, Contrast = 1.06,
		Warm = Vector3.new(1.16, 1.03, 0.78), Cool = Vector3.new(0.98, 1, 0.94), Vignette = 0.28, Far = 1200, Near = 1,
	},
	-- 8: the sun stands in the gap beside the middle trunk, a hand above the sea, and lies on the stream. The haze is
	-- dark and near: it takes the glitter off the far sea, which would stand under the sun like a second one, and
	-- makes the sea a dark line under the sky.
	-- Tuft stands against the sun, so it is the light of the sky that makes the coat a flat white: there is little of it.
	WoodsGold = {
		Sun = toward(-4.5, 9), Power = 1.4, SunSize = 0.06,
		Ambient = rgb(66, 60, 49), Outdoor = rgb(106, 99, 80),
		Zenith = rgb(128, 118, 122), Horizon = rgb(222, 164, 96), Ground = rgb(60, 52, 40), Air = 0.16,
		Clouds = { Cover = 0.62, Density = 0.65, Color = rgb(255, 232, 206) },
		Fog = { Color = rgb(90, 76, 72), Haze = 600 },
		Bloom = { Intensity = 0.5, Threshold = 1, Radius = 7 },
		Rays = { Strength = 0.3, Reach = 0.84 },
		Lens = { Range = 1.1, Radius = 2.5 },
		Exposure = 1.9, Saturation = 0.88, Contrast = 1,
		Warm = Vector3.new(1.14, 1, 0.78), Cool = Vector3.new(1, 1, 0.94), Vignette = 0.28, Far = 5000, Near = 0.5,
	},
	-- 10: deep in the wood. The sun stands low ahead on the left: it lights the haze between the trunks and lies on the water.
	WoodsRiver = {
		Sun = toward(-24, 22), Power = 2.7, SunSize = 0.05,
		Ambient = rgb(78, 92, 86), Outdoor = rgb(162, 188, 178),
		Zenith = rgb(126, 142, 132), Horizon = rgb(222, 214, 164), Ground = rgb(36, 46, 34), Air = 0.18,
		Clouds = { Cover = 0.5, Density = 0.6, Color = rgb(246, 246, 238) },
		Fog = { Color = rgb(172, 176, 120), Haze = 100 },
		Bloom = { Intensity = 0.45, Threshold = 1, Radius = 6 },
		Rays = { Strength = 1.2, Reach = 0.88, Color = rgb(236, 224, 140) },
		Lens = { Range = 1.2, Radius = 2.5 },
		Exposure = 1.6, Saturation = 0.88, Contrast = 1.08,
		Warm = Vector3.new(1.1, 1.02, 0.84), Cool = Vector3.new(0.95, 1, 1), Vignette = 0.32, Far = 1200, Near = 1,
	},
}

return WoodsLooks
