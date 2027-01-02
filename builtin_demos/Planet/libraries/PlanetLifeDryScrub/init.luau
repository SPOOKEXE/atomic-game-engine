--!strict
-- The animals of the biome Dry Scrub, a kind in each module. Its bushes and grass hide what is low, so the two that live
-- in number are tall.

local Kinds = require(script.Parent.PlanetLife.Kinds)

local ANIMALS: { Kinds.Species } = {
	require(script.Ostrich),
	require(script.Goat),
	require(script.Jackal),
	require(script.Hawk),
	require(script.Guineafowl),
	require(script.Tortoise),
}

return ANIMALS
