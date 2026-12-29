--!strict
--!optimize 2
-- Puts plants along both sides of the road, all at once as the demo loads, so nothing grows while one drives.
--
-- Places are worked out along the road: metres along it, and metres past the outer edge of the shoulder. Heights are
-- read from `Path` once on a grid, because hundreds of thousands of plants each asking for theirs takes too long.

local Ground = require(script.Parent.Parent.RallyTrack.Ground)
local Path = require(script.Parent.Parent.RallyTrack.Path)
local TreeStands = require(script.Parent.Parent.RallyTrees.Stands)
local Pace = require(script.Parent.Parent.RallyShared.Pace)
local Plants = require(script.Parent.Plants)
local Stands = require(script.Parent.Stands)

local Strew = {}

-- Each of these can be taken out by itself, and leaves all else where it was.
local BELT = true -- loose undergrowth among the first trunks
local LEAN = true -- ochre grass that leans to the road
local LIP = true -- stones and leaves on the outer edge of the asphalt
local FLOOR = true -- beds of moss and litter, ferns in groups and dead wood under the trees
local TONES = true -- light and dark patches over some 6 and 21 metres of land
local WASHES = true -- places where water took the grass off the edge of the gravel
local BALD = true -- gaps in the grass with earth and leaves in them
local BROKEN = true -- thickets of mixed shrubs with holes, and long grass at the foot of each bush
local DITCH = true -- wet runs of the ditch, bare but for rushes

local RIM = Path.HalfWidth + Path.Shoulder
Strew.Rim = RIM

