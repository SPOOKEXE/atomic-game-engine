--!strict
-- The animals of the biome Temperate Forest, each in a module of its own. See `PlanetLife.Kinds` for what a kind has.

local Kinds = require(script.Parent.PlanetLife.Kinds)

local ANIMALS: { Kinds.Species } = {
	require(script.Deer),
	require(script.Boar),
	require(script.Fox),
	require(script.Squirrel),
	require(script.Pigeon),
}

return ANIMALS
