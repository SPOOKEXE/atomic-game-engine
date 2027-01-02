--!strict
-- The animals of the biome Boreal Forest, each in a module of its own. See `PlanetLife.Kinds` for what a kind has.

local Kinds = require(script.Parent.PlanetLife.Kinds)

local ANIMALS: { Kinds.Species } = {
	require(script.Moose),
	require(script.Wolf),
	require(script.Bear),
	require(script.Hare),
	require(script.Raven),
}

return ANIMALS