-- Metres past the shoulder at which heights are read.
local ROWS = { -2.6, -1.6, -0.8, 0, 0.6, 1.2, 1.8, 2.4, 3.0, 3.8, 4.8, 6, 7.5, 9, 11, 13, 15.5, 18, 21, 24, 28, 33 }
-- Which row of them a place falls behind, by tenths of a metre from the first row. Every plant asks.
local ROW_AT: { number } = {}
for tenth = 0, math.ceil((ROWS[#ROWS] - ROWS[1]) * 10) + 40 do
	local past = ROWS[1] + tenth / 10
	local row = 1
	while row < #ROWS - 1 and ROWS[row + 1] <= past + 1e-6 do
		row += 1
	end
	ROW_AT[tenth + 1] = row
end
-- From this row on the ground is read at every other sample.
local COARSE_ROW = 5
-- Metres between two samples of the stands, which change slowly.
local STAND_STEP = 12

local count, spacing = Path.Count, Path.Spacing
local middleX, middleZ = table.create(count + 1, 0), table.create(count + 1, 0)
local rightX, rightZ = table.create(count + 1, 0), table.create(count + 1, 0)
local curves = table.create(count + 1, 0)
-- By side (1 left, 2 right), then row, then sample along the road.
local heights: { { { number } } } = { {}, {} }

local function ReadLand()
	Pace.Spend(1000)
	for index = 1, count + 1 do
		local along = (index - 1) * spacing
		local middle, right = Path.Point(along, 0), Path.Point(along, 1)
		local offX, offZ = right.X - middle.X, right.Z - middle.Z
		local length = math.sqrt(offX * offX + offZ * offZ)
		middleX[index], middleZ[index] = middle.X, middle.Z
		rightX[index], rightZ[index] = offX / length, offZ / length
		curves[index] = Path.Curve(along)
	end
	local height = Path.HeightBy
	for hand = 1, 2 do
		local side = hand * 2 - 3
		for row, past in ROWS do
			local out = side * (RIM + past)
			local line = table.create(count + 1, 0)
			local step = if row >= COARSE_ROW then 2 else 1
			Pace.Spend(9000 / step)
			for index = 1, count, step do
				line[index] = height(middleX[index] + rightX[index] * out, middleZ[index] + rightZ[index] * out, (index - 1) * spacing, out)
			end
			line[count + 1] = line[1]
			for index = 2, if step == 2 then count else 0, 2 do
				line[index] = (line[index - 1] + line[index + 1]) * 0.5
			end
			heights[hand][row] = line
		end
	end
end

-- The ground `past` metres from the shoulder's edge: place, and how it slopes to the outside and along the road.
local function GroundAt(along: number, hand: number, past: number): (number, number, number, number, number)
	local place = along % Path.Length / spacing
	local whole = math.floor(place)
	local share = place - whole
	local a, b = whole + 1, whole + 2
	local row = ROW_AT[math.clamp((past - ROWS[1]) * 10 // 1, 0, #ROW_AT - 1) + 1]
	local wide = ROWS[row + 1] - ROWS[row]
	local across = math.clamp((past - ROWS[row]) / wide, 0, 1)
	local near, far = heights[hand][row], heights[hand][row + 1]
	local low = near[a] + (near[b] - near[a]) * share
	local high = far[a] + (far[b] - far[a]) * share
	local out = (hand * 2 - 3) * (RIM + past)
	return middleX[a] + (middleX[b] - middleX[a]) * share + (rightX[a] + (rightX[b] - rightX[a]) * share) * out,
		low + (high - low) * across,
		middleZ[a] + (middleZ[b] - middleZ[a]) * share + (rightZ[a] + (rightZ[b] - rightZ[a]) * share) * out,
		(high - low) / wide,
		(near[b] - near[a]) / spacing
end
Strew.Ground = GroundAt

-- A round place that stays free of plants, because something stands there.
export type Clear = { Along: number, Hand: number, Past: number, Reach: number }
local CLEAR_CELL = 8
local clear: { { [number]: { Clear } } } = { {}, {} }

function Strew.Keep(list: { Clear })
	clear = { {}, {} }
	for _, one in list do
		for cell = math.floor((one.Along - one.Reach) / CLEAR_CELL), math.floor((one.Along + one.Reach) / CLEAR_CELL) do
			local held = clear[one.Hand][cell]
			if held then
				table.insert(held, one)
			else
				clear[one.Hand][cell] = { one }
			end
		end
	end
end

-- `bare` widens the place for plants that hide what stands behind them.
local function Taken(along: number, hand: number, past: number, bare: number): boolean
	local held = clear[hand][along // CLEAR_CELL]
	if held then
		for _, one in held do
			local reach = one.Reach + bare
			if (one.Along - along) ^ 2 + (one.Past - past) ^ 2 < reach * reach then
				return true
			end
		end
	end
	return false
end

-- Plants of one kind waiting to be handed to the field, 32 bytes each.
type Heap = { Bytes: buffer, Count: number }
type Heaps = { [string]: Heap }
-- By stretch of land, then by kind. A stretch is a field of its own, so that a car which changes a few plants changes a
-- small field and not all of the loop.
local STRETCH = 256
local heaps: { [number]: Heaps } = {}

local function StretchOf(x: number, z: number): number
	return x // STRETCH * 4096 + z // STRETCH
end
Strew.Stretch = StretchOf

-- Numbers from 0 to 1, drawn once and used in turn: every plant wants several, and a call to `Random` for each is slow.
local DICE = 16381
local dice: { number } = table.create(DICE, 0)
local thrown = 0
do
	local drawn = Random.new(7207):NextNumbers(DICE)
	for index = 1, DICE do
		dice[index] = buffer.readf32(drawn, index * 4 - 4)
	end
end
local function Roll(): number
	thrown = thrown % DICE + 1
	return dice[thrown]
end

-- For each place that a pass of `Strew.Grow` tries, with the microseconds it takes on average. Some thousand tries go to
-- `Pace` at a time, as a call for each would cost more than it tells.
local tried = 0
local function Tried(cost: number)
	tried += cost
	if tried > 1500 then
		Pace.Spend(tried)
		tried = 0
	end
end

-- How dark it is under and beside the bushes, by half metres along the road and from the shoulder: 0 open, 255 deep shade.
local DUSK_CELL = 0.5
local DUSK_WIDE = 32
local DUSK_LONG = math.ceil(Path.Length / DUSK_CELL)
local dusk = { buffer.create(DUSK_LONG * DUSK_WIDE), buffer.create(DUSK_LONG * DUSK_WIDE) }

-- A bush whose crown reaches `reach` metres from its middle darkens what grows at its foot.
local function Darken(along: number, hand: number, past: number, reach: number)
	local cells = dusk[hand]
	local far = reach * 1.3
	for row = math.max((past - far) // DUSK_CELL, 0), math.min((past + far) // DUSK_CELL, DUSK_WIDE - 1) do
		for column = (along - far) // DUSK_CELL, (along + far) // DUSK_CELL do
			local offX, offZ = (column + 0.5) * DUSK_CELL - along, (row + 0.5) * DUSK_CELL - past
			local deep = math.clamp((1.3 - math.sqrt(offX * offX + offZ * offZ) / reach) * 2, 0, 1) * 255 // 1
			local at = column % DUSK_LONG * DUSK_WIDE + row
			if deep > buffer.readu8(cells, at) then
				buffer.writeu8(cells, at, deep)
			end
		end
	end
end

-- Where the bottom of the ditch stands too wet for grass: runs of some metres.
local DITCH_AT = 1.8
local function Sodden(along: number, hand: number): number
	return math.clamp(6 * (math.noise(along / 10.7, hand * 33.1 + 0.5, 0.5) + 0.4 * math.noise(along / 2.9, hand * 15.7 + 0.5, 3.5) - 0.16), 0, 1)
end
local DROWNS: { [string]: boolean } = {}
for _, name in { "GrassLong1", "GrassLong2", "GrassLong3", "GrassStraw1", "GrassStraw2", "GrassFine1", "GrassFine2", "GrassFine3", "GrassLaid", "GrassTall1", "GrassTall2" } do
	DROWNS[name] = true
end

-- Adds a plant. `stand` 0 grows upright, 1 leans with the ground. `toRoad` turns its own X to the road, more or less;
-- `heading` turns it by that angle and no other.
local function Plant(
	kind: string,
	along: number,
	hand: number,
	past: number,
	scale: number,
	stand: number,
	tone: number,
	warm: number,
	toRoad: boolean?,
	heading: number?
)
	if DITCH and DROWNS[kind] and math.abs(past - DITCH_AT) < 0.42 * Sodden(along, hand) then
		return
	end
	local x, y, z, slope, climb = GroundAt(along, hand, past)
	if TONES and past > -0.6 then
		-- Of the land and not of the road, so nothing runs along it in stripes.
		local broad, near = math.noise(x / 21, 3.3, z / 21), math.noise(x / 6.3, 8.1, z / 6.3)
		tone *= math.clamp(0.88 + 0.42 * broad + 0.3 * near, 0.6, 1.08)
		warm = math.clamp(warm + 1.1 * math.noise(x / 14, 5.7, z / 14) + 0.4 * near, 0, 1.2)
	end
	local sample = math.floor(along % Path.Length / spacing) + 1
	local outX, outZ = rightX[sample] * (hand * 2 - 3), rightZ[sample] * (hand * 2 - 3)
	local aheadX, aheadZ = rightZ[sample], -rightX[sample]
	local leanX = -(outX * slope + aheadX * climb) * stand
	local leanZ = -(outZ * slope + aheadZ * climb) * stand
	-- Turned about its own axis first, then tipped from upright onto the ground's normal.
	local up = 1 / math.sqrt(leanX * leanX + leanZ * leanZ + 1)
	local normX, normZ = leanX * up, leanZ * up
	local size = 1 / math.sqrt(normX * normX + normZ * normZ + (1 + up) * (1 + up))
	local tipX, tipZ, tipW = normZ * size, -normX * size, (1 + up) * size
	local half = if heading then heading * 0.5 elseif toRoad then 0.5 * (math.atan2(outZ, -outX) + 1.7 * (Roll() - 0.5)) else Roll() * math.pi
	local sine, cosine = math.sin(half), math.cos(half)

	local stretch = StretchOf(x, z)
	local own = heaps[stretch]
	if not own then
		own = {}
		heaps[stretch] = own
	end
	local name = if past < Plants.Beside then Plants.Twin[kind] or kind else kind
	local heap = own[name]
	if not heap then
		heap = { Bytes = buffer.create(32 * 64), Count = 0 }
		own[name] = heap
	end
	local offset = heap.Count * 32
	local bytes = heap.Bytes
	if offset + 32 > buffer.len(bytes) then
		bytes = buffer.create(buffer.len(bytes) * 2)
		buffer.copy(bytes, 0, heap.Bytes)
		heap.Bytes = bytes
	end
	buffer.writef32(bytes, offset, x)
	buffer.writef32(bytes, offset + 4, y - 0.02 * scale - math.abs(slope) * 0.06)
	buffer.writef32(bytes, offset + 8, z)
	buffer.writef32(bytes, offset + 12, scale)
	buffer.writei16(bytes, offset + 16, (tipX * cosine - tipZ * sine) * 32767 // 1)
	buffer.writei16(bytes, offset + 18, tipW * sine * 32767 // 1)
	buffer.writei16(bytes, offset + 20, (tipX * sine + tipZ * cosine) * 32767 // 1)
	buffer.writei16(bytes, offset + 22, tipW * cosine * 32767 // 1)
	if past > 0 and past < DUSK_WIDE * DUSK_CELL and not Plants.Reach[kind] then
		local cell = along % Path.Length // DUSK_CELL % DUSK_LONG * DUSK_WIDE + past // DUSK_CELL
		tone *= 1 - 0.62 / 255 * buffer.readu8(dusk[hand], cell)
	end
	local light = tone * (0.72 + 0.28 * Roll()) * 255
	buffer.writeu8(bytes, offset + 24, math.min(light * (0.92 + warm * 0.16), 255) // 1)
	buffer.writeu8(bytes, offset + 25, math.min(light * 0.98, 255) // 1)
	buffer.writeu8(bytes, offset + 26, math.clamp(light * (1 - warm * 0.18), 0, 255) // 1)
	buffer.writeu8(bytes, offset + 27, 255)
	buffer.writeu16(bytes, offset + 28, 52000)
	buffer.writeu16(bytes, offset + 30, Roll() * 65535 // 1)
	heap.Count += 1
end

Strew.Plant = Plant

-- Every plant added since the last call, by stretch of land and species.
function Strew.Take(): { [number]: { [string]: buffer } }
	local taken = {}
	for stretch, own in heaps do
		local kinds = {}
		for kind, heap in own do
			local bytes = buffer.create(heap.Count * 32)
			buffer.copy(bytes, 0, heap.Bytes, 0, heap.Count * 32)
			kinds[kind] = bytes
		end
		taken[stretch] = kinds
	end
	table.clear(heaps)
	return taken
end

-- The herb that suits a place best: each has its own patches, and the stand says how strong they are.
local HERBS = { "Bracken", "Heather", "Bilberry", "Fern", "Moss", "Gorse", "Broom" }
local function Herb(x: number, z: number, past: number, spruce: number, birch: number, bracken: number, open: number): string?
	local best, most = nil :: string?, 0.34
	local deep = math.clamp(past / 9, 0, 1)
	for index, name in HERBS do
		local weight = if index == 1
			then bracken * 0.75 + birch * 0.42 + spruce * 0.1 + open * 0.12
			elseif index == 2 then open * 0.55 + bracken * 0.25 + spruce * 0.12
			elseif index == 3 then spruce * 0.5 * (0.5 + deep) + birch * 0.35
			elseif index == 4 then spruce * 0.3 + birch * 0.42
			elseif index == 5 then (spruce * 0.75 + birch * 0.2) * deep
			elseif index == 6 then bracken * 0.24 + open * 0.2
			else bracken * 0.14 + open * 0.12 + birch * 0.12
		local score = weight + 0.95 * math.noise(x / 7.5, index * 7.3, z / 7.5)
		-- The fine patches add a fifth at most, so they are asked only where that could matter.
		if score + 0.21 > most then
			score += 0.2 * math.noise(x / 1.9, index * 3.1, z / 1.9)
			if score > most then
				best, most = name, score
			end
		end
	end
	return best
end

-- How well grass grows by the road, 0 to 1: tall and pale at one end, short, wet and green at the other.
function Strew.Growth(place: number, hand: number, past: number): number
	return math.clamp(0.45 + 1.25 * math.noise(place / 8.1, hand * 11.7 + 0.5, past / 3.5) + 0.35 * math.noise(place / 2.1, hand * 4.3, past), 0, 1)
end

-- Where rain running off the road has taken the grass and left soil and stones, 0 to 1: a few metres at a time.
function Strew.Wash(place: number, hand: number): number
	if not WASHES then
		return 0
	end
	-- Out of this bend comes the sand that lies on the road there.
	local along = place % Path.Length
	if hand == 2 and along > 79 and along < 115 then
		return 0.95 * math.clamp(math.min(along - 79, 115 - along) / 6, 0, 1)
	end
	return math.clamp(3.4 * (math.noise(place / 9.7, hand * 41.1 + 0.5, 0.5) + 0.5 * math.noise(place / 2.6, hand * 29.3 + 0.5, 6.5) - 0.2), 0, 1)
end

-- Metres past the shoulder at which grass begins. It wanders over the gravel: here a lip of stones and mud a stride wide,
-- there a tongue of grass as far as the asphalt.
function Strew.Edge(place: number, hand: number): number
	local edge = -0.8 + 1.8 * math.noise(place / 6.7, hand * 14.3 + 0.5, 0.5) + 0.9 * math.noise(place / 1.9, hand * 9.1 + 0.5, 7.5)
	-- Strong grass goes furthest.
	edge -= 1.3 * (Strew.Growth(place, hand, -1) - 0.45)
	-- Past the gravel there is no stone to show, only the land's own bare skin.
	return math.min(edge, -0.05) + 1.25 * Strew.Wash(place, hand)
end

local Growth, Edge = Strew.Growth, Strew.Edge
-- As far as `Edge` ever gets. It costs six noises, so no place behind this asks for it.
local EDGE_MOST = 1.2

-- How bare a place is, above 0 where grass gives up: from a hand's breadth to some two strides wide.
local function Bald(place: number, hand: number, past: number): number
	-- Behind the first strides the grass in front hides them.
	if not BALD or past > 5.5 then
		return -1
	end
	return math.noise(place / 2.7, hand * 37.3 + 0.5, past / 1.3) + 0.45 * math.noise(place / 0.9, hand * 13.1 + 0.5, past / 0.6) - 0.27
end

-- Which way what passing cars throw lays the grass beside the road: along it, the way they drive.
local function Spray(place: number, hand: number): number
	local sample = math.floor(place % Path.Length / spacing) + 1
	local side = hand * 2 - 3
	return math.atan2(rightX[sample] * side, rightZ[sample] * side) - 0.35 * side + 0.8 * (Roll() - 0.5)
end

-- Which way the grass of a place lies flat, or nothing where it stands. Whole patches lie, each its own way.
local function Lodged(place: number, hand: number, past: number): number?
	local down = math.noise(place / 6.7, hand * 12.1 + 70.5, past / 3.1)
	if past < 1.9 and past > -0.3 and down < -0.04 then
		return Spray(place, hand)
	elseif past < 0.35 or down < 0.1 then
		return nil
	end
	return 9 * math.noise(place / 11, hand * 5.9 + 40.5, past / 6) + 0.9 * (Roll() - 0.5)
end

-- The short grass for a place: dark where it stays wet, straw where it died, each a stride or two wide.
local function Short(place: number, hand: number, past: number): string
	local wet = math.noise(place / 2.3, hand * 51.3 + 0.5, past / 1.1) + 0.5 * math.noise(place / 8.9, hand * 53.9 + 0.5, past / 3)
	local dead = math.noise(place / 3.7, hand * 57.7 + 0.5, past / 1.3)
	local pick = Roll()
	if wet > 0.17 and pick < 0.8 then
		return "GrassFine3"
	end
	return if pick < 0.4 + 1.2 * dead then "GrassFine2" else "GrassFine1"
end

-- How thick and how tall grass may be, 0 where it begins on the gravel to 1 a long step behind that. Without it the grass
-- faces the road as a wall.
local SETTLES = 1.1
local function Settled(past: number, edge: number): number
	return math.clamp((past - edge) / SETTLES, 0, 1)
end

-- The grass for a place, from how dry it is there and how well it grows.
local function Bunch(past: number, patch: number, dry: number, growth: number, near: number): string
	local pick = Roll()
	if past > 1.0 and past < 3.4 and pick < 0.045 + 0.09 * math.max(patch, 0) then
		return "Rush"
	elseif Roll() < dry then
		return if pick < 0.5 then "GrassStraw1" else "GrassStraw2"
	elseif growth < 0.95 * near then
		return "Short"
	end
	return if pick < 0.34 then "GrassLong1" elseif pick < 0.67 then "GrassLong2" else "GrassLong3"
end

-- Metres between two bunches of grass at the shoulder.
local SWARD = 0.56
local function Sward(hand: number, past: number, step: number)
	local jitter = step * 0.8
	for along = Roll() * step, Path.Length - step, step do
		Tried(1.75)
		local place = along + (Roll() - 0.5) * jitter
		local own = past + (Roll() - 0.5) * jitter
		local spruce, _, bracken, open = Strew.Stand(place, hand)
		-- Under dark trees grass gives up a few metres in.
		local dark = spruce * math.clamp((own - 2.5) / 3.5, 0, 1)
		if Roll() < dark * 0.85 then
			continue
		end
		-- Far enough in, grass is settled wherever the edge runs.
		local edge = if own > EDGE_MOST + SETTLES + 0.1 then EDGE_MOST else Edge(place, hand)
		if own < edge then
			continue
		end
		if Taken(place, hand, own, -0.25) then
			-- Short grass in front of a sign and round a stone: it hides the ground and nothing else.
			Plant(Short(place, hand, own), place, hand, own, 0.7 + 0.5 * Roll(), 0.8, 1, 0.5)
			continue
		end
		local settled = Settled(own, edge)
		if Roll() > 0.4 + 0.6 * settled then
			continue
		end
		if Bald(place, hand, own) > 0 then
			continue
		end
		local patch = math.noise(place / 9, hand * 9.7 + 0.5, own / 5)
		-- Salt and spray kill as much of it at the edge as drought does further in.
		local dry = (0.16 + 0.34 * open + 0.2 * bracken + 0.7 * patch + 0.9 * math.noise(place / 1.4, hand * 45.7 + 0.5, own / 0.9)) * math.clamp(0.7 + own * 0.1, 0.7, 1)
		-- The nearer the road, the more the growth of the place tells.
		local near = math.clamp(1.4 - own * 0.3, 0, 1)
		local growth = Growth(place, hand, own)
		dry *= 1 - near * (1 - growth) * 0.25
		local kind = Bunch(own, patch, dry, growth, near)
		local heading = if growth > 0.3 then Lodged(place, hand, own) else nil
		if heading then
			kind = "GrassLaid"
		else
			-- The wind has combed what stands, a few strides of it one way and the next another.
			heading = if own > 5.5 then 6.28 * Roll() else 6 * math.noise(place / 9.1, hand * 66.7 + 0.5, own / 5) + 1.2 * (Roll() - 0.5)
		end
		local tall = math.clamp(0.62 + own * 0.13, 0.62, 1) * (0.5 + 0.5 * step / SWARD) * (0.85 + 0.3 * Roll() + 0.35 * patch)
		tall *= 1 + near * (0.8 * growth - 0.5)
		-- Humps and hollows a few steps long, or the verge is one height as if mown.
		local hump = 0.75 * math.noise(place / 2.9, hand * 3.7 + 80.5, own / 1.9) + 0.75 * math.noise(place / 7.1, hand * 17.9 + 0.5, own / 5)
		tall *= math.clamp(0.9 + 1.5 * hump, 0.4, 1.75)
		if kind == "Short" then
			-- They stand as far apart as the large ones do.
			kind = Short(place, hand, own)
			tall = 0.9 + 0.75 * Roll() ^ 1.4
		end
		-- Bunch beside bunch is darker or lighter, or the edge is one ribbon.
		local tone = (1 - 0.3 * dark) * math.clamp(0.9 + 0.55 * math.noise(place / 1.3, hand * 61.1 + 0.5, own / 0.9), 0.62, 1)
		Plant(kind, place, hand, own, tall * (0.45 + 0.55 * settled), 0.7, tone, 0.5 + patch - 0.1 * near * (1 - growth), nil, heading)
	end
end

-- Tall pale grass in tussocks of uneven height, a few metres of it and then none, and dead flower stems, by themselves or
-- some together.
local function Tall(hand: number, past: number, step: number)
	for along = Roll() * step, Path.Length - step, step do
		Tried(1.1)
		local place = along + (Roll() - 0.5) * step * 0.9
		local own = past + (Roll() - 0.5) * 0.8
		if (own < EDGE_MOST + 0.3 and own < Edge(place, hand) + 0.3) or Taken(place, hand, own, 0.2) then
			continue
		end
		local spruce, _, bracken, open = Strew.Stand(place, hand)
		local dark = spruce * math.clamp((own - 3) / 3, 0, 1)
		local run = math.noise(place / 5.3, hand * 19.7 + 0.5, own / 6) + 0.35 * math.noise(place / 2.1, hand * 8.3 + 0.5, own / 1.6)
		run += 0.1 * (bracken + open) - 0.5 * dark
		if Roll() < 2.8 * (run + 0.02) then
			local size = (0.6 + 1.3 * math.clamp(run, 0, 0.5)) * (0.72 + 0.5 * Roll()) * math.clamp(0.75 + own * 0.12, 0.75, 1.1)
			Plant(if Roll() < 0.55 then "GrassTall1" else "GrassTall2", place, hand, own, size, 0.5, 1, 0.3 + 0.5 * Roll())
		end
		local stems = math.noise(place / 5.7, hand * 23.9 + 0.5, own / 4) - 0.4 * dark
		if Roll() < 0.025 + 1.5 * (stems - 0.16) then
			local weed = math.noise(place / 21, hand * 2.7 + 90.5, 0.5) + 0.5 * (Roll() - 0.5) > 0
			Plant(if weed then "Hogweed" else "Willowherb", place, hand, own, 0.7 + 0.6 * Roll(), 0.2, 1, Roll())
		end
	end
end

local function Fringe(hand: number, past: number, step: number, chance: number)
	for along = Roll() * step, Path.Length - step, step do
		Tried(0.9)
		local place = along + Roll() * step * 0.8
		local own = past + (Roll() - 0.5) * 0.4
		local patch = math.noise(place / 4.5, hand * 5.3 + 0.5, own / 2)
		-- Thin for some metres and thick for some, or it is a strip of lawn beside the road.
		local much = chance * (0.62 + 1.2 * math.noise(place / 11.9, hand * 31.3 + 0.5, own / 5)) + patch * 0.9
		local single = 0.1 + 0.25 * patch
		local roll = Roll()
		-- Most places get nothing wherever the edge runs.
		if roll >= math.max(much, single) or Bald(place, hand, own) > 0.06 then
			continue
		end
		local edge = Edge(place, hand)
		local settled = Settled(own, edge)
		much *= 0.3 + 0.7 * settled
		-- Single tufts took root in the gravel before it.
		if own < edge then
			much = if own > edge - 0.8 then single else 0
		end
		if roll < much then
			local size = (0.65 + 0.7 * Roll()) * (0.5 + 0.5 * settled)
			Plant(Short(place, hand, own), place, hand, own, size, 0.8, 0.78 + 0.22 * Roll(), 0.4 + 0.6 * patch, nil, Spray(place, hand) + 1.4 * patch)
		end
	end
end

-- Long pale grass in runs of a few metres. Rain has laid it over the gravel, and in places over the edge of the asphalt.
local function Overhang(hand: number, past: number, step: number)
	for along = Roll() * step, Path.Length - step, step do
		Tried(0.6)
		local place = along + Roll() * step * 0.9
		local own = past + (Roll() - 0.5) * 0.35
		local growth = Growth(place, hand, own)
		local roll, most = Roll(), 2 * (growth - 0.36)
		if roll >= most or Bald(place, hand, own) > 0 then
			continue
		end
		local edge = Edge(place, hand)
		if roll < most * (0.4 + 0.6 * Settled(own, edge)) and own > edge and not Taken(place, hand, own, -0.1) then
			Plant("GrassHang", place, hand, own, (0.7 + 0.5 * Roll()) * (0.7 + 0.6 * growth), 0.7, 0.95, 0.2 + 0.6 * Roll(), true)
		end
	end
end

-- Low brown bracken that comes out of the wood as far as the road, a few plants together.
local function Outliers(hand: number, past: number, step: number)
	for along = Roll() * step, Path.Length - step, step do
		Tried(0.75)
		local place = along + Roll() * step * 0.9
		local own = past + (Roll() - 0.5) * 0.6
		local clump = math.noise(place / 5.9, hand * 16.1 + 0.5, own / 4)
		if clump > 0.08 and (own > EDGE_MOST + 0.35 or own > Edge(place, hand) + 0.35) and not Taken(place, hand, own, 0.3) then
			-- Dead at the ends of a clump and in the whole of some.
			if clump < 0.22 or math.noise(place / 19, hand * 8.9 + 20.5, 0.5) > 0.08 then
				Plant(if Roll() < 0.5 then "BrackenDead1" else "BrackenDead2", place, hand, own, 0.7 + 0.5 * Roll() + clump, 0.6, 1, Roll())
				continue
			end
			Plant(if Roll() < 0.6 then "Bracken1" else "Bracken2", place, hand, own, 0.42 + 0.7 * (clump - 0.2) + 0.22 * Roll(), 0.5, 0.95, Roll())
		end
	end
end

local function Herbs(hand: number, past: number, step: number)
	for along = Roll() * step, Path.Length - step, step do
		Tried(1.75)
		local place = along + (Roll() - 0.5) * step * 0.9
		local own = past + (Roll() - 0.5) * step * 0.9
		local sample = math.floor(place % Path.Length / spacing) + 1
		-- Rows crowd together on the inside of a bend.
		local crowd = 1 - curves[sample] * (hand * 2 - 3) * (RIM + own)
		if Roll() > crowd or Taken(place, hand, own, 0) then
			continue
		end
		local spruce, birch, bracken, open = Strew.Stand(place, hand)
		local out = (hand * 2 - 3) * (RIM + own)
		local x, z = middleX[sample] + rightX[sample] * out, middleZ[sample] + rightZ[sample] * out
		local kind = Herb(x, z, own, spruce, birch, bracken, open)
		-- Short things at the shoulder, tall ones behind.
		local grown = math.clamp(0.5 + own * 0.12, 0.5, 1)
		-- Low plants far in are larger and fewer: they only have to hide the ground.
		local spread = 1 + math.clamp((own - 6) / 12, 0, 1) * 1.35
		if kind == "Bracken" then
			local turned = math.noise(x / 13, 77.7, z / 13) + 0.35 * (Roll() - 0.5)
			local variant = if turned > 0.12 then "Bracken1" elseif turned > -0.14 then "Bracken2" else "Bracken3"
			Plant(variant, place, hand, own, grown * (0.8 + 0.45 * Roll()), 0.4, 1, 0.5)
		elseif kind == "Broom" or kind == "Gorse" then
			if own > 2.2 and Roll() < 0.6 then
				Plant(kind, place, hand, own, grown * (0.75 + 0.6 * Roll()), 0.3, 1, 0.5)
			end
		elseif kind == "Moss" and FLOOR then
			-- It lies there in beds.
			continue
		elseif kind then
			Plant(kind, place, hand, own, (0.85 + 0.5 * Roll()) * grown * spread, 0.85, 1, 0.5)
		elseif own > 3.5 then
			-- What is left of the floor. Out of the grass every place gets something, or bare ground shows.
			local pick = Roll()
			if pick < 0.1 * spruce then
				Plant("Sticks", place, hand, own, 0.8 + 0.8 * Roll(), 1, 1, 0.5)
			end
			pick = Roll()
			if pick < 0.75 * spruce and FLOOR then
				continue
			elseif pick < 0.75 * spruce then
				Plant("Moss", place, hand, own, (1.1 + 0.6 * Roll()) * spread, 1, 0.9, 0.5)
			elseif pick < 0.8 * spruce + 0.3 * birch then
				Plant("Bilberry", place, hand, own, (0.9 + 0.5 * Roll()) * spread, 0.85, 0.95, 0.5)
			elseif pick < 0.8 * spruce + 0.55 * birch then
				Plant("Fern", place, hand, own, 0.9 + 0.5 * Roll(), 0.6, 1, 0.5)
			elseif pick < 0.8 * spruce + 0.6 * birch + 0.3 * open then
				Plant("Heather", place, hand, own, (0.9 + 0.5 * Roll()) * spread, 0.85, 1, 0.5)
			else
				Plant(if pick < 0.88 then "GrassLong2" else "GrassStraw1", place, hand, own, (0.8 + 0.4 * Roll()) * spread, 0.7, 0.9, 0.5)
			end
		end
	end
end

-- Metres past the shoulder at which crowns may begin. The line wanders, so they are no hedge, and it leaves room for a car
-- in the grass with the camera behind it.
local function Front(place: number, hand: number): number
	return 2.3 + 2.4 * math.clamp(0.4 + 1.3 * math.noise(place / 10.5, hand * 21.3 + 0.5, 0.5), 0, 1)
end

-- Grass that nothing mows or grazes, long and dead, round the side of a bush that the road sees. It hides where the bush meets the ground.
local function Skirt(place: number, hand: number, own: number, reach: number, count: number)
	if not BROKEN or own > 6 then
		return
	end
	for _ = 1, count do
		local off = (Roll() - 0.5) * 2.4
		local there = own - reach * (0.95 - 0.3 * off * off) + 0.3 * Roll()
		if there > 1 then
			local pick = Roll()
			Plant(if pick < 0.4 then "GrassStraw2" elseif pick < 0.7 then "GrassTall2" else "GrassLong1", place + off * reach * 0.8, hand, there, 0.6 + 0.6 * Roll(), 0.4, 0.95, 0.5 + 0.5 * Roll())
		end
	end
end

-- What stands in a gap of the bushes in the place of one of them: nothing, or thin stems that one sees through. The gaps run aslant
-- from the road, the way a driver looks, so the trunks behind show in them. Without them a mass of bushes is one long dark wall.
-- Dice are thrown as before, so nothing else moves. The rust of a rowan is too rare to lose.
local GAPS = true
local function Thinned(kind: string, place: number, hand: number, own: number): string?
	local gap = math.noise((place - 1.6 * own) / 4.7, hand * 23.9 + 0.5, 0.5) + 0.35 * math.noise(place / 1.7, hand * 3.7 + 80.5, own / 1.7)
	if not GAPS or gap < 0.02 or kind == "Rowan" then
		return kind
	end
	-- Few of them keep yellow leaves, and those stand alone.
	local stays = math.noise(place / 0.83, hand * 19.3 + 0.5, own / 0.83)
	return if stays > 0.36 then "Bare" elseif stays > 0.22 then "Sallow" else nil
end

local function Stand(kind: string, place: number, hand: number, own: number, size: number, stand: number, tone: number, warm: number)
	local grown = Thinned(kind, place, hand, own)
	if grown == nil then
		-- As many as `Plant` throws.
		for _ = 1, 3 do
			Roll()
		end
		return
	end
	-- As wide as the one it stands for.
	local scale = if grown == kind then size else size * Plants.Reach[kind] / Plants.Reach[grown]
	Plant(grown, place, hand, own, scale, stand, tone, warm)
	if grown == kind then
		Darken(place, hand, own, size * Plants.Reach[kind])
	end
end

-- Masses of gorse and broom behind the grass, low and high by turns, with gaps between them where one sees in.
local function Thicket(hand: number, past: number, step: number)
	for along = Roll() * step, Path.Length - step, step do
		Tried(1.1)
		local place = along + (Roll() - 0.5) * step * 0.9
		local own = past + (Roll() - 0.5) * 1.1
		local spruce, _, bracken, open = Strew.Stand(place, hand)
		local mass = math.noise(place / 17, hand * 12.9 + 0.5, own / 14) + 0.12 * bracken + 0.05 * open - 0.2 * spruce
		-- Holes of a few metres in the mass.
		mass += (if BROKEN then 0.6 else 0.3) * math.min(math.noise(place / 3.9, hand * 6.1 + 30.5, own / 3), 0)
		if mass < 0.07 or Taken(place, hand, own, 0.8) then
			continue
		end
		local kind = if math.noise(place / 11, hand * 4.1 + 60.5, own / 6) > 0.02 then "Broom" else "Gorse"
		local heart = math.clamp((mass - 0.07) * 5, 0, 1)
		local size = (0.62 + 0.45 * heart) * (0.62 + 0.85 * Roll() ^ 1.4) * (1 + 0.8 * math.noise(place / 5.3, hand * 2.3 + 10.5, own / 4))
		local other = Roll()
		if BROKEN and other < 0.34 then
			-- Never the same shrub twice in a row: a dead one, a young tree, or the other kind.
			kind = if other < 0.09 then "Bare" elseif other < 0.16 then "Rowan" elseif other < 0.22 then "Sallow" elseif kind == "Broom" then "Gorse" else "Broom"
			if other < 0.22 then
				size *= 0.62
			end
		end
		if own - 0.8 * size * Plants.Reach[kind] > Front(place, hand) - 0.5 then
			Skirt(place, hand, own, size * Plants.Reach[kind], 2)
			Stand(kind, place, hand, own, size, 0.2, 0.8 + 0.2 * Roll(), Roll())
		end
	end
end

local function Bushes(hand: number, past: number, step: number)
	for along = Roll() * step, Path.Length - step, step do
		Tried(1.8)
		local place = along + (Roll() - 0.5) * step * 0.9
		local own = past + (Roll() - 0.5) * 2.6
		local spruce, birch, bracken, open = Strew.Stand(place, hand)
		-- Clumps some ten metres long with gaps between them. Their middles are old and tall, their ends young.
		local clump = 1.5 * math.noise(place / 8.3, hand * 31.7, past / 11) + 0.8 * math.noise(place / 34, hand * 17.3, 0.5)
		local thick = math.clamp(0.5 + 2.6 * clump, 0, 1.9)
		local near = math.clamp((own - 1) / 2.6, 0, 1)
		-- Few before a wall of spruce, whose bare trunks are to be seen from the road.
		if Roll() > (spruce * 0.2 + birch * 0.95 + bracken * 0.62 + open * 0.27) * thick * (0.3 + 0.7 * near) or Taken(place, hand, own, 1.2) then
			continue
		end
		local pick = Roll() + 0.5 * math.noise(place / 14, hand * 3.3 + 40.5, 0.5)
		local kind = if pick < 0.36 then "Willow" elseif pick < 0.62 then "Alder" elseif pick < 0.86 then "Birch" else "Rowan"
		-- Bare ones stand here and there, more of them at the thin ends of a clump.
		if Roll() < 0.2 - 0.07 * thick then
			kind = "Bare"
		end
		local size = (0.5 + 0.5 * near) * (0.45 + 0.42 * thick) * (0.55 + 0.9 * Roll() ^ 1.5)
		if kind == "Birch" and Roll() < 0.3 then
			size *= 1.45
		end
		-- Leaves grow with the bush, and larger than a hand they are no birch's.
		size = math.min(size, 1.35)
		-- The crown keeps off the road, and a large one stands further back for it.
		own = math.max(own, Front(place, hand) + size * Plants.Reach[kind])
		if not Taken(place, hand, own, 1.2) then
			Skirt(place, hand, own, size * Plants.Reach[kind], 3)
			Stand(kind, place, hand, own, size, 0.1, 0.82 + 0.18 * Roll(), Roll())
		end
	end
end

-- The gravel between asphalt and grass: heaps of small stones, drifts of leaves and tufts that took root, bare between.
local function Gravel(hand: number, past: number, step: number)
	for along = Roll() * step, Path.Length - step, step do
		Tried(1.1)
		local place = along + Roll() * step * 0.8
		local own = past + (Roll() - 0.5) * 0.35
		local heap = math.noise(place / 2.7, hand * 7.7 + 0.5, own / 0.9)
		if Roll() < 0.3 + 1.7 * heap then
			Plant("Grit", place, hand, own, 0.7 + 0.7 * Roll(), 1, 1, 0.5)
		end
		local drift = math.noise(place / 4.1, hand * 5.1 + 20.5, own / 0.8)
		local _, birch, bracken = Strew.Stand(place, hand)
		if Roll() < (0.25 + 0.6 * birch + 0.25 * bracken) * (0.2 + 2.8 * drift + 1.8 * math.noise(place / 12.3, hand * 22.7 + 0.5, 0.5)) then
			Plant("Fallen", place, hand, own, 0.8 + 0.4 * Roll(), 1, 1, 0.5)
		end
		local rooted = math.noise(place / 3.3, hand * 2.9 + 40.5, own / 1.1)
		if own > -1.15 and rooted > 0.25 and Roll() < 0.4 then
			Plant(if Roll() < 0.4 then "GrassStraw2" else "GrassLong2", place, hand, own, 0.32 + 0.3 * Roll(), 0.8, 1, 0.6)
		end
	end
end

-- Ridges of leaves and grit that rain has left along the edge of the asphalt, and others at the foot of the grass.
local function Drifts(hand: number, step: number)
	for along = Roll() * step, Path.Length - step, step do
		Tried(1.5)
		local place = along + (Roll() - 0.5) * step * 0.6
		local sample = math.floor(place % Path.Length / spacing) + 1
		local ahead = math.atan2(rightX[sample], rightZ[sample])
		local _, birch, bracken = Strew.Stand(place, hand)
		local much = 0.12 + 0.35 * birch + 0.2 * bracken
		if math.noise(place / 9.3, hand * 27.1 + 0.5, 0.5) + 0.4 * math.noise(place / 2.3, hand * 6.7 + 0.5, 3.5) + much > 0.22 then
			Plant("Drift", place, hand, -1.45 + 0.22 * Roll(), 0.7 + 0.5 * Roll(), 1, 1, 0.4 + 0.4 * Roll(), nil, ahead + 0.16 * (Roll() - 0.5))
		end
		local foot = Edge(place, hand) - 0.05
		if foot > -1.15 and math.noise(place / 5.1, hand * 13.9 + 50.5, 0.5) + much > 0.16 then
			Plant("Drift", place, hand, foot, 0.65 + 0.5 * Roll(), 1, 0.85, 0.3 + 0.4 * Roll(), nil, ahead + 0.7 * (Roll() - 0.5))
		end
	end
end

-- Mats of wet leaves on the last hand's breadths of asphalt: many in one place, none for a long way after.
local function Washed(hand: number, step: number)
	for along = Roll() * step, Path.Length - step, step do
		Tried(0.7)
		local place = along + Roll() * step * 0.9
		local sample = math.floor(place % Path.Length / spacing) + 1
		local _, birch, bracken = Strew.Stand(place, hand)
		local much = math.noise(place / 13, hand * 18.7 + 0.5, 0.5) + 0.5 * math.noise(place / 2.7, hand * 3.9 + 0.5, 9.5) + 0.3 * birch + 0.15 * bracken
		if much > 0 then
			local heading = math.atan2(rightX[sample], rightZ[sample]) + 0.3 * (Roll() - 0.5)
			Plant("WetLeaves", place, hand, -1.38 - 0.5 * Roll() * math.clamp(much * 2, 0.3, 1), 0.6 + 0.6 * Roll(), 1, 1, Roll(), nil, heading)
		end
	end
end

-- Leaves blown in among the grass, thickest under birch and beside bracken. They hide the bare ground between low plants.
local function Litter(hand: number, past: number, step: number)
	for along = Roll() * step, Path.Length - step, step do
		Tried(1.2)
		local place = along + (Roll() - 0.5) * step
		local own = past + (Roll() - 0.5) * 0.9
		local _, birch, bracken = Strew.Stand(place, hand)
		if Roll() < 0.3 + 0.5 * birch + 0.3 * bracken and (own > EDGE_MOST or own > Edge(place, hand)) and not Taken(place, hand, own, 0) then
			Plant("Fallen", place, hand, own, 1 + 0.5 * Roll(), 1, 0.9, Roll())
		end
		-- Twigs under each tree that sheds them, a few steps of road at a time.
		if math.noise(place / 4.7, hand * 25.3 + 0.5, own / 5) > 0.27 and (own > EDGE_MOST or own > Edge(place, hand)) and Roll() < 0.45 then
			Plant("Sticks", place, hand, own, 0.5 + 0.6 * Roll(), 1, 1, 0.5)
		end
	end
end

-- What shows where the grass has given up: earth under rotten leaves, and what blew into the hole.
local function Holes(hand: number, past: number, step: number)
	for along = Roll() * step, Path.Length - step, step do
		Tried(0.8)
		local place = along + (Roll() - 0.5) * step
		local own = past + (Roll() - 0.5) * step
		local bald = Bald(place, hand, own)
		if bald < 0.03 or own < 0.45 or Taken(place, hand, own, 0.1) then
			continue
		end
		Plant(if Roll() < 0.6 then "LitterBed1" else "LitterBed2", place, hand, own, 0.34 + 1.05 * math.min(bald, 0.35) + 0.2 * Roll(), 1, 1.15 + 0.35 * Roll(), 0.4 + 0.3 * Roll())
		if Roll() < 0.6 then
			Plant(if Roll() < 0.7 then "Fallen" else "Sticks", place, hand, own, 0.6 + 0.4 * Roll(), 1, 0.95, Roll())
		end
	end
end

-- The floor under the trees: beds of moss, beds of wet litter and bare dark ground between them, each from a step to some
-- ten metres wide. Ferns stand in groups on it, and dead wood lies where a tree has shed it.
local function Floor(hand: number, past: number, step: number)
	for along = Roll() * step, Path.Length - step, step do
		Tried(1.55)
		local place = along + (Roll() - 0.5) * step * 1.1
		local own = past + (Roll() - 0.5) * step * 1.1
		local sample = math.floor(place % Path.Length / spacing) + 1
		if Roll() > 1 - curves[sample] * (hand * 2 - 3) * (RIM + own) or Taken(place, hand, own, 0.3) then
			continue
		end
		local spruce, birch, bracken = Strew.Stand(place, hand)
		local wood = (spruce + 0.75 * birch + 0.35 * bracken) * math.clamp((own - 1.2) / 2.6, 0, 1)
		local out = (hand * 2 - 3) * (RIM + own)
		local x, z = middleX[sample] + rightX[sample] * out, middleZ[sample] + rightZ[sample] * out
		local soft = math.noise(x / 7.3, 11.3, z / 7.3) + 0.45 * math.noise(x / 2.3, 17.9, z / 2.3)
		if Roll() < wood then
			if soft > 0.06 then
				-- Large in the heart of a patch, crumbs at its rim.
				local size = math.clamp(0.4 + 2.2 * (soft - 0.06), 0.4, 1.25) * (0.75 + 0.5 * Roll())
				Plant(if Roll() < 0.34 then "MossBed1" elseif Roll() < 0.5 then "MossBed2" else "MossBed3", place, hand, own, size, 1, 0.95, 0.5)
				-- Bilberry grows through it: seen flat over the grass, moss alone is bare ground.
				if Roll() < 0.3 then
					Plant("Bilberry", place + Roll() - 0.5, hand, own + Roll() - 0.5, 0.7 + 0.8 * Roll(), 0.85, 0.95, 0.4 + 0.4 * Roll())
				end
			elseif soft < -0.12 then
				Plant(if Roll() < 0.5 then "LitterBed1" else "LitterBed2", place, hand, own, 0.6 + 0.6 * Roll(), 1, 0.95, 0.5)
			elseif Roll() < 0.5 then
				Plant("Fallen", place, hand, own, 1 + 0.7 * Roll(), 1, 0.9, Roll())
			end
		end
		local ferny = math.noise(x / 5.7, 31.7, z / 5.7) + 0.3 * math.noise(x / 1.7, 37.1, z / 1.7)
		if ferny > 0.12 and Roll() < 0.85 * wood then
			for _ = 1, if ferny > 0.36 then 2 else 1 do
				Plant("Fern", place + 1.1 * (Roll() - 0.5), hand, own + 1.1 * (Roll() - 0.5), (0.75 + 1.3 * (ferny - 0.12)) * (0.75 + 0.5 * Roll()), 0.6, 0.95, 0.3 + 0.4 * Roll())
			end
		end
		local shed = math.noise(x / 9.1, 43.3, z / 9.1)
		-- Out of reach of a car that only has two wheels in the grass.
		if own > 4.2 and Roll() < (0.02 + 0.32 * math.max(shed, 0)) * wood then
			local pick = Roll()
			Plant(if pick < 0.5 then "Deadwood1" elseif pick < 0.82 then "Deadwood2" else "Deadwood3", place, hand, own, 0.75 + 0.5 * Roll(), 1, 0.9, 0.5)
		end
	end
end

-- Stones and leaves that the water left in a wash, and twigs that hung up in the grass below it.
local function Washout(hand: number, step: number)
	for along = Roll() * step, Path.Length - step, step do
		Tried(0.45)
		local place = along + Roll() * step * 0.9
		local wash = Strew.Wash(place, hand)
		if wash < 0.15 then
			continue
		end
		local own = -1.3 + (1.5 + 1.6 * wash) * Roll()
		local pick = Roll()
		if not Taken(place, hand, own, 0.1) then
			if pick < 0.7 * wash then
				Plant("Grit", place, hand, own, 0.65 + 0.9 * Roll() ^ 2, 1, 0.9, 0.6)
			elseif pick < 0.85 then
				Plant("Fallen", place, hand, own, 0.6 + 0.5 * Roll(), 1, 0.85, Roll())
			elseif own > 0 then
				Plant("Sticks", place, hand, own, 0.6 + 0.6 * Roll(), 1, 1, 0.5)
			end
		end
	end
end

-- Rushes on both banks of a wet run of the ditch, in bunches, with rotten leaves between them.
local function Wet(hand: number, step: number)
	for along = Roll() * step, Path.Length - step, step do
		Tried(0.45)
		local place = along + Roll() * step * 0.9
		local wet = Sodden(place, hand)
		if wet < 0.3 then
			continue
		end
		local bank = if Roll() < 0.5 then -1 else 1
		local own = DITCH_AT + bank * (0.1 + 0.6 * Roll())
		if math.noise(place / 3.3, hand * 7.9 + 0.5, bank * 4.5) > -0.12 and Roll() < 0.75 and not Taken(place, hand, own, 0.1) then
			Plant("Rush", place, hand, own, 0.45 + 0.6 * Roll(), 0.2, 0.95, 0.2 + 0.6 * Roll())
		elseif Roll() < 0.3 then
			Plant("Fallen", place, hand, DITCH_AT + 0.8 * (Roll() - 0.5), 0.7 + 0.5 * Roll(), 1, 0.7, Roll())
		end
	end
end

-- The stands read once along the road, as every plant asks.
local stands: { { { number } } } = { {}, {} }
function Strew.Stand(along: number, hand: number): (number, number, number, number)
	local list = stands[hand]
	local here = list[math.floor(along % Path.Length / STAND_STEP) + 1]
	return here[1], here[2], here[3], here[4]
end

-- Reads the land. `Ground` and `Stand` work after it.
function Strew.Prepare()
	ReadLand()
	for hand = 1, 2 do
		for along = 0, Path.Length, STAND_STEP do
			table.insert(stands[hand], { Stands.At(along, hand * 2 - 3) })
		end
	end
end

-- Every plant of the verge, by stretch of land and species.
-- In the open it stays off the road, for a driver must see over the inner side of a bend: metres high at most.
local function Highest(wood: number, past: number): number
	return if past > wood - 0.6 then 3.6 else 0.8
end

local TALLNESS: { [string]: number } = { Sallow = 2.1, Hazel = 2.4, Sapling = 3.4 }
-- Undergrowth in groups from one to five, a few steps to fifteen metres apart. A group has one old bush, or none, and small ones
-- round it, and its floor is bracken and what fell from the trees.
local function Undergrowth(hand: number)
	local along = 0
	while along < Path.Length - 12 do
		Tried(12)
		along += 2.6 + 12 * Roll() ^ 1.8
		-- Where the first trunks stand. The groups lie before, between and behind them.
		local wood = TreeStands.Front(along, hand * 2 - 3) - RIM
		local _, birch, bracken, open = Strew.Stand(along, hand)
		if Roll() < 0.6 * open then
			continue
		end
		local middle = wood + 0.4 + 5.5 * Roll() ^ 1.3
		-- Birch wood is light and lets more of it grow.
		local count = 1 + math.floor((3.3 + 1.7 * birch) * Roll() ^ 1.1 + 0.4)
		local wide = 0.9 + 0.55 * count
		local first = Roll()
		for number = 1, count do
			local place = along + (Roll() - 0.5) * 2.2 * wide
			local own = math.max(middle + (Roll() - 0.5) * 1.5 * wide, 1.8)
			local pick = if Roll() < 0.6 then first else Roll()
			local kind = if pick < 0.36 then "Sallow" elseif pick < 0.66 then "Hazel" else "Sapling"
			local tall = if number == 1 and Roll() < 0.7 then 1.9 + 1.7 * Roll() else 0.5 + 1.5 * Roll() ^ 1.4
			local size = math.clamp(math.min(tall, Highest(wood, own - 0.6)) / TALLNESS[kind], 0.25, 1.3)
			if not Taken(place, hand, own, 0.55 * size) then
				Plant(kind, place, hand, own, size, 0.15, 0.8 + 0.2 * Roll(), 0.2 + 0.7 * Roll())
			end
		end
		-- Dead wood and litter at its foot, and bracken on one side of it.
		local side = if Roll() < 0.5 then -1 else 1
		for _ = 1, 2 + count do
			local place, own = along + (Roll() - 0.5) * 3 * wide, middle + (Roll() - 0.5) * 2 * wide
			if own > 1.4 and not Taken(place, hand, own, 0.2) then
				Plant(if Roll() < 0.35 then "Sticks" else "Fallen", place, hand, own, 0.9 + 0.7 * Roll(), 1, 0.85, Roll())
			end
		end
		if Roll() < 0.35 + 0.4 * bracken then
			for _ = 1, 3 + math.floor(4 * Roll()) do
				local place, own = along + side * wide * (0.6 + 1.3 * Roll()), middle - 0.6 + (Roll() - 0.5) * 2.4
				if own > 1.2 and not Taken(place, hand, own, 0.3) then
					local kind = if Roll() < 0.45 then "BrackenDead1" elseif Roll() < 0.5 then "BrackenDead2" else "Bracken2"
					Plant(kind, place, hand, own, 0.6 + 0.55 * Roll(), 0.5, 0.9, Roll())
				end
			end
		end
	end
end

-- Where ochre grass leans to the road, 0 to 1: runs of some metres, and then none.
local function Lean(hand: number, past: number, step: number)
	for along = Roll() * step, Path.Length - step, step do
		Tried(0.8)
		local place = along + Roll() * step * 0.9
		local much = math.clamp(0.3 + 1.5 * math.noise(place / 12.7, hand * 23.3 + 0.5, 0.5) + 0.8 * math.noise(place / 3.1, hand * 11.9 + 0.5, 4.5), 0, 1)
		local own = past + (Roll() - 0.5) * 0.6
		-- Its tips end over the gravel, and none of it over the asphalt.
		if Roll() < 1.3 * much - 0.2 and own > math.max(Edge(place, hand) + 0.1, -0.35) and not Taken(place, hand, own, 0.05) then
			Plant(if Roll() < 0.5 then "GrassLean1" else "GrassLean2", place, hand, own, (0.6 + 0.45 * much) * (0.7 + 0.5 * Roll()), 0.6, 0.95, 0.3 + 0.6 * Roll(), true)
		end
	end
end

-- What lies loose on the edge of the asphalt, wherever that has crumbled to. Nothing grows there.
local function Loose(hand: number, step: number)
	for along = Roll() * step, Path.Length - step, step do
		Tried(0.6)
		local place = along + Roll() * step * 0.9
		local loose = math.noise(place / 7.9, hand * 9.7 + 0.5, 12.5) + 0.5 * math.noise(place / 1.8, hand * 26.3 + 0.5, 2.5)
		if loose > -0.05 and Roll() < 0.4 + loose then
			local sample = math.floor(place % Path.Length / spacing) + 1
			local tar = Ground.TarEdge(place, hand * 2 - 3) - RIM
			local heading = math.atan2(rightX[sample], rightZ[sample]) + 0.5 * (Roll() - 0.5)
			Plant("Crumbs", place, hand, tar + 0.05 - 0.5 * Roll() ^ 1.6, 0.55 + 0.6 * Roll(), 1, 1, 0.5, nil, heading)
		end
	end
end

-- Where in the dice each pass begins, by hand. With places of their own the grass can change and no bush or stone moves.
local BUSH_DICE = { 1648, 12820 }
local HERB_DICE = { 14259, 10768 }
local FLOOR_DICE = { 1932, 7848 }
local AFTER_DICE = 11767

function Strew.Grow(): { [number]: { [string]: buffer } }
	for hand = 1, 2 do
		thrown = BUSH_DICE[hand]
		-- Bushes first: all that grows at their feet is darker for them.
		for _, away in { 3.1, 4.4, 5.8, 7.3 } do
			Thicket(hand, away, 1.25)
		end
		for _, away in { 2.7, 4.6, 7.2, 10.4, 14, 18.5 } do
			Bushes(hand, away, 2.6)
		end
		Fringe(hand, -1.3, 0.45, 0.1)
		Fringe(hand, -0.95, 0.42, 0.3)
		Fringe(hand, -0.55, 0.42, 0.6)
		Fringe(hand, -0.15, 0.4, 0.85)
		Fringe(hand, 0.3, 0.38, 1)
		Fringe(hand, 0.85, 0.4, 0.85)
		Fringe(hand, 1.5, 0.5, 0.65)
		for _, away in { -1.3, -0.95, -0.55, -0.1, 0.4 } do
			Overhang(hand, away, 0.45)
		end
		thrown = HERB_DICE[hand]
		for _, away in { 0.4, 1.1, 1.8, 2.7 } do
			Outliers(hand, away, 0.7)
		end
		local past = 0.45
		while past < 8.8 do
			-- Rows behind hide in part behind those in front, so they are fewer and their bunches larger.
			local step = SWARD * (1 + 0.065 * math.max(past - 2.5, 0))
			Sward(hand, past, step)
			past += step * 0.93
		end
		past = 1.6
		thrown = FLOOR_DICE[hand]
		local step = 1.0
		while past < 30 do
			Herbs(hand, past, step)
			past += step * 0.95
			step = 1.0 + math.clamp((past - 7) / 20, 0, 1) * 0.95
		end
		for _, away in { 0.5, 1.2, 1.9, 2.7, 3.6, 4.7 } do
			Tall(hand, away, 0.75)
		end
		Drifts(hand, 1.25)
		Washed(hand, 0.8)
		for _, away in { 0.8, 2, 3.3 } do
			Litter(hand, away, 1)
		end
		for _, away in { -1.2, -0.8, -0.35, 0.1 } do
			Gravel(hand, away, 0.9)
		end
	end
	thrown = AFTER_DICE
	-- After all else, so that this moves nothing of it.
	for hand = 1, 2 do
		if BELT then
			Undergrowth(hand)
		end
		if LEAN then
			for _, away in { -0.1, 0.4, 0.95, 1.6 } do
				Lean(hand, away, 0.7)
			end
		end
		if LIP then
			Loose(hand, 0.6)
		end
		if FLOOR then
			local past, step = 2.2, 1.35
			while past < 27 do
				Floor(hand, past, step)
				past += step
				step = 1.35 + 0.03 * past
			end
		end
		if WASHES then
			Washout(hand, 0.35)
		end
		if BALD then
			for _, away in { 0.8, 1.7, 2.7, 3.9 } do
				Holes(hand, away, 1.05)
			end
		end
		if DITCH then
			Wet(hand, 0.5)
		end
	end
	Pace.Spend(12000)
	return Strew.Take()
end

return Strew
