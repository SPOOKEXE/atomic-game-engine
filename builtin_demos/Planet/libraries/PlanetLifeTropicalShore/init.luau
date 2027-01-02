--!strict
-- The animals of the biome Tropical Shore, one module for each. What swims there is in `PlanetSea`.

local Kinds = require(script.Parent.PlanetLife.Kinds)

local ANIMALS: { Kinds.Species } = {
	require(script.Flamingo),
	require(script.Pelican),
	require(script.Frigatebird),
	require(script.Crab),
	require(script.Iguana),
	require(script.Turtle),
}

return ANIMALS
