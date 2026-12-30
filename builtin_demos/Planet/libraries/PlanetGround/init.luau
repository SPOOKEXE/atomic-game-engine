--!strict
-- What the land of Aurelia is made of: the ground materials of the demos, each in the climate it belongs to.
--
-- Every row names the temperatures in degrees and the moistures from 0 to 1 it likes, and how softly those end, so
-- one kind of ground thins out into the next. Later rows lie over earlier ones.
local PlanetGround = {}

type Row = {
	Name: string,
	Material: string?, -- one of shared/assets/image/ground
	Tile: number?, -- metres
	Color: Color3, -- light, not a colour picked on a screen; it multiplies the material's
	Rules: { [string]: any },
}

local c = Color3.new

local ROWS: { Row } = {
	{ Name = "Steppe", Material = "meadow", Tile = 3.4, Color = c(1.5, 1.12, 0.8), Rules = {} },
	{ Name = "Savanna", Material = "meadow", Tile = 4.2, Color = c(1.9, 1.15, 0.5),
		Rules = { MinimumTemperature = 20, TemperatureBlend = 6 } },
	{ Name = "Desert", Material = "ripples", Tile = 8, Color = c(1, 0.86, 0.7),
		Rules = { MaximumMoisture = 0.1, MoistureBlend = 0.16 } },
	{ Name = "Desert stones", Material = "pebbles", Tile = 2.2, Color = c(0.95, 0.74, 0.56),
		Rules = { MaximumMoisture = 0.12, MoistureBlend = 0.14, MinimumRock = 0.35, Cover = 0.45, PatchSize = 64 } },
	{ Name = "Meadow", Material = "meadow", Tile = 3.4, Color = c(0.85, 0.9, 0.7),
		Rules = { MinimumMoisture = 0.42, MoistureBlend = 0.18 } },
	{ Name = "Needles and moss", Material = "woodland", Tile = 3.2, Color = c(0.6, 0.78, 0.5),
		Rules = { MinimumMoisture = 0.55, MoistureBlend = 0.22 } },
	{ Name = "Leaves", Material = "woodland", Tile = 3.2, Color = c(0.75, 0.9, 0.6),
		Rules = { MinimumMoisture = 0.6, MoistureBlend = 0.22, MinimumTemperature = 9, TemperatureBlend = 8 } },
	{ Name = "Red earth", Material = "track", Tile = 3, Color = c(1.35, 0.6, 0.36),
		Rules = { MinimumMoisture = 0.48, MoistureBlend = 0.16, MinimumTemperature = 23, TemperatureBlend = 6 } },
	{ Name = "Rain forest", Material = "woodland", Tile = 3.2, Color = c(0.45, 0.72, 0.34),
		Rules = { MinimumMoisture = 0.72, MoistureBlend = 0.16, MinimumTemperature = 23, TemperatureBlend = 6 } },
	{ Name = "Tundra", Material = "meadow", Tile = 5, Color = c(1.25, 0.95, 0.62),
		Rules = { MaximumTemperature = -4, TemperatureBlend = 8 } },
	{ Name = "Tundra gravel", Material = "stones", Tile = 2.9, Color = c(0.8, 0.8, 0.78),
		Rules = { MaximumTemperature = -5, TemperatureBlend = 6, Cover = 0.3, PatchSize = 32 } },
	{ Name = "Beach", Material = "beach", Tile = 9, Color = c(1, 0.95, 0.88), Rules = { MaximumHeight = 2.5, HeightBlend = 3 } },
	{ Name = "Scree", Material = "stones", Tile = 2.9, Color = c(0.75, 0.68, 0.6),
		Rules = { MinimumSlope = 30, SlopeBlend = 10, Cover = 0.55, PatchSize = 32 } },
	{ Name = "Rock", Material = "crag", Tile = 30, Color = c(0.8, 0.76, 0.72), Rules = { MinimumSlope = 36, SlopeBlend = 10 } },
	{ Name = "Snow", Color = c(0.86, 0.9, 0.95), Rules = { MaximumTemperature = -13, TemperatureBlend = 6, MaximumSlope = 48, SlopeBlend = 12, Roughness = 0.6 } },
	{ Name = "Ice", Color = c(0.66, 0.79, 0.9), Rules = { MaximumTemperature = -34, TemperatureBlend = 10, Roughness = 0.35 } },
}

-- Lays the rows on a Terrain.
function PlanetGround.Cover(ground: Terrain)
	for index, row in ROWS do
		local layer = Instance.new("TerrainLayer")
		layer.Name = row.Name
		layer.Index = index - 1
		layer.Color = row.Color
		if row.Material ~= nil then
			layer.MaterialId = `demoassets/shared/image/ground/{row.Material}.amat`
			layer.TileSize = row.Tile or 4
		end
		for property, value in row.Rules do
			(layer :: any)[property] = value
		end
		layer.Parent = ground
	end
end

return PlanetGround
