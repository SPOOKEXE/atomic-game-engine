--!strict
-- What the ground is like under each stand that `RallyTrees` plants, so undergrowth and wood change together.

local TreeStands = require(script.Parent.Parent.RallyTrees.Stands)

local Stands = {}

-- Shares of dark spruce floor, birch glade, bracken slope and open moor under each stand of trees.
local FLOORS: { [string]: { number } } = {
	Wall = { 0.9, 0.05, 0.05, 0 },
	Birches = { 0.05, 0.6, 0.33, 0.02 },
	Clearing = { 0, 0.05, 0.33, 0.62 },
	Plantation = { 0.22, 0.1, 0.43, 0.25 },
	Pines = { 0.28, 0.06, 0.34, 0.32 },
}
-- Metres before and behind that are mixed in, so that one floor runs into the next.
local MIXED = { -16, -8, 0, 8, 16 }
local ASIDE = 15

-- `side` is -1 left of the road and 1 right of it. The four shares add up to one.
function Stands.At(along: number, side: number): (number, number, number, number)
	local spruce, birch, bracken, open = 0, 0, 0, 0
	for _, ahead in MIXED do
		local floor = FLOORS[TreeStands.At(along + ahead, side * ASIDE)]
		spruce += floor[1]
		birch += floor[2]
		bracken += floor[3]
		open += floor[4]
	end
	return spruce / #MIXED, birch / #MIXED, bracken / #MIXED, open / #MIXED
end

return Stands
