--!strict
-- The kit that Tuft's sets are built from: bark, moss, rock, plants that move in the wind, trees, land and
-- falling water. A name and a seed give the same thing every time.
--
-- Everything takes a `CFrame` in the world and a parent, and stands with its foot on that place.
--
-- What was chosen, on a patch of wood floor held beside the reference:
--   Plants are real leaves in engine foliage, not cards: a camera 1.2 m up looks through them, and edges stay
--   sharp. Leaves are dark at the foot, which gives a bed its depth.
--   The floor is patches. One noise says where fern, grass and clover each stand, and trunks have bare litter
--   round them (`Bare` in a ground plan).
--   Bark, rock and roots are shaped in the mesh; the painted surfaces add the grain and the moss, which
--   gathers on what faces up. All surfaces lie in two arrays, so a rock costs no texture of its own.
--   A wood has trunks near by and `Backdrop` behind: whole cheap trees and bushes for the haze to take.

local Ground = require(script.Ground)
local Plants = require(script.Plants)
local Props = require(script.Props)
local Rocks = require(script.Rocks)
local Scatter = require(script.Scatter)
local Shapes = require(script.Shapes)
local Skins = require(script.Skins)
local Trees = require(script.Trees)
local Water = require(script.Water)

local Nature = {}

export type Surface = Ground.Surface
export type Path = Ground.Path
export type Look = Skins.Look

local MATERIALS: { [string]: Skins.Look } = {
	Moss = { Skin = "Moss", Metres = 1 },
	MossyRock = { Skin = "Stone", Metres = 1.6, Moss = 0.8 },
	Rock = { Skin = "Stone", Metres = 1.6 },
	CliffWarm = { Skin = "CliffWarm", Metres = 3, Moss = 0.3 },
	CliffGrey = { Skin = "CliffGrey", Metres = 3, Moss = 0.3 },
	BarkRedwood = { Skin = "Redwood", Metres = 1.5, Relief = 1.5 },
	BarkOak = { Skin = "Oak", Metres = 1.5, Relief = 1.3 },
	Soil = { Skin = "Soil", Metres = 1.5 },
	Turf = { Skin = "Turf", Metres = 1.5 },
	DirtPath = { Skin = "Path", Metres = 1.5 },
	RiverStones = { Skin = "Stones", Metres = 1.6, Wet = 0.6 },
	Twigs = { Skin = "Twigs", Metres = 1.1, Relief = 1.4 },
	Planks = { Skin = "Planks", Metres = 1.2 },
	Rope = { Skin = "Rope", Metres = 0.25 },
	Canvas = { Skin = "Canvas", Metres = 1.5 },
	MushroomCap = { Skin = "Canvas", Metres = 2.2, Tint = Color3.new(0.75, 0.2, 0.1), Rough = 0.45, Relief = 0.2 },
	CaveRock = { Skin = "Cave", Metres = 2.2, Wet = 0.5 },
	Sand = { Skin = "Sand", Metres = 2 },
}

-- A material by name, for a part's `MaterialInstance`. It lies on any mesh from three sides. `change` alters
-- some of the look, as { Moss = 0.9 } or { Tint = ... }.
function Nature.Material(name: string, change: { [string]: any }?): Material
	local look = assert(MATERIALS[name], `TuftNature has no material "{name}"`)
	if change then
		local own: { [string]: any } = table.clone(look) :: any
		for key, value in change do
			own[key] = value
		end
		return Skins.Make(own :: any)
	end
	return Skins.Make(look)
end

Nature.MaterialNames = MATERIALS

-- True once the surfaces are painted. They come a moment after the first frame; until then things wear plain
-- colours.
Nature.Ready = Skins.Ready
-- Waits until every mesh of the kit is in; returns how many are missing, and their names.
Nature.Settle = Shapes.Settle

-- "Redwood", "Oak", "Spruce", "Log" or "Stump". `size` is the height in metres, or the length of a log.
function Nature.Tree(kind: string, seed: number, at: CFrame, parent: Instance?, size: number?): Instance
	if kind == "Redwood" then
		local height = size or 26
		return Trees.Trunk(seed, at, parent, { Height = height, Radius = height * 0.042 })
	elseif kind == "Oak" then
		return Trees.Oak(seed, at, parent, size)
	elseif kind == "Log" then
		return Trees.Log(seed, at, parent, size)
	elseif kind == "Stump" then
		return Trees.Stump(seed, at, parent, nil, size)
	end
	assert(kind == "Spruce", `TuftNature has no tree "{kind}"`)
	return Trees.Forest(seed, { Vector3.zero }, at, parent, size)
end

Nature.Trunk = Trees.Trunk
Nature.Roots = Trees.Roots
Nature.Oak = Trees.Oak
Nature.Log = Trees.Log
Nature.Stump = Trees.Stump
Nature.Forest = Trees.Forest
Nature.Backdrop = Trees.Backdrop
Nature.Plant = Plants.Plant
Nature.Bed = Plants.Bed
Nature.Put = Plants.Put
Nature.Flush = Plants.Flush
Nature.Rock = Rocks.Rock
Nature.Crag = Rocks.Crag
Nature.Cliff = Rocks.Cliff
Nature.Path = Ground.Path
Nature.Ground = Ground.Ground
Nature.Scatter = Scatter.Scatter
Nature.Mushroom = Props.Mushroom
Nature.Lantern = Props.Lantern
Nature.Waterfall = Water.Waterfall
Nature.Foam = Water.Foam

return Nature
