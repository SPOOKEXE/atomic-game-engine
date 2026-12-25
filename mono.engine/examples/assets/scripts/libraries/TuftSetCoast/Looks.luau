--!strict
-- The light of the coast. The set paints its own clouds. The canyon has the sun behind the eye, a little to the left, on
-- the right wall and on the side of every pillar of the left one. It is high, or the walls would lay hard shadows on
-- the open sea and Tuft a small dark one, without its wing, into the picture.

local Looks = require(script.Parent.Parent.TuftShow.Looks)
local Types = require(script.Parent.Parent.TuftShow.Types)

local rgb = Color3.fromRGB

local function own(from: Types.Look, change: { [string]: any }): Types.Look
	local look: any = table.clone(from)
	-- The painted sky stands in for the engine's clouds.
	look.Clouds = nil
	for name, value in change do
		look[name] = value
	end
	return look
end

-- The painted sky ends in this colour too, or the sea would meet it in a line.
local MIST = rgb(158, 172, 174)

return {
	CanyonStorm = own(Looks.All.CoastStorm, {
		Sun = Looks.Direction(190, 56), Power = 1.9,
		-- `Outdoor` falls on what faces up and never on a wall, so the shade of the cliffs is as light as `Ambient`.
		Ambient = rgb(152, 152, 150), Outdoor = rgb(112, 124, 140),
		-- Seen only in the water, which is green in the storm.
		Zenith = rgb(84, 106, 112), Horizon = rgb(128, 152, 150),
		-- Sea mist hangs in the canyon, so that its far end goes back.
		Fog = { Color = MIST, Haze = 80 }, Exposure = 1.12, Saturation = 1.02,
		-- So far from the middle of the world, foam and water cut through each other unless the near plane is well out.
		-- Nothing solid comes closer than three metres.
		Near = 2,
	}),
	-- The evening of the shots round it: a low sun from the sea, warm on the face of the cliff.
	CoveStorm = own(Looks.All.CoastCliff, {
		Sun = Looks.Direction(220, 19), Power = 2.1,
		Ambient = rgb(112, 107, 110), Outdoor = rgb(122, 120, 130),
		Zenith = rgb(88, 100, 116), Horizon = rgb(196, 174, 160), Fog = { Color = rgb(172, 162, 156), Haze = 1600 },
		Warm = Vector3.new(1.24, 1, 0.7), Exposure = 1.08, Saturation = 0.86,
		Near = 1,
	}),
} :: Types.Looks
