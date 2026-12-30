--!strict
-- The animals of the biome Desert, each in a module of its own. A desert is open ground: there are few of them, and
-- they are seen from far.

local Kinds = require(script.Parent.PlanetLife.Kinds)

local ANIMALS: { Kinds.Species } = {
	require(script.Camel),
	require(script.Oryx),
	require(script.Fennec),
	require(script.Monitor),
	require(script.Vulture),
}

return ANIMALS
