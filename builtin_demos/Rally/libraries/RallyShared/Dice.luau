--!strict
--!optimize 2
-- The numbers of a `Random`, taken from the engine a block at a time. The meshes and plants want millions of them while the
-- demo loads, and a call into the engine for each takes longer than what is done with it.

local Dice = {}
Dice.__index = Dice

local BLOCK = 64
local readf32 = buffer.readf32
local NONE = buffer.create(0)

type Fields = { Source: Random, Drawn: buffer, At: number }
export type Dice = typeof(setmetatable({} :: Fields, Dice))

-- Draws the same numbers as `Random.new(seed)`.
function Dice.new(seed: number): Dice
	return setmetatable({ Source = Random.new(seed), Drawn = NONE, At = BLOCK }, Dice)
end

local function Next(self: Dice): number
	local at = self.At
	if at == BLOCK then
		self.Drawn, at = self.Source:NextNumbers(BLOCK), 0
	end
	self.At = at + 1
	return readf32(self.Drawn, at * 4)
end

-- From 0 up to 1, or from `low` up to `high`.
function Dice.NextNumber(self: Dice, low: number?, high: number?): number
	local value = Next(self)
	return if low ~= nil and high ~= nil then low + value * (high - low) else value
end

-- A whole number from `low` to `high`, both of them included.
function Dice.NextInteger(self: Dice, low: number, high: number): number
	local span = high - low + 1
	return low + math.min(math.floor(Next(self) * span), span - 1)
end

return Dice
