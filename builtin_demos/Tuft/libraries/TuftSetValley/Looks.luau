--!strict
-- The light of the valley's shots that the film's own looks do not have.

local Looks = require(script.Parent.Parent.TuftShow.Looks)
local Types = require(script.Parent.Parent.TuftShow.Types)

local rgb = Color3.fromRGB

-- The valley paints its own clouds, and its far land keeps its shape: the mist hides what should be hidden.
local function own(from: Types.Look, change: { [string]: any }): Types.Look
	local look: any = table.clone(from)
	look.Clouds = nil
	for name, value in change do
		look[name] = value
	end
	return look
end

local FILL, GOLD = rgb(144, 150, 168), Vector3.new(1.14, 1, 0.8)
-- White fur in the sun is bright enough without a glow round it.
local SOFT = { Intensity = 0.3, Threshold = 1.5, Radius = 6 }
local mist = { Color = rgb(128, 146, 168), Haze = 1900 }
-- The last picture is as deep as the reference: the crag stands well behind the near firs.
local deep = { Color = rgb(158, 150, 160), Haze = 1500 }

return {
	-- Over the edge, with the sun low on the right.
	ValleyEdge = own(Looks.All.ValleyMist, { Sun = Looks.Direction(72, 24), Power = 2.8, Bloom = SOFT, Ambient = rgb(98, 100, 82), Outdoor = rgb(182, 188, 190), Fog = mist, Warm = GOLD, Contrast = 1, Exposure = 1.12 }),
	-- The sunny breath of the film: high sun from the left, a little behind the eye, so the rock's face, the turf and
	-- Tuft are lit and its shade is short and clear.
	ValleyMeadow = own(Looks.All.ValleyRidge, {
		Sun = Looks.Direction(-122, 46), Power = 4, Bloom = SOFT, Ambient = rgb(76, 82, 66), Outdoor = rgb(150, 160, 158),
		Zenith = rgb(66, 124, 204), Horizon = rgb(196, 220, 240), Fog = { Color = rgb(176, 198, 220), Haze = 1500 },
		Warm = Vector3.new(1.1, 1.03, 0.84), Cool = Vector3.new(1.03, 1.02, 0.9), Contrast = 1, Exposure = 1.12,
		-- So far from the middle of the world a near plane of 0.1 frays the border of the eyes. The eye never comes closer than 1 m to the turf.
		Near = 0.5,
	}),
	-- Over the lake the sun stands behind the flight on the left, for the camera sees Tuft and the sail from behind:
	-- it lies warm on both and on the cliff with the fall.
	ValleyLake = own(Looks.All.ValleySunset, { Sun = Looks.Direction(-132, 26), Power = 2.7, Bloom = SOFT, Ambient = rgb(34, 50, 56), Outdoor = rgb(84, 112, 124), Warm = Vector3.new(1.18, 1, 0.78), Cool = Vector3.new(0.9, 1, 1.04), Horizon = rgb(255, 204, 150), Fog = { Color = rgb(150, 158, 172), Haze = 1300 } }),
	-- The last picture: the sun goes down ahead, just out of the picture on the right. The sky burns there, crag, firs
	-- and Tuft have a bright edge on that side, and the sky behind the eye fills the rest.
	ValleyDusk = own(Looks.All.ValleySunset, { Sun = Looks.Direction(46, 13), Power = 4.2, Bloom = SOFT, Outdoor = rgb(150, 150, 164), Horizon = rgb(214, 182, 170), Fog = deep, Ambient = rgb(78, 78, 80), Contrast = 1, Warm = Vector3.new(1.18, 1, 0.74), Exposure = 1.14 }),
} :: Types.Looks
