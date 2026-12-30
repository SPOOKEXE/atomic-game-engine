--!native
--!strict
--!optimize 2
-- Which groups of animals belong to which piece of ground: a pure function of the planet's seed, the piece, and how
-- much of each biome it has. The ball is cut into bands of latitude, and each band into cells as wide as it is high.

local Chance = require(script.Parent.Chance)
local Kinds = require(script.Parent.Kinds)

local Cells = {}

-- Metres from one side of a cell to the other.
Cells.Wide = 320

-- Where a group lives. The place is in degrees, and `Seed` is its own for all that chance decides of it.
export type Home = { Species: Kinds.Species, Seed: number, Latitude: number, Longitude: number, Count: number }

local function band(radius: number): number
	return Cells.Wide / radius
end

-- How many cells there are round a band.
local function round(radius: number, row: number): number
	local latitude = (row + 0.5) * band(radius) - math.pi / 2
	return math.max(math.floor(2 * math.pi * math.cos(latitude) * radius / Cells.Wide), 1)
end

-- Calls `each(row, column)` for all cells within `reach` metres of a place.
function Cells.Around(radius: number, latitude: number, longitude: number, reach: number, each: (row: number, column: number) -> ())
	local rows = math.floor(math.pi / band(radius))
	local own = math.floor((math.rad(latitude) + math.pi / 2) / band(radius))
	local far = math.ceil(reach / Cells.Wide)
	for row = math.max(own - far, 0), math.min(own + far, rows) do
		local many = round(radius, row)
		local column = math.floor((math.rad(longitude) + math.pi) / (2 * math.pi) * many)
		local span = math.min(far, math.floor((many - 1) / 2))
		for step = -span, span do
			each(row, (column + step) % many)
		end
	end
end

-- One number for a cell. Rows and columns are below 2^24 each on any planet a map can show.
function Cells.Key(row: number, column: number): number
	return row * 16777216 + column
end

-- A place in a cell, in degrees: `north` and `east` go from 0 to 1 across it.
function Cells.Place(radius: number, row: number, column: number, north: number, east: number): (number, number)
	return math.deg((row + north) * band(radius) - math.pi / 2), (column + east) / round(radius, row) * 360 - 180
end

-- The groups of a cell. `shares` is how much of each biome is there, and of `Kinds.Water` 1 where there is water. At
-- the border of two biomes both are there, each as often as its share.
function Cells.Homes(
	seed: number, radius: number, row: number, column: number,
	shares: { [string]: number }, species: { [string]: { Kinds.Species } }, hashes: { [Kinds.Species]: number }
): { Home }
	local homes: { Home } = {}
	local cell = bit32.bxor(row * 40503 % 4294967296, column * 65537 % 4294967296, seed * 2654435 % 4294967296)
	local area = (Cells.Wide / 1000) ^ 2
	for biome, share in shares do
		for _, one in species[biome] or {} do
			local own = hashes[one]
			-- Whole groups by the area, and one more by chance for what is left over.
			local groups = math.min(math.floor(one.PerKm2 * area * share + Chance(cell, own, 1)), 40)
			for index = 1, groups do
				local mine = bit32.bxor(math.floor(Chance(cell, own, index * 7 + 2) * 4294967296), own)
				local latitude, longitude = Cells.Place(radius, row, column, Chance(mine, 1, 11), Chance(mine, 2, 12))
				table.insert(homes, {
					Species = one,
					Seed = mine,
					Latitude = latitude,
					Longitude = longitude,
					Count = math.floor(one.Count[1] + Chance(mine, 3, 13) * (one.Count[2] - one.Count[1] + 1)),
				})
			end
		end
	end
	-- The same order on every machine, whatever order the shares came in.
	table.sort(homes, function(a: Home, b: Home): boolean
		return a.Seed < b.Seed
	end)
	return homes
end

return Cells
