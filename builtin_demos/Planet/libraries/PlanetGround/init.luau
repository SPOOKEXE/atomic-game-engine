--!strict
-- What the land of Aurelia is made of: the ground materials of the demos, each in the climate it belongs to.
--
-- Every row names the temperatures in degrees and the moistures from 0 to 1 it likes, and how softly those end, so
-- one kind of ground thins out into the next. Later rows lie over earlier ones. A Terrain has room for 16 layers, and
-- the last two are left for woods seen from afar.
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
	{ Name = "Savanna", Material = "meadow", Tile = 4.2, Color = c(1.7, 1.2, 0.6),
		Rules = { MinimumTemperature = 20, TemperatureBlend = 6 } },
	{ Name = "Desert", Material = "ripples", Tile = 8, Color = c(1, 0.86, 0.7),
		Rules = { MaximumMoisture = 0.08, MoistureBlend = 0.24, MinimumTemperature = 10, TemperatureBlend = 6 } },
	{ Name = "Desert stones", Material = "pebbles", Tile = 2.2, Color = c(0.95, 0.74, 0.56),
		Rules = { MaximumMoisture = 0.08, MoistureBlend = 0.2, MinimumTemperature = 10, TemperatureBlend = 6, MinimumRock = 0.35, Cover = 0.45, PatchSize = 64 } },
	{ Name = "Meadow", Material = "meadow", Tile = 3.4, Color = c(0.85, 0.9, 0.7),
		Rules = { MinimumMoisture = 0.32, MoistureBlend = 0.2, MaximumTemperature = 21, TemperatureBlend = 6 } },
	{ Name = "Wood floor", Material = "woodland", Tile = 3.2, Color = c(0.68, 0.86, 0.55),
		Rules = { MinimumMoisture = 0.6, MoistureBlend = 0.28 } },
	{ Name = "Red earth", Material = "track", Tile = 3, Color = c(0.95, 0.66, 0.48),
		Rules = { MinimumMoisture = 0.5, MoistureBlend = 0.22, MinimumTemperature = 23, TemperatureBlend = 6 } },
	{ Name = "Rain forest", Material = "woodland", Tile = 3.2, Color = c(0.45, 0.72, 0.34),
		Rules = { MinimumMoisture = 0.74, MoistureBlend = 0.2, MinimumTemperature = 23, TemperatureBlend = 6 } },
	{ Name = "Tundra", Material = "meadow", Tile = 5, Color = c(1.25, 0.95, 0.62),
		Rules = { MaximumTemperature = -4, TemperatureBlend = 8 } },
	{ Name = "Tundra gravel", Material = "stones", Tile = 2.9, Color = c(0.8, 0.8, 0.78),
		Rules = { MaximumTemperature = -5, TemperatureBlend = 6, Cover = 0.3, PatchSize = 32 } },
	{ Name = "Beach", Material = "beach", Tile = 9, Color = c(1, 0.95, 0.88), Rules = { MaximumHeight = 2.5, HeightBlend = 3 } },
	{ Name = "Scree", Material = "stones", Tile = 2.9, Color = c(0.75, 0.68, 0.6),
		Rules = { MinimumSlope = 30, SlopeBlend = 10, Cover = 0.55, PatchSize = 32 } },
	{ Name = "Rock", Material = "crag", Tile = 30, Color = c(0.8, 0.76, 0.72), Rules = { MinimumSlope = 36, SlopeBlend = 10 } },
	{ Name = "Snow", Color = c(0.86, 0.9, 0.95), Rules = { MaximumTemperature = -13, TemperatureBlend = 6, MaximumSlope = 48, SlopeBlend = 12, Roughness = 0.6 } },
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
