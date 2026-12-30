--!strict
-- The animals of the biome Rain Forest: one module for each kind. See `PlanetLife.Kinds` for what a kind has.

local Kinds = require(script.Parent.PlanetLife.Kinds)

local ANIMALS: { Kinds.Species } = {
	require(script.Tapir),
	require(script.Peccary),
	require(script.Macaw),
	require(script.Morpho),
	require(script.Jaguar),
	require(script.Frog),
}

return ANIMALS
