--!strict
--!optimize 2
-- Which tree stands where. The wood changes along the road: a wall of spruce, an edge of birches, a clearing with a
-- view, a plantation, a stand of pines. Both sides have an order of their own, and every place comes from the seed.

local Path = require(script.Parent.Parent.RallyTrack.Path)
local Pace = require(script.Parent.Parent.RallyShared.Pace)

local Stands = {}

export type Stand = "Wall" | "Birches" | "Clearing" | "Plantation" | "Pines"

local SEED = 20260924
-- Pines stand among the spruces of a wall and in the wood behind. Without it only in stands of their own.
local PINES_IN_WALLS = true
-- Tops go up and down over the length of a view and the edge of a wall goes back in bays, so that what the haze parts are no
-- even rows. Without it every wall has one height and an edge along the road.
local LAYERS_MIXED = true
-- Past some 40 metres from the road nearly all tall trees are slim spruces: what shows of them is a soft edge in the haze.
-- Nearer the broad ones stay, or the sky would show through. Without it the mix is one and the same all the way.
local SLIM_BEHIND = true
-- Trees with leaves are nearly as light as each other. Without it single ones shine out of the dark wood.
local EVEN_LEAVES = true
-- Small spruces keep behind the first tall trunks where the road bends towards them. Without it they stand before the road
-- ahead, for a camera behind the car as for the driver.
local OPEN_BENDS = true
local CELL = 16
-- Microseconds of work in a square, in a place on its grid and in a tree that grows there, with what `plant` does.
local SQUARE_COST, PLACE_COST, TREE_COST = 14, 0.55, 4.6
Stands.Reach = 400 -- metres from the road that carry trees
local NEAREST = Path.HalfWidth + 5.4 -- metres from the middle of the road at which small trees begin

-- Shares of each stand, in the order they are drawn from. A clearing never follows a clearing.
local ORDER: { Stand } = { "Wall", "Birches", "Wall", "Plantation", "Birches", "Wall", "Clearing", "Pines" }
local LONG = {
	Wall = { 170, 360 },
	Birches = { 110, 260 },
	Clearing = { 110, 210 },
	Plantation = { 90, 200 },
	Pines = { 120, 260 },
}

