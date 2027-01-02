--!strict
-- Blue morphos: butterflies wider than a hand, some together in the gaps between the trees. Above they are blue with
-- a black hem, below duller, so they flash as they fly. They keep low, where the eye looks down on the blue.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)

local c = Color3.new

-- The right pair of wings, {out, back}, for half a span of 1: the fore wing from its root to its tip, and the round
-- hind wing back to the body.
local OUTLINE = {
	{ 0.00, -0.14 }, { 0.36, -0.42 }, { 0.80, -0.62 }, { 0.98, -0.55 }, { 0.93, -0.26 }, { 0.74, -0.01 },
	{ 0.80, 0.24 }, { 0.68, 0.52 }, { 0.42, 0.62 }, { 0.18, 0.48 }, { 0.00, 0.20 },
}

local Morpho: Kinds.Species = {
	Name = "Rain Forest Morpho",
	Rig = "Swarm",
	Way = "Hover",
	PerKm2 = 300,
	Count = { 1, 2 },
	Spread = 8,
	Roam = 20,
	Length = 3,
	Size = { 0.95, 1.15 },
	Speed = { 1, 2, 3 },
	Stride = { 1, 1, 1 },
	Shy = 0,
	Reach = 90,
	Slope = 35,
	Air = { Height = { 1.5, 2.2 }, Speed = 1, Beat = 1 },
	Coat = {
		Roughness = 0.4,
		Shag = 0,
		Paint = function(_p: Vector3, out: Vector3, part: string): Color3
			if part == "Hem" then
				return c(0.014, 0.014, 0.022)
			end
			return if out.Y > 0 then c(0.012, 0.23, 1.0) else c(0.07, 0.17, 0.55)
		end,
	},
	Build = function(body: any)
		body.Motes({ Count = { 9, 7, 5 }, Size = 0.12, Vary = 0.15, Room = Vector3.new(2.0, 0.35, 2.0), Fly = 1.1, Outline = OUTLINE, Hem = 0.72 })
	end,
}

return Morpho
