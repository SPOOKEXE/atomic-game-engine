--!native
--!strict
--!optimize 2
-- Cells that cover a ball from pole to pole: rows of one height, and in each row as many cells as are about as wide.
-- A cell is known by a number that is the same for everybody, so what stands in it can follow from that alone.

local Grid = {}
Grid.__index = Grid

export type Cell = {
	-- Of the row and the column, for `Hash`.
	Key: number,
	Row: number,
	Column: number,
	-- Of its middle, in degrees.
	Latitude: number,
	Longitude: number,
	-- Metres from its middle to its sides, to the north and to the east.
	North: number,
	East: number,
}

type Fields = { Rows: number, Metres: number, Radius: number }
export type Grid = typeof(setmetatable({} :: Fields, Grid))

-- Rows fit in here, and so do columns, and a row times this and a column are whole numbers still.
local WIDE = 2 ^ 26

function Grid.new(radius: number, metres: number): Grid
	return setmetatable({ Rows = math.max(math.round(math.pi * radius / metres), 2), Metres = metres, Radius = radius }, Grid)
end

local function Columns(self: Grid, row: number): number
	local latitude = ((row + 0.5) / self.Rows - 0.5) * math.pi
	return math.max(math.round(2 * math.pi * self.Radius * math.cos(latitude) / self.Metres), 1)
end

function Grid.At(self: Grid, row: number, column: number): Cell
	local columns = Columns(self, row)
	local latitude = (row + 0.5) / self.Rows * 180 - 90
	return {
		Key = row * WIDE + column,
		Row = row,
		Column = column,
		Latitude = latitude,
		Longitude = (column + 0.5) / columns * 360 - 180,
		North = math.pi * self.Radius / self.Rows * 0.5,
		East = math.pi * self.Radius * math.cos(math.rad(latitude)) / columns,
	}
end

-- Gives `visit` every cell with a middle within `reach` metres of a place on the ball, and how far off that is.
function Grid.Near(self: Grid, latitude: number, longitude: number, reach: number, visit: (key: number, row: number, column: number, far: number) -> ())
	local tall = 180 / self.Rows
	local metres = math.rad(1) * self.Radius
	local middle = (latitude + 90) / tall
	local rows = reach / self.Metres + 1
	for row = math.max(math.floor(middle - rows), 0), math.min(math.ceil(middle + rows), self.Rows - 1) do
		local north = ((row + 0.5) * tall - 90 - latitude) * metres
		local left = reach * reach - north * north
		if left < 0 then
			continue
		end
		local columns = Columns(self, row)
		local wide = 360 / columns
		local east = metres * math.cos(math.rad((row + 0.5) * tall - 90))
		local here = (longitude + 180) / wide - 0.5
		local out = math.min(math.sqrt(left) / math.max(east * wide, 1e-3), columns / 2)
		for index = math.ceil(here - out), math.floor(here + out) do
			local off = (index - here) * wide * east
			local column = index % columns
			visit(row * WIDE + column, row, column, math.sqrt(north * north + off * off))
		end
	end
end

-- The number of the cell that a place on the ball is in.
function Grid.Key(self: Grid, latitude: number, longitude: number): number
	local row = math.clamp((latitude + 90) / 180 * self.Rows // 1, 0, self.Rows - 1)
	local columns = Columns(self, row)
	return row * WIDE + (longitude + 180) / 360 * columns // 1 % columns
end

-- Another one for each planet.
local seed = 0
function Grid.Sow(planet: number)
	seed = planet * 2654435 % 4294967296
end

-- What was sown last, for those that keep a `Hash`.
function Grid.Sown(): number
	return seed
end

-- 0 to 1 from whole numbers and the planet's `Seed` alone, the same on every machine.
function Grid.Hash(key: number, index: number, salt: number): number
	local high, low = key // WIDE, key % WIDE
	local h = bit32.bxor(seed, high * 73856093 % 4294967296, low * 19349663 % 4294967296, index * 83492791 % 4294967296, salt * 265443576 % 4294967296)
	h = bit32.bxor(h, bit32.rshift(h, 15))
	h = (h % 65536 * 48271 + bit32.rshift(h, 16) * 40503 * 7) % 4294967296
	h = bit32.bxor(h, bit32.rshift(h, 13))
	h = (h % 65536 * 60493 + bit32.rshift(h, 16) * 19990303 % 65536 * 65536) % 4294967296
	return bit32.bxor(h, bit32.rshift(h, 16)) / 4294967296
end

return Grid
