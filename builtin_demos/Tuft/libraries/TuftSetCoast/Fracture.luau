--!strict
--!native
-- How rock breaks: into blocks, each a flat face that stands in or out and leans its own way, and those into smaller
-- ones. A cliff is a sum of a few sizes of these, with its beds across them. Nothing here is smooth noise, which is
-- what makes stone look like dough.

local Fracture = {}

-- A number from 0 to 1 that depends on whole numbers alone.
local function chance(x: number, y: number, salt: number): number
	local h = bit32.bxor((x * 73856093) % 4294967296, (y * 19349663) % 4294967296, (salt * 83492791 + 40503) % 4294967296)
	h = bit32.bxor(h, bit32.rshift(h, 13))
	h = ((h % 65536) * 40503 + bit32.rshift(h, 16) * 30011) % 4294967296
	h = bit32.bxor(h, bit32.rshift(h, 11))
	return (h * 0.6180339887 + x * 0.7548776662 + y * 0.5698402910) % 1
end
Fracture.Chance = chance

-- What a block does at a place: how far it stands out in metres, how near the crack beside it is, from 0 in the crack
-- to 1, the block's own number from 0 to 1, and where its middle is.
export type Blocks = (u: number, v: number) -> (number, number, number, number, number)

-- Blocks `wide` by `tall` metres that stand up to `out` metres in or out and lean by up to `lean`.
function Fracture.Blocks(seed: number, wide: number, tall: number, out: number, lean: number): Blocks
	-- Six numbers for each block, kept: its middle, how far out, its lean both ways, its own number.
	local kept: { [number]: { number } } = {}
	local function block(column: number, row: number): { number }
		local key = column * 65536 + row
		local found = kept[key]
		if found then
			return found
		end
		local made = {
			(column + 0.12 + 0.76 * chance(column, row, seed)) * wide,
			(row + 0.12 + 0.76 * chance(column, row, seed + 1)) * tall,
			(chance(column, row, seed + 2) * 2 - 1) * out,
			(chance(column, row, seed + 3) * 2 - 1) * lean,
			(chance(column, row, seed + 4) * 2 - 1) * lean,
			chance(column, row, seed + 5),
		}
		kept[key] = made
		return made
	end
	return function(u: number, v: number): (number, number, number, number, number)
		local column, row = math.floor(u / wide), math.floor(v / tall)
		local near, second = math.huge, math.huge
		local best: { number } = nil :: any
		for c = column - 1, column + 1 do
			for r = row - 1, row + 1 do
				local one = block(c, r)
				local across, up = (u - one[1]) / wide, (v - one[2]) / tall
				-- Nearer to square corners than to round ones.
				local a, b = math.abs(across), math.abs(up)
				local far = math.max(a, b) + 0.35 * math.min(a, b)
				if far < near then
					near, second = far, near
					best = one
				elseif far < second then
					second = far
				end
			end
		end
		local du, dv = u - best[1], v - best[2]
		return best[3] + best[4] * du + best[5] * dv, math.min((second - near) * 9, 1), best[6], best[1], best[2]
	end
end

-- What a pillar does at a place: how far it stands out in metres, how near the slit beside it is, from 0 in the slit
-- to 1, the pillar's own number from 0 to 1 and another one, for the height it breaks off at.
export type Pillars = (metres: number) -> (number, number, number, number)

-- Upright pillars about `wide` metres across, rounded in front, that stand up to `out` metres in or out, with slits
-- of `slit` metres between them.
function Fracture.Pillars(seed: number, wide: number, out: number, slit: number): Pillars
	local function edge(index: number): number
		return (index + 0.62 * chance(index, 11, seed)) * wide
	end
	return function(metres: number): (number, number, number, number)
		local index = math.floor(metres / wide)
		if metres < edge(index) then
			index -= 1
		end
		local from, to = edge(index), edge(index + 1)
		local across = (metres - from) / (to - from) * 2 - 1
		local own = chance(index, 12, seed)
		local round = math.sqrt(math.max(1 - across * across, 0))
		return (own * 2 - 1) * out + (round - 0.7) * (to - from) * 0.3,
			math.min(math.min(metres - from, to - metres) / slit, 1), own, chance(index, 13, seed)
	end
end

-- Beds of unlike hardness: how far the bed at a height stands out, -0.5 to 0.5, how near its edge is, 0 at the edge,
-- and the bed's own number.
function Fracture.Beds(seed: number, thick: number): (metres: number) -> (number, number, number)
	return function(metres: number): (number, number, number)
		local at = metres / thick + math.noise(metres * 0.31 / thick, seed * 1.7, 0.5) * 0.9
		local index = math.floor(at)
		local inside = at - index
		local own = chance(index, 7, seed)
		return own - 0.5, math.min(inside, 1 - inside) * 2, own
	end
end

return Fracture