type Stretch = { Till: number, Kind: Stand }
local sides: { { Stretch } } = {}
for side = 1, 2 do
	local dice = Random.new(SEED + side * 977)
	local list: { Stretch } = {}
	local at, last = 0, ""
	while at < Path.Length do
		local kind = ORDER[dice:NextInteger(1, #ORDER)]
		if kind ~= last then
			local long = LONG[kind]
			at += dice:NextNumber(long[1], long[2])
			table.insert(list, { Till = at, Kind = kind })
			last = kind
		end
	end
	sides[side] = list
end

-- The stand beside the road there. The edge between two stands wanders, so none ends along a ruled line.
function Stands.At(along: number, aside: number): Stand
	local off = math.abs(aside)
	local list = sides[if aside < 0 then 1 else 2]
	local place = (along + 26 * math.noise(off / 31, along / 90, SEED % 97 + 0.5) + 9 * math.noise(off / 7, along / 23, 3.5)) % Path.Length
	local low, high = 1, #list
	while low < high do
		local middle = (low + high) // 2
		if list[middle].Till > place then
			high = middle
		else
			low = middle + 1
		end
	end
	return list[low].Kind
end

-- What a stand is made of at a distance from the road: metres between trees, and the share of each kind. With `Under`
-- its small trees live in the shade of the tall ones, and are the dark ground that trunks stand out from.
type Mix = { { string | number } }
type Rule = { Till: number, Gap: number, Mix: Mix, Under: boolean? }

-- The young ones low between the trunks keep the haze at the end of the wood from showing as a pale strip on the ground.
local WOOD: Mix = { { "Deep1", 25 }, { "Deep2", 22 }, { "Deep4", 22 }, { "Deep3", 13 }, { "Edge2", 9 }, { "Snag1", 1.5 }, { "Birch3", 2 }, { "Log1", 2.5 }, { "Stump1", 1 }, { "Young2", 16 } }
-- Behind the bare trunks of the front rows young spruces stand in the shade. They close the view: without them the eye
-- goes a hundred metres in between the trunks, and the haze in there is brighter than the wood.
local SCREEN: Mix = { { "Deep1", 20 }, { "Deep2", 18 }, { "Deep4", 14 }, { "Deep3", 10 }, { "Young2", 34 }, { "Snag1", 1 }, { "Log1", 2 } }
local FAR: Mix = { { "Deep1", 36 }, { "Edge1", 18 }, { "Deep3", 20 }, { "Birch3", 8 }, { "Pine2", 8 } }
local RULES: { [Stand]: { Rule } } = {
	Wall = {
		{ Till = 16.5, Gap = 2.3, Mix = { { "Deep1", 21 }, { "Deep2", 18 }, { "Deep4", 18 }, { "Deep3", 15 }, { "Edge2", 14 }, { "Birch1", if SLIM_BEHIND then 2 else 4 }, { "Rowan1", if SLIM_BEHIND then 2 else 4 }, { "Young1", 3 }, { "Young2", 9 }, { "Brush1", 6 }, { "Shoot1", 3 } } },
		{ Till = 21, Gap = 2.5, Mix = { { "Edge1", 8 }, { "Edge2", 19 }, { "Deep2", 15 }, { "Deep4", 12 }, { "Deep3", 12 }, { "Deep1", 16 }, { "Young1", 6 }, { "Young2", 12 }, { "Brush1", 6 }, { "Rowan1", 3 }, { "Birch1", 4 }, { "Shoot1", 3 } } },
		{ Till = 42, Gap = 3.15, Mix = SCREEN, Under = true },
		{ Till = 75, Gap = 3.9, Mix = WOOD, Under = true },
		{ Till = 150, Gap = 5.8, Mix = WOOD },
	},
	Birches = {
		{ Till = 20, Gap = 2.9, Mix = { { "Birch1", 20 }, { "Birch2", 22 }, { "Rowan1", 9 }, { "Rowan2", 8 }, { "Aspen1", 10 }, { "Shoot1", 18 }, { "Young1", 9 }, { "Edge2", 4 } } },
		{ Till = 34, Gap = 3, Mix = { { "Birch1", 22 }, { "Birch2", 12 }, { "Birch3", 20 }, { "Edge1", 20 }, { "Edge2", 16 }, { "Aspen1", 6 }, { "Snag2", 4 } } },
		{ Till = 80, Gap = 3.4, Mix = WOOD, Under = true },
		{ Till = 150, Gap = 5.8, Mix = WOOD },
	},
	Clearing = {
		{ Till = 95, Gap = 8.5, Mix = { { "Young1", 26 }, { "Shoot1", 28 }, { "Stump1", 26 }, { "Log1", 7 }, { "Birch2", 5 }, { "Snag2", 3 }, { "Rowan1", 5 } } },
		{ Till = 112, Gap = 3, Mix = { { "Edge1", 32 }, { "Edge2", 22 }, { "Deep3", 16 }, { "Birch2", 14 }, { "Birch3", 12 }, { "Rowan2", 4 } } },
		{ Till = 170, Gap = 3.4, Mix = WOOD },
	},
	Plantation = {
		{ Till = 62, Gap = 1.9, Mix = { { "Young1", 26 }, { "Young2", 66 }, { "Shoot1", 5 }, { "Birch2", 1.4 }, { "Rowan1", 1.6 } } },
		{ Till = 84, Gap = 2.8, Mix = { { "Edge1", 36 }, { "Edge2", 32 }, { "Deep2", 12 }, { "Deep3", 20 } } },
		{ Till = 150, Gap = 4, Mix = WOOD },
	},
	Pines = {
		{ Till = 16.5, Gap = 3, Mix = { { "Pine1", 34 }, { "Pine2", 26 }, { "Birch2", 10 }, { "Edge2", 12 }, { "Rowan1", 6 }, { "Shoot1", 6 }, { "Young1", 4 }, { "Young2", 6 }, { "Brush1", 6 } } },
		{ Till = 26, Gap = 2.5, Mix = { { "Pine1", 13 }, { "Pine2", 9 }, { "Birch2", 9 }, { "Shoot1", 19 }, { "Young1", 22 }, { "Young2", 13 }, { "Rowan1", 7 }, { "Edge2", 8 } } },
		{ Till = 62, Gap = 3, Mix = { { "Pine1", 24 }, { "Pine2", 23 }, { "Young2", 24 }, { "Edge2", 13 }, { "Birch1", 8 }, { "Snag1", 2 }, { "Deep2", 6 } }, Under = true },
		{ Till = 150, Gap = 5.8, Mix = { { "Pine1", 40 }, { "Pine2", 40 }, { "Deep1", 20 } } },
	},
}
-- Metres from the middle of the road at which the first trunks stand: four or so from the asphalt, behind the grass.
local FRONT = Path.HalfWidth + 4.2
-- On the inner side of a bend they stand further back, so that a driver in the inner lanes sees 75 metres of road past them.
local INNER_LANE = 5
local SIGHT = 75
local BEND_STEP = 6
-- How sharply the road bends to the right near each place, over the stretch that such a view goes through, and to the left.
local sharpest: { { number } } = { {}, {} }
for index = 0, math.ceil(Path.Length / BEND_STEP) do
	local left, right = 0, 0
	for ahead = -30, 30, BEND_STEP do
		local curve = Path.Curve((index * BEND_STEP + ahead) % Path.Length)
		left, right = math.max(left, -curve), math.max(right, curve)
	end
	sharpest[1][index + 1], sharpest[2][index + 1] = left, right
end

-- Metres from the middle of the road to the first tall trunks on that side, where a wall, birches or pines stand. In a
-- clearing and a plantation none do.
function Stands.Front(along: number, aside: number): number
	local bend = sharpest[if aside < 0 then 1 else 2][along % Path.Length // BEND_STEP + 1]
	return math.max(FRONT, INNER_LANE + SIGHT * SIGHT / 8 * bend)
end

local BEHIND_SHARES: { [string]: number } = { Deep1 = 0.75, Deep3 = 0.7, Deep2 = 1.3, Deep4 = 1.35, Edge2 = 1.6, Birch1 = 0.4, Birch3 = 0.6, Rowan1 = 0.4 }
if PINES_IN_WALLS then
	for _, mix in { RULES.Wall[1].Mix, RULES.Wall[2].Mix, SCREEN, WOOD, FAR } do
		-- About one tall conifer of four, by the weight that these have in the mix.
		local tall = 0
		for _, entry in mix do
			if string.find(entry[1] :: string, "Deep") then
				tall += entry[2] :: number
			end
		end
		local behind = SLIM_BEHIND and (mix == WOOD or mix == FAR)
		if behind then
			for _, entry in mix do
				entry[2] = (entry[2] :: number) * (BEHIND_SHARES[entry[1] :: string] or 1)
			end
		end
		table.insert(mix, { "Pine2", (if behind then 0.09 elseif SLIM_BEHIND then 0.18 else 0.24) * tall })
		table.insert(mix, { "Pine1", (if behind then 0.03 elseif SLIM_BEHIND then 0.07 else 0.1) * tall })
	end
end

local TIGHTEST, LOOSEST = 1.9, 9
for _, rules in RULES do
	table.insert(rules, { Till = 240, Gap = 7, Mix = FAR })
	table.insert(rules, { Till = Stands.Reach, Gap = 9, Mix = FAR })
	for _, rule in rules do
		-- Shares add up as they go, so one number picks a kind.
		local sum = 0
		local running: Mix = {}
		for _, entry in rule.Mix do
			sum += entry[2] :: number
			table.insert(running, { entry[1], sum })
		end
		rule.Mix = running
	end
end

-- What stands lower than a car's roof, and may stand at the ditch.
local SMALL: { [string]: boolean } = { Log1 = true, Brush1 = true, Stump1 = true, Young1 = true, Young2 = true, Shoot1 = true }
local YOUNG: { [string]: boolean } = { Young1 = true, Young2 = true, Shoot1 = true }
-- Past this many metres from the road every tile of 64 metres holds two kinds only. To the renderer each kind in a
-- tile is a batch to look at and a box for its rays to go through, and nobody can tell trees apart that far in.
local PLAIN = 110
local TILE = 64
local PAIRS = if SLIM_BEHIND then { { "Deep2", "Edge2" }, { "Deep4", "Deep3" }, { "Edge2", "Deep4" }, { "Deep4", "Edge1" }, { "Deep2", "Deep1" }, { "Edge2", "Deep2" }, { "Deep2", "Pine2" }, { "Edge2", "Deep4" } } else { { "Deep2", "Pine1" }, { "Deep3", "Deep1" }, { "Pine2", "Deep4" }, { "Deep4", "Edge1" }, { "Deep1", "Edge2" }, { "Deep3", "Birch3" }, { "Deep2", "Pine2" }, { "Edge2", "Deep4" } }

local function PairOf(x: number, z: number): { string }
	local tileX, tileZ = math.floor(x / TILE), math.floor(z / TILE)
	return PAIRS[(tileX * 73856093 + tileZ * 19349663) % 1009 % #PAIRS + 1]
end

-- How far trees with leaves are turned out of the direction to the road, both ways together. A conifer has another outline
-- from each side, so those look any way.
local WAVER = 2.2
-- How much the wood is bunched, for conifers and for the rest: in a bunch the crowns grow into each other, and between two
-- bunches is a gap. Metres across one bunch and gap are twice `BUNCH`.
local BUNCH, TIGHTLY, LOOSELY = 9, 2.3, 0.55
-- And within a bunch the trees of a wall or a pine wood stand close in twos and threes. Every square of `CLUMP` metres
-- draws its trees towards a place of its own, by up to `DRAWN` of the way: some hardly, some until their roots cross.
local CLUMP, DRAWN = 4.7, 0.85
-- Metres by which the edge of such a wood steps back in places, and how far a single tree may stand behind the edge.
local INDENT, BEHIND = if LAYERS_MIXED then 10 else 7, if LAYERS_MIXED then 7 else 5
-- Metres from one bay to the next, and by how much of their height the tops rise and fall over some 70 metres.
local BAY, ROLL = if LAYERS_MIXED then 21 else 13, if LAYERS_MIXED then 0.5 else 0
-- Radians a tall tree may stand off the plumb line, most of them by far less. Of those further in than `HUNG` metres,
-- where none can reach over the road, one in `HANGS` was half blown over and hangs in its neighbours.
local LEAN = 0.05
local HUNG, HANGS = 26, 90
-- Trees with leaves, which are all of one age.
local BROAD: { [string]: boolean } = { Birch1 = true, Birch2 = true, Birch3 = true, Aspen1 = true, Rowan1 = true, Rowan2 = true }
-- The conifers are not. Of the tall ones some stand low between the others and a few rise over them: the share of
-- each up to and with it, its smallest scale, and what the largest has more.
local AGES = { { 0.22, 0.56, 0.16 }, { 0.82, 0.82, 0.26 }, { 1, 1.18, 0.21 } }
-- Here and there wind has taken the tall conifers of the front rows and the sky shows through, up to this far from the road.
local WINDFALL, OPENING = 48, -0.4

-- One bent, forked, broken or dead spruce in so many metres on each side, in the front rows where its top is seen. They
-- take turns, and the two sides are half a round apart: past four of these the haze has closed, so no view shows the same
-- one twice on a side.
local ODDS: { string } = { "Odd1", "Odd4", "Odd2", "Odd3" }
local APART, ODD_TILL = 52, 24
-- One small dead spruce in so many metres has gone over: in turn two hang in their neighbours, and one lies along the edge
-- beside its stump. They are lower than the crowns, so none shows against the sky.
local FALLEN, FALLEN_APART = "Odd4", 34

-- Dead stems and twigs between the first trunks of a wall or a pine wood. Noise over some `THICKET` metres is above `CAUGHT` in
-- about one place of three: there it is a tangle, and nothing in the rest. They reach `TANGLED` metres in, where the dark begins.
-- How much of its light a conifer has lost `DEEP` metres further in than `LIT`, which counts from the first trunks. The outer rows
-- keep all of theirs, so that green stands before the dark. 0 leaves the inside as light as the edge.
local INSIDE, LIT, DEEP = 0.4, 6, 9
-- Dark brushwood stands beside this share of the trees from `MURKY[1]` to `MURKY[2]` metres behind the first trunks. It closes the
-- bright holes between them near the ground.
local MURK, MURKY = 0.65, { 6, 30 }
local THICKET, CAUGHT, TANGLED = 7, 0.1, 12

-- A number from 0 to 1 that belongs to a square of the plain.
local function Lot(x: number, z: number, salt: number): number
	return (x * 7919 + z * 104729 + salt * 611953) % 1013 / 1013
end

local function Aged(girth: number): number
	local from = 0
	for _, age in AGES do
		if girth <= age[1] then
			return age[2] + age[3] * (girth - from) / (age[1] - from)
		end
		from = age[1]
	end
	return 1
end

-- Metres from the road within which a tree's foot can be seen from it, and stands exactly on the ground.
local SEEN = 34
-- From here on the land is drawn in coarser cells (FINE in RallyTrack/Ground.luau) and lies up to 0.9 m off the height
-- the road gives, so trees stand deeper. Past Ground.Reach only the rough apron lies below, metres lower.
local COARSE = 110

-- Is told of a tree. `aside` is below zero on the left of the road. `leanX` and `leanZ` are the X and Z of the quaternion that
-- leans the tree after its turn.
export type Plant = (kind: string, at: Vector3, scale: number, turn: number, tint: number, aside: number, leanX: number, leanZ: number) -> ()
-- The wood in slices, cut round the origin as a cake is: from the metres between a place and each slice, and how one grows.
export type Wood = {
	Apart: { number },
	Grow: (slice: number, plant: Plant) -> (),
}

-- Cuts the wood into so many slices, each about as long along the road. `Grow` calls `plant` for every tree of one, tile after
-- tile, so that what is near each other comes together, and waits for a frame now and then. A slice grows once. What its
-- trees are does not depend on when, but for the odd ones of a stretch that a cut goes through.
function Stands.Cut(slices: number, from: Vector3): Wood
	-- Squares of the plain that the wood covers.
	local reach = Stands.Reach + CELL
	local cells: { [number]: boolean } = {}
	local lists: { { Vector3 } } = {}
	local apart: { number } = {}
	for slice = 1, slices do
		lists[slice], apart[slice] = {}, math.huge
	end
	for along = 0, Path.Length, CELL do
		local frame = Path.Frame(along)
		local right = Vector3.new(frame.RightVector.X, 0, frame.RightVector.Z).Unit
		for aside = -reach, reach, CELL * 0.7 do
			local at = frame.Position + right * aside
			local x, z = math.floor(at.X / CELL), math.floor(at.Z / CELL)
			local key = (x + 4096) * 8192 + z + 4096
			if not cells[key] then
				cells[key] = true
				local middleX, middleZ = (x + 0.5) * CELL, (z + 0.5) * CELL
				local slice = math.floor(math.atan2(middleZ, middleX) / (2 * math.pi) % 1 * slices) % slices + 1
				table.insert(lists[slice], Vector3.new(x, 0, z))
				apart[slice] = math.min(apart[slice], math.sqrt((middleX - from.X) ^ 2 + (middleZ - from.Z) ^ 2) - CELL)
			end
		end
	end

	-- Heights are asked for once at the corners of a grid. Asking the road for each of 200,000 trees takes seconds.
	local heights: { [number]: number } = {}
	local function Grid(x: number, z: number, wide: number): number
		local key = ((x + 8192) * 16384 + z + 8192) * 2 + wide // CELL
		local high = heights[key]
		if high == nil then
			high = Path.Height(x * wide, z * wide)
			heights[key] = high
		end
		return high
	end
	local function Ground(x: number, z: number, wide: number): number
		local gridX, gridZ = x / wide, z / wide
		local cellX, cellZ = math.floor(gridX), math.floor(gridZ)
		local shareX, shareZ = gridX - cellX, gridZ - cellZ
		local near = Grid(cellX, cellZ, wide) * (1 - shareX) + Grid(cellX + 1, cellZ, wide) * shareX
		local far = Grid(cellX, cellZ + 1, wide) * (1 - shareX) + Grid(cellX + 1, cellZ + 1, wide) * shareX
		return near * (1 - shareZ) + far * shareZ
	end

	-- The square's own dice, drawn some at a time: a call into the engine for each number costs more than the number.
	local dice: Random, drawn: buffer, block: number, thrown: number = Random.new(0), buffer.create(0), 0, 0
	local function Roll(): number
		if thrown == block then
			drawn, thrown = dice:NextNumbers(block), 0
		end
		thrown += 1
		return buffer.readf32(drawn, thrown * 4 - 4)
	end

	local taken: { [number]: boolean } = {}
	local function Grow(cell: Vector3, plant: Plant)
		local left, back = cell.X * CELL, cell.Z * CELL
		local middleX, middleZ = left + CELL / 2, back + CELL / 2
		local alongMiddle, asideMiddle = Path.Nearest(middleX, middleZ)
		local offMiddle = math.abs(asideMiddle)
		if offMiddle >= reach then
			return
		end
		local right = Path.Frame(alongMiddle).RightVector
		local out = if asideMiddle < 0 then right else -right
		local roadward = math.atan2(-out.Z, out.X)
		local close = offMiddle < 130
		local far = RULES[Stands.At(alongMiddle, asideMiddle)]
		-- The grid places are drawn on, as fine as the tightest stand this square may hold.
		local tight = TIGHTEST
		if not close then
			tight = LOOSEST
			for _, rule in far do
				if offMiddle < rule.Till + CELL then
					tight = math.min(tight, rule.Gap)
				end
			end
		end
		local steps = math.ceil(CELL / tight)
		-- Three numbers for each place and a few for the trees.
		dice, block = Random.new(SEED + cell.X * 7919 + cell.Z * 104729), steps * steps * 3 + 16
		thrown = block
		local size = CELL / steps
		-- Kinds are dealt out in steps of the golden section, so that neighbours in a wall are seldom of one shape.
		local dealt = Lot(cell.X, cell.Z, 5)
		local planted = 0
		for place = 0, steps * steps - 1 do
			local luck = Roll()
			local x = left + (place % steps + 0.12 + 0.76 * Roll()) * size
			local z = back + (place // steps + 0.12 + 0.76 * Roll()) * size
			-- How far off the road, as if it ran straight past this square: good enough to choose a stand by.
			local offX, offZ = x - middleX, z - middleZ
			local aside = asideMiddle + offX * right.X + offZ * right.Z
			local along = alongMiddle + offX * right.Z - offZ * right.X
			local off = math.abs(aside)
			local mine = if close then RULES[Stands.At(along, aside)] else far
			local rule = mine[#mine]
			for _, candidate in mine do
				if off < candidate.Till then
					rule = candidate
					break
				end
			end
			-- Trees gather in groups and leave small gaps.
			local group = math.noise(x / 13, z / 13, 0.5)
			local bunched = LOOSELY * group
			local dense = mine == RULES.Wall or mine == RULES.Pines
			if dense then
				bunched = TIGHTLY * math.noise(x / BUNCH, z / BUNCH, 4.5)
			end
			if off < NEAREST - 2 or luck > (size / rule.Gap) ^ 2 * (1 + bunched) then
				continue
			end
			if dense then
				local clumpX, clumpZ = x // CLUMP, z // CLUMP
				local pull = DRAWN * Lot(clumpX, clumpZ, 1)
				local toX = (clumpX + 0.2 + 0.6 * Lot(clumpX, clumpZ, 2)) * CLUMP - x
				local toZ = (clumpZ + 0.2 + 0.6 * Lot(clumpX, clumpZ, 3)) * CLUMP - z
				x += toX * pull
				z += toZ * pull
			end
			if off < SEEN then
				along, aside = Path.Nearest(x, z)
				off = math.abs(aside)
			end
			local kind = "Deep1"
			local want = Roll()
			if dense then
				dealt = (dealt + 0.618034) % 1
				want = dealt
			end
			want *= rule.Mix[#rule.Mix][2] :: number
			for _, entry in rule.Mix do
				if want <= (entry[2] :: number) then
					kind = entry[1] :: string
					break
				end
			end
			if off > PLAIN and mine ~= RULES.Clearing or off > 130 then
				local pair = PairOf(x, z)
				kind = pair[if want * 3 < (rule.Mix[#rule.Mix][2] :: number) * 2 then 1 else 2]
			end
			local girth, turn, hue, dry = Roll(), Roll(), Roll(), Roll()
			local small = SMALL[kind]
			-- A crown that begins above a car's roof may reach over the ditch. One that is green to the ground keeps back.
			if off > Stands.Reach or small and off < (if kind == "Brush1" then Stands.Front(along, aside) elseif OPEN_BENDS and YOUNG[kind] then math.max(NEAREST, Stands.Front(along, aside)) else NEAREST) then
				continue
			end
			if off < SEEN and not small then
				local edge = Stands.Front(along, aside) + (if kind == "Edge1" then 4.4 else 0)
				if BROAD[kind] then
					edge += 1.6 * hue
				else
					edge += BEHIND * hue * hue + (if dense then INDENT * math.max(math.noise(along / BAY, aside // 100, 2.5), 0) else 0)
				end
				if off < edge then
					continue
				end
			end
			if off < WINDFALL and not small and not BROAD[kind] and math.noise(x / 30, z / 30, 7.5) < OPENING then
				continue
			end
			local y = if off < SEEN then Path.HeightBy(x, z, along, aside) - 0.06 else Ground(x, z, if close then CELL / 2 else CELL) - 0.3
			if off > COARSE then
				y -= 0.5
			end
			-- Trees of one group are of one age, so the tops of the wood go up and down with the groups.
			local scale = if small then 0.6 + 0.75 * girth else (if BROAD[kind] then 0.71 + 0.56 * girth else Aged(girth) * (1 + ROLL * math.noise(x / 37, z / 37, 11.5))) * (1 + 0.24 * group)
			local fallen = 0
			if off < ODD_TILL and not small and not BROAD[kind] and girth > AGES[1][1] and dense then
				-- Only in the middle of its stretch, so that two are never neighbours.
				local stretch = along // APART
				local key = stretch * 2 + (if aside < 0 then 1 else 0)
				local part = along // FALLEN_APART
				local other = -1 - part * 2 - (if aside < 0 then 1 else 0)
				if not taken[key] and math.abs(along % APART - APART / 2) < APART / 5 then
					taken[key] = true
					kind = ODDS[(stretch + (if aside < 0 then 2 else 0)) % #ODDS + 1]
				elseif not taken[other] and math.abs(along % FALLEN_APART - FALLEN_APART / 2) < FALLEN_APART / 4 then
					taken[other] = true
					fallen = if (part + (if aside < 0 then 1 else 0)) % 3 == 0 then 2 else 1
					kind, scale = FALLEN, (if fallen == 1 then 0.58 else 0.46) + 0.22 * hue
				end
			end
			-- Between bluish and yellowish, and between dull and fresh.
			local bright = 0.62 + 0.36 * dry
			if EVEN_LEAVES and (BROAD[kind] or kind == "Shoot1") then
				bright, hue = 0.62 + 0.18 * dry, 0.2 + 0.35 * hue
			end
			if small and rule.Under then
				bright *= 0.5
			end
			if not BROAD[kind] and kind ~= "Shoot1" and dense then
				local inward = math.clamp((off - Stands.Front(along, aside) - LIT) / DEEP, 0, 1)
				bright *= 1 - INSIDE * inward * inward * (3 - 2 * inward)
			end
			local red, green, blue = (0.82 + 0.34 * hue) * bright, bright, (1.08 - 0.34 * hue) * bright
			local tint = math.floor(math.min(red, 1) * 255)
				+ math.floor(math.min(green, 1) * 255) * 256
				+ math.floor(math.min(blue, 1) * 255) * 65536
				+ 4278190080
			-- The light side of a mesh looks at the open road, more or less. A log lies as it fell.
			local yaw = turn * 2 * math.pi
			if kind ~= "Log1" then
				yaw = roadward + (turn - 0.5) * (if BROAD[kind] then WAVER else 2 * math.pi)
			end
			local leanX, leanZ = 0, 0
			if not small then
				-- The far digits of numbers already drawn are as good as new ones.
				local way, much = turn * 613 % 1, girth * 877 % 1
				local half = LEAN / 2 * much * much
				if off > HUNG and much * HANGS < 1 then
					half = 0.06 + 0.07 * (much * HANGS)
				end
				leanX, leanZ = math.cos(way * 2 * math.pi) * half, math.sin(way * 2 * math.pi) * half
			end
			if fallen > 0 then
				-- Along the road one way or the other and a little into the wood, never over the asphalt.
				local way = if turn < 0.5 then 1 else -1
				local toX, toZ = -out.Z * way - 0.45 * out.X, out.X * way - 0.45 * out.Z
				local half = (if fallen == 1 then 0.14 + 0.17 * dry else 0.7) / math.sqrt(toX * toX + toZ * toZ)
				leanX, leanZ = toZ * half, -toX * half
				if fallen == 2 then
					plant("Stump1", Vector3.new(x, y, z), 0.75, yaw, tint, aside, 0, 0)
					y += 0.45
				end
			end
			plant(kind, Vector3.new(x, y, z), scale, yaw, tint, aside, leanX, leanZ)
			planted += 1
			if dense and not small then
				local inward = off - Stands.Front(along, aside)
				-- The far digits of `turn` once more.
				if inward > MURKY[1] and inward < MURKY[2] and turn * 331 % 1 < MURK then
					local way = turn * 6.283
					plant("Murk1", Vector3.new(x + 1.3 * math.cos(way), y, z + 1.3 * math.sin(way)), 0.8 + 0.5 * girth, way, 4294967295, aside, 0, 0)
					planted += 1
				end
			end
			if dense and not small and off < Stands.Front(along, aside) + TANGLED then
				local caught = math.noise(x / THICKET, z / THICKET, 21.5)
				if caught > CAUGHT then
					-- Behind its tree and to one side of it, so that none leans out over the ditch.
					local way = if turn < 0.5 then 1.4 else -1.4
					local toX, toZ = x - out.X * 1.7 - out.Z * way, z - out.Z * 1.7 + out.X * way
					plant(if hue < 0.5 then "Tangle1" else "Tangle2", Vector3.new(toX, y, toZ), 0.7 + 0.3 * girth + 0.6 * caught, turn * 40 % 6.283, 4294967295, aside, 0, 0)
					planted += 1
				end
			end
		end
		Pace.Spend(SQUARE_COST + steps * steps * PLACE_COST + planted * TREE_COST)
	end

	return {
		Apart = apart,
		Grow = function(slice, plant)
			for _, cell in lists[slice] do
				Grow(cell, plant)
			end
			lists[slice] = {}
		end,
	}
end

return Stands
