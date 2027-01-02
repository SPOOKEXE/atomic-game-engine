--!strict
-- The light of the village: dusk under the trees with the lanterns lit, and the same wood with the sun in its haze.

local Looks = require(script.Parent.Parent.TuftShow.Looks)
local Types = require(script.Parent.Parent.TuftShow.Types)

local rgb = Color3.fromRGB
local toward = Looks.Direction

-- 3, 4, 6: clear air and cool green shade, the sun from the right. The haze far back and its shafts are `Air`. What
-- little fog there is keeps the shade from going black. `exposure`, `shade` (how much light the sky throws into it) and
-- `fog` in metres are for how closed the wood is.
local function clearing(exposure: number, shade: number, fog: number): Types.Look
	local function lit(red: number, green: number, blue: number): Color3
		return rgb(math.min(red * shade, 255), math.min(green * shade, 255), math.min(blue * shade, 255))
	end
	return {
		Sun = toward(62, 40), Power = 2.8, SunSize = 0.05,
		Ambient = lit(84, 94, 84), Outdoor = lit(174, 192, 174),
		Zenith = rgb(136, 150, 152), Horizon = rgb(164, 168, 154), Ground = rgb(58, 66, 46), Air = 0.2,
		Clouds = { Cover = 0.55, Density = 0.6, Color = rgb(240, 236, 220) },
		Fog = { Color = rgb(128, 139, 125), Haze = fog },
		Bloom = { Intensity = 0.5, Threshold = 0.95, Radius = 7 },
		Rays = { Strength = 0.35, Reach = 0.8, Color = rgb(246, 226, 168) },
		Lens = { Range = 1, Radius = 2.5 },
		Exposure = exposure, Saturation = 0.88, Contrast = 1,
		Warm = Vector3.new(1.03, 1.02, 0.93), Cool = Vector3.new(0.94, 1, 1), Vignette = 0.2, Far = 900,
	}
end

local VillageLooks: Types.Looks = {
	-- 1, 2: the ground stays readable between the pools of light.
	VillageDusk = {
		Sun = toward(60, 38), Power = 1.9, SunSize = 0.05,
		Ambient = rgb(44, 54, 52), Outdoor = rgb(98, 120, 114),
		Zenith = rgb(126, 146, 150), Horizon = rgb(186, 194, 180), Ground = rgb(44, 54, 40), Air = 0.2,
		Clouds = { Cover = 0.6, Density = 0.6, Color = rgb(226, 230, 222) },
		Fog = { Color = rgb(134, 150, 138), Haze = 85 },
		Bloom = { Intensity = 0.5, Threshold = 0.95, Radius = 6 },
		Rays = { Strength = 0.56, Reach = 0.71 },
		Lens = { Range = 1, Radius = 2.5 },
		Exposure = 1.08, Saturation = 0.88, Contrast = 1.06,
		Warm = Vector3.new(1.1, 1.02, 0.84), Cool = Vector3.new(0.92, 1, 1.01), Vignette = 0.28, Far = 900,
	},
	VillageLeap = clearing(1.15, 1, 190),
	VillageCaps = clearing(1.6, 1.33, 95),
	VillageRope = clearing(1.25, 1.1, 170),
}

return VillageLooks
