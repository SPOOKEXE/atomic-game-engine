--!strict
-- The animals of the biome Tundra, each in a module of its own. See `PlanetLife.Kinds` for what a kind has.

local Kinds = require(script.Parent.PlanetLife.Kinds)

local ANIMALS: { Kinds.Species } = {
	require(script.Caribou),
	require(script.MuskOx),
	require(script.Goose),
	require(script.Fox),
	require(script.Ptarmigan),
}

return ANIMALS
