--!strict
-- The animals of the biome Cold Steppe, a kind in each module. The grass is short here, so herds are seen from afar.

local Kinds = require(script.Parent.PlanetLife.Kinds)

local ANIMALS: { Kinds.Species } = {
	require(script.Horse),
	require(script.Saiga),
	require(script.Marmot),
	require(script.Crane),
	require(script.Eagle),
}

return ANIMALS
