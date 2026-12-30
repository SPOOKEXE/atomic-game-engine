--!strict
-- The animals of the biome Savanna, a kind in each module. The antelope and the stork are the examples for all other
-- biomes.

local Kinds = require(script.Parent.PlanetLife.Kinds)

local ANIMALS: { Kinds.Species } = {
	require(script.Kob),
	require(script.Stork),
	require(script.Elephant),
	require(script.Giraffe),
	require(script.Zebra),
	require(script.Lion),
}

return ANIMALS
