--!strict
-- How deep the water stands on the asphalt, for spray and sound. The same pattern as `level` in the road's shader,
-- read from the same picture, so a wheel splashes where the eye sees water. The repairs and stones are left out.

local Path = require(script.Parent.Path)

local Puddle = {}

-- How much of the water lies in few wide sheets, 0 to 1. At 0 there are only the small pools of the wheel tracks. The
-- shader is given the same number.
Puddle.Sheets = 1
-- Where in the pattern of patches such a sheet begins, and where it is full.
Puddle.SheetFrom = 0.55
Puddle.SheetFull = 0.64
-- How much a sheet lifts the water, in the shader's measure of the stones. Lane middles and the crown still stand out of it.
Puddle.SheetDeep = 2.2

-- How hollow the road must be for a pool of its own outside the sheets, 0 to 1. Lower and there are many small ones.
Puddle.PoolsFrom = 0.765

local pattern: buffer? = nil
local side = 0
-- The pattern blurred to blocks of this many texels a side, as the shader reads it for the shape of a pool: the red
-- channel, then the blue, of every block.
local BLOCK = 32
local calm: { { number } } = {}
local blocks = 0

-- `pixels` is the `Macro` skin as painted, four bytes a texel, `size` texels square.
function Puddle.Learn(pixels: buffer, size: number)
	pattern, side = pixels, size
	blocks = size // BLOCK
	local red, blue = table.create(blocks * blocks, 0), table.create(blocks * blocks, 0)
	for row = 0, blocks - 1 do
		for column = 0, blocks - 1 do
			local sumRed, sumBlue = 0, 0
			-- Every fourth texel each way is enough for a mean.
			for y = 2, BLOCK - 1, 4 do
				for x = 2, BLOCK - 1, 4 do
					local place = ((row * BLOCK + y) * size + column * BLOCK + x) * 4
					sumRed += buffer.readu8(pixels, place)
					sumBlue += buffer.readu8(pixels, place + 2)
				end
			end
			local share = 1 / (255 * (BLOCK / 4) ^ 2)
			red[row * blocks + column + 1], blue[row * blocks + column + 1] = sumRed * share, sumBlue * share
		end
	end
	calm = { red, blue }
end

-- The blurred pattern between the middles of its blocks, at a place in tiles.
local function Calm(channel: number, x: number, y: number): number
	local list = calm[channel]
	local left, top = (x % 1) * blocks - 0.5, (y % 1) * blocks - 0.5
	local column, row = math.floor(left), math.floor(top)
	local shareX, shareY = left - column, top - row
	local column2, row2 = (column + 1) % blocks, (row + 1) % blocks
	column, row = column % blocks, row % blocks
	local upper = math.lerp(list[row * blocks + column + 1], list[row * blocks + column2 + 1], shareX)
	local lower = math.lerp(list[row2 * blocks + column + 1], list[row2 * blocks + column2 + 1], shareX)
	return math.lerp(upper, lower, shareY)
end

-- One channel of the pattern, 0 to 1, at a place in tiles.
local function Read(pixels: buffer, x: number, y: number, channel: number): number
	local column = math.floor((x % 1) * side) % side
	local row = math.floor((y % 1) * side) % side
	return buffer.readu8(pixels, (row * side + column) * 4 + channel) / 255
end

local function Smooth(low: number, high: number, value: number): number
	local share = math.clamp((value - low) / (high - low), 0, 1)
	return share * share * (3 - 2 * share)
end

-- 0 is a mere film, 1 a deep pool. 0 off the road, and until the road is painted.
function Puddle.At(along: number, aside: number): number
	local off = math.abs(aside)
	if pattern == nil or off > Path.HalfWidth then
		return 0
	end
	local at = Path.Point(along, aside)
	local laps = math.floor(Path.Length / 47 + 0.5) / Path.Length
	local inLane = off - (math.floor(off / Path.LaneWidth) + 0.5) * Path.LaneWidth
	local track = if off < 2 * Path.LaneWidth then math.exp(-(((math.abs(inLane) - 0.77) / 0.3) ^ 2)) else 0
	local hollow = 0.30 * Calm(1, at.X / 61, at.Z / 61)
		+ 0.52 * Calm(2, aside / 13 + along * 20 / Path.Length, along * laps)
		+ 0.10 * Read(pattern, (at.X + 7) / 4.7, (at.Z + 7) / 4.7, 1)
		+ 0.30 * track
		+ 0.07 * Smooth(4.6, 6.9, off)
	hollow -= 0.075 * (1 - Smooth(0.12, 0.42, math.abs(inLane))) + 0.015 * (1 - Smooth(3, 4, off))
	local spans = math.floor(Path.Length / 94 + 0.5) / Path.Length
	local lieX, lieY = aside / 17 + along * 10 / Path.Length + 0.31, along * spans
	local broad = 0.62 * Calm(1, lieX, lieY) + 0.20 * Calm(2, lieX, lieY) + 0.18 * Calm(1, at.X / 61, at.Z / 61)
	local spread = Puddle.Sheets * Puddle.SheetDeep * Smooth(Puddle.SheetFrom, Puddle.SheetFull, broad)
	return math.clamp((hollow - Puddle.PoolsFrom) * 11 + spread + 0.4, 0, 1)
end

return Puddle
