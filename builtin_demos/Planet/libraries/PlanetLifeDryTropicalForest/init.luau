--!strict
-- The animals of the biome Dry Tropical Forest, a kind in each module.

local Kinds = require(script.Parent.PlanetLife.Kinds)

local ANIMALS: { Kinds.Species } = {
	require(script.Gaur),
	require(script.Chital),
	require(script.Langur),
	require(script.Peafowl),
	require(script.Parakeet),
}

return ANIMALS
