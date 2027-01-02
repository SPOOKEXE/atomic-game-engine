--!strict
-- The animals of the biome Wetland, a kind in each module. The bulrushes stand as high as a man, so what lives here is tall,
-- or on the water, or over the reeds.

local Kinds = require(script.Parent.PlanetLife.Kinds)

local ANIMALS: { Kinds.Species } = {
	require(script.MarshDeer),
	require(script.Heron),
	require(script.Duck),
	require(script.Harrier),
	require(script.Otter),
	require(script.Dragonfly),
}

return ANIMALS
