--!strict
-- The animals of the biome Temperate Rain Forest, each in a module of its own. See `PlanetLife.Kinds` for what a kind has.

local Kinds = require(script.Parent.PlanetLife.Kinds)

local ANIMALS: { Kinds.Species } = {
	require(script.Wapiti),
	require(script.Bear),
	require(script.Raccoon),
	require(script.Jay),
	require(script.Owl),
}

return ANIMALS
