--!strict
-- The animals of the biome Ice: a standing colony, seals that lie about, small penguins on the march, a white bear,
-- skuas and petrels. On white ground the dark parts carry the look, so all but the petrel and the bear are dark above.

local Kinds = require(script.Parent.PlanetLife.Kinds)
local Beasts = require(script.Beasts)
local Birds = require(script.Birds)
local Penguins = require(script.Penguins)

local ANIMALS: { Kinds.Species } = { Penguins.Emperor, Beasts.Seal, Penguins.Adelie, Beasts.Bear, Birds.Skua, Birds.Petrel }

return ANIMALS
