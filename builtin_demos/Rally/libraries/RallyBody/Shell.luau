--!strict
-- The sheet metal: every panel of the KESTREL R4 cut from the surfaces in `Shape`, with gaps between them that have
-- depth. Built for the right side and mirrored.

local Mesher = require(script.Parent.Mesher)
local Shape = require(script.Parent.Shape)

type Mesher = Mesher.Mesher
type Finish = Mesher.Finish
export type Parts = { [string]: Mesher }

local Shell = {}

local create, normalize, cross, dot = vector.create, vector.normalize, vector.cross, vector.dot
local PI = math.pi

Shell.Paint = { Colour = Color3.new(0.69, 0.68, 0.665), Kind = 1, Roughness = 0.13, Mud = 1 } :: Finish
Shell.Black = { Colour = Color3.new(0.018, 0.018, 0.019), Roughness = 0.55, Mud = 1 } :: Finish -- moulded plastic
Shell.Rubber = { Colour = Color3.new(0.011, 0.011, 0.012), Roughness = 0.75, Mud = 0.4 } :: Finish
-- Rubber drawn out so thin that from behind the car a pixel covers more than its width.
Shell.Seal = { Colour = Color3.new(0.011, 0.011, 0.012), Kind = 4, Roughness = 0.75, Mud = 0.4 } :: Finish
Shell.Dark = { Colour = Color3.new(0.006, 0.006, 0.006), Roughness = 0.95, Mud = 0, Occlusion = 0.05 } :: Finish -- what a gap shows
Shell.Steel = { Colour = Color3.new(0.5, 0.5, 0.49), Roughness = 0.35, Metalness = 1, Mud = 0.5 } :: Finish
-- For places that lie in the wet but must not shine: dull enough that no ray is sent for what they mirror.
Shell.Dull = { Colour = Color3.new(0.012, 0.012, 0.013), Roughness = 0.8, Mud = 0 } :: Finish
Shell.Under = { Colour = Color3.new(0.03, 0.028, 0.026), Roughness = 0.85, Mud = 2, Occlusion = 0.35 } :: Finish

-- What shows of the shell from inside where the cabin's own lining leaves it open.
local LINING: Finish = { Colour = Color3.new(0.016, 0.016, 0.017), Roughness = 0.9, Mud = 0, Occlusion = 0.5 }
Shell.TailBow = 0.1 -- how far the tail's middle stands behind its corners
-- Where the tail's upright face stands at `x`.
function Shell.TailFace(x: number): number
	return 1.915 + Shell.TailBow * (1 - (x / 0.68) ^ 2)
end
-- How far the pale panel between the lamps stands out at a height.
function Shell.PanelBow(y: number): number
	return 0.007 * math.max(0, 1 - ((y - 0.7975) / 0.07) ^ 2)
end

local PAINT, BLACK, RUBBER, DARK = Shell.Paint, Shell.Black, Shell.Rubber, Shell.Dark
local GAP = 0.0045 -- half a shut line
-- Where the tailgate's top begins, in the tub's second number, and where its lip curls down.
Shell.DeckSide, Shell.DeckEnd = 2.1, 1.855

local function Steps(count: number): { number }
	local list = {}
	for index = 0, count do
		list[index + 1] = index / count
	end
	return list
end

-- The same line of points with `count` even steps.
local function Resample(points: { vector }, count: number): { vector }
	local walked = { 0 }
	for index = 2, #points do
		walked[index] = walked[index - 1] + vector.magnitude(points[index] - points[index - 1])
	end
	local out, at = {}, 1
	for step = 0, count do
		local want = walked[#points] * step / count
		while at < #points - 1 and walked[at + 1] < want do
			at += 1
		end
		local share = (want - walked[at]) / math.max(1e-9, walked[at + 1] - walked[at])
		out[step + 1] = points[at] + (points[at + 1] - points[at]) * share
	end
	return out
end

local ARCH_STEPS, ARCH_CORNER = 56, 15
local CUT = 0.4 -- height at which the wing ends behind the rear wheel

-- The line of an arch in { z, y } from the ground in front, over the wheel and down behind. `square` 2 is a round.
-- With `under` it stays that far below the tub's shoulder, so that a blister bows down with the wing towards the nose.
-- Behind the rear wheel it ends higher: from behind, the tyre has to show down to the road.
local function Arch(centre: number, wide: number, high: number, square: number, bottom: number, count: number, under: number?): { vector }
	local points = { create(centre - wide, bottom, 0) }
	for step = 0, 96 do
		local angle = PI - step / 96 * PI
		local c, s = math.cos(angle), math.sin(angle)
		local x = math.sign(c) * math.abs(c) ^ (2 / square) * wide
		local y = Shape.ArchHeight + math.max(s, 0) ^ (2 / square) * high
		if under then
			y = Shape.SoftLeast(y, Shape.TubTop(math.clamp(centre + x, -1.88, 1.93)) - under, 0.05)
		end
		if centre > 0 and x > 0 and y < CUT then
			-- Down to the cut and no further.
			local last = points[#points]
			table.insert(points, last + (create(centre + x, y, 0) - last) * ((last.y - CUT) / (last.y - y)))
			return Resample(points, count)
		end
		table.insert(points, create(centre + x, y, 0))
	end
	table.insert(points, create(centre + wide, bottom, 0))
	return Resample(points, count)
end

-- A frame between two outlines of the same counts, on a surface with two numbers.
local function Frame(
	into: Mesher,
	surface: (a: number, b: number) -> vector,
	outer: { vector },
	inner: { vector },
	rows: { number },
	finish: Finish,
	edges: { Mesher.Edge }?,
	middle: vector?
)
	Mesher.Panel(into, surface, function(column, row)
		local index = math.round(column * (#outer - 1)) + 1
		local at = outer[index] + (inner[index] - outer[index]) * row
		return at.x, at.y
	end, #outer - 1, rows, finish, edges, middle)
end

local function TubAt(z: number, y: number): vector
	return Shape.Tub(z, Shape.TubUp(z, y))
end

-- A piece of the tub's side between two lines of z. `rows` are heights up to the shoulder; above 10 they are 10 more
-- than the tub's own second number.
local function TubPanel(
	into: Mesher,
	from: (y: number) -> number,
	to: (y: number) -> number,
	columns: number,
	rows: { number },
	finish: Finish,
	edges: { Mesher.Edge }?
)
	Mesher.Panel(into, Shape.Tub, function(column, row)
		local y = if row > 10 then 0.9 else row
		local z = from(y) + (to(y) - from(y)) * column
		return z, if row > 10 then row - 10 else Shape.TubUp(z, row)
	end, columns, rows, finish, edges)
end

-- A wheel's blister: out of the panel in a hollow, over a hard fold, flat, and in under the lip.
local function Blister(into: Mesher, trim: Mesher, centre: number, high: number, skin: { vector })
	local bottom = 0.232
	local fold = Arch(centre, 0.422, high - 0.022, 2.4, bottom, ARCH_STEPS, 0.036)
	local lip = Arch(centre, Shape.ArchRadius, Shape.ArchRadius, 2, bottom, ARCH_STEPS)
	local root = Arch(centre, 0.508, high + 0.02, 2.7, bottom, ARCH_STEPS, 0.02)
	local out = Shape.ArchWidth
	local lines: { { vector } } = {}
	for index = 1, ARCH_STEPS + 1 do
		local a = TubAt(skin[index].x, skin[index].y)
		local b = TubAt(root[index].x, root[index].y)
		local f = create(out - 0.004, fold[index].y, fold[index].x)
		-- The flat leans out a little to the lip, as pressed metal does.
		local l = create(out + 0.002, lip[index].y, lip[index].x)
		local line = {}
		local slope = b + (f - b) * 0.34
		for step = 0, 5 do
			local t = step / 5
			table.insert(line, a * ((1 - t) * (1 - t)) + b * (2 * t * (1 - t)) + slope * (t * t))
		end
		local before, after = b + (f - b) * 0.8, f + (l - f) * 0.4
		table.insert(line, b + (f - b) * 0.6)
		for step = 0, 5 do
			local t = step / 5
			table.insert(line, before * ((1 - t) * (1 - t)) + f * (2 * t * (1 - t)) + after * (t * t))
		end
		table.insert(line, f + (l - f) * 0.65 + create(0.0025, 0, 0))
		table.insert(line, f + (l - f) * 0.9)
		table.insert(line, l + create(-0.0015, 0, 0))
		local inward = normalize(create(0, lip[index].y - 0.33, lip[index].x - centre))
		table.insert(line, l + create(-0.005, 0, 0) - inward * 0.003)
		table.insert(line, l + create(-0.014, 0, 0) - inward * 0.003)
		table.insert(line, l + create(-0.028, 0, 0) - inward * 0.001)
		table.insert(line, l + create(-0.03, 0, 0) + inward * 0.002)
		table.insert(line, l + create(-0.03, 0, 0) + inward * 0.011)
		lines[index] = line
	end
	local rows = #lines[1]
	Mesher.Grid(
		into,
		rows,
		ARCH_STEPS + 1,
		function(row, column)
			return lines[math.round(column * ARCH_STEPS) + 1][math.round(row * (rows - 1)) + 1]
		end,
		PAINT,
		function(at)
			return create(1, (at.y - 0.4) * 0.6, (at.z - centre) * 0.6)
		end
	)
	-- The well behind it.
	local well = Arch(centre, 0.392, 0.392, 2, 0.2, 48, 0.05)
	Mesher.Grid(
		trim,
		5,
		29,
		function(row, column)
			local at = well[math.round(column * 48) + 1]
			return create(0.871 - row * 0.406, at.y, at.x)
		end,
		Shell.Under,
		function(at)
			return create(0, 0.33 - at.y, centre - at.z)
		end
	)
	Mesher.Grid(trim, 6, 49, function(row, column)
		local at = well[math.round(column * 48) + 1]
		return create(0.465, 0.2 + (at.y - 0.2) * row, centre + (at.x - centre) * row)
	end, Shell.Under, create(1, 0, 0))
	-- The other faces of both, for who looks in through the windows.
	Mesher.Grid(
		trim,
		2,
		25,
		function(row, column)
			local at = well[math.round(column * 48) + 1]
			return create(0.8 - row * 0.34, at.y + 0.004, at.x)
		end,
		DARK,
		function(at)
			return create(0, at.y - 0.33, at.z - centre)
		end
	)
	Mesher.Grid(trim, 3, 25, function(row, column)
		local at = well[math.round(column * 48) + 1]
		return create(0.46, 0.2 + (at.y - 0.196) * row, centre + (at.x - centre) * row)
	end, DARK, create(-1, 0, 0))
end

local WING = ARCH_STEPS - 2 * ARCH_CORNER
local WRAP = 6 -- of the columns along a wing, those that go round the car's corner

-- The columns along the top of a wing, the same for the panel below the shoulder's start and the one above it.
local function WingColumn(front: number, rear: number, index: number): number
	local last = WING
	if front < Shape.NoseStation then
		return if index <= WRAP
			then front + (Shape.NoseStation - front) * index / WRAP
			else Shape.NoseStation + (rear - Shape.NoseStation) * (index - WRAP) / (last - WRAP)
	end
	return if index >= last - WRAP
		then rear + (Shape.TailStation - rear) * (last - index) / WRAP
		else front + (Shape.TailStation - front) * index / (last - WRAP)
end

-- The panel round a wheel: what lies between the blister's root and a box { front z, rear z, bottom, top }.
local function AroundWheel(into: Mesher, front: number, rear: number, skin: { vector }, edges: { Mesher.Edge })
	local outer = {}
	local bottom = 0.232
	for index = 0, ARCH_STEPS do
		if index < ARCH_CORNER then
			outer[index + 1] = create(front, bottom + (1 - bottom) * index / ARCH_CORNER, 0)
		elseif index <= ARCH_STEPS - ARCH_CORNER then
			outer[index + 1] = create(WingColumn(front, rear, index - ARCH_CORNER), 1, 0)
		else
			local low = if rear > Shape.TailStation then CUT else bottom
			outer[index + 1] = create(rear, low + (1 - low) * (ARCH_STEPS - index) / ARCH_CORNER, 0)
		end
	end
	Mesher.Panel(into, Shape.Tub, function(column, row)
		local index = math.round(column * ARCH_STEPS) + 1
		local a, b = outer[index], skin[index]
		-- Heights of the box are shares of the side, so that its top is the shoulder's start.
		local up = Shape.TubUp(a.x, bottom) + (1 - Shape.TubUp(a.x, bottom)) * (a.y - bottom) / (1 - bottom)
		local z = a.x + (b.x - a.x) * row
		return z, up + (Shape.TubUp(b.x, b.y) - up) * row
	end, ARCH_STEPS, Steps(9), PAINT, edges)
end

local BONNET_REAR = -0.955
local DOOR_FRONT, DOOR_REAR = -0.7, 0.525
local TOP_ROWS = { 11, 11.2, 11.4, 11.6, 11.8, 12 }

-- The bonnet's side line on the tub's top, as the tub's second number.
local function BonnetSide(z: number): number
	return 2.13 + 0.05 * Shape.Smooth(-1.85, -1, z)
end

local function LowerBody(paint: Mesher, trim: Mesher)
	local front = Arch(Shape.Front, 0.535, 0.424, 3, 0.232, ARCH_STEPS, 0.008)
	local rear = Arch(Shape.Rear, 0.535, 0.47, 3, 0.232, ARCH_STEPS, 0.008)
	Blister(paint, trim, Shape.Front, 0.392, front)
	Blister(paint, trim, Shape.Rear, 0.418, rear)

	-- Front wing.
	AroundWheel(paint, Shape.NoseEnd, DOOR_FRONT - GAP, front, { { Side = "Start" }, { Side = "End" } })
	Mesher.Panel(paint, Shape.Tub, function(column, row)
		local z = WingColumn(Shape.NoseEnd, DOOR_FRONT - GAP, math.round(column * WING))
		-- Behind the bonnet the wing runs in under the windscreen's end.
		local stop = BonnetSide(z) - 0.12 * Shape.Smooth(BONNET_REAR, -0.8, z)
		return z, 1 + (stop - 0.006 - 1) * row
	end, WING, { 0, 0.18, 0.36, 0.54, 0.72, 0.87, 1 }, PAINT, { { Side = "Last" }, { Side = "Start" }, { Side = "End" } })

	-- Door, with its rows at the fold.
	local side = { 0.302, 0.36, 0.42, 0.48, 0.54, 0.6, 0.64, 0.67, 0.7, 0.73, 0.76, 0.8, 0.84 }
	local function DoorFront(y: number): number
		return DOOR_FRONT + GAP
	end
	local function DoorRear(y: number): number
		return DOOR_REAR - GAP
	end
	TubPanel(paint, DoorFront, DoorRear, 24, side, PAINT, { { Side = "First" }, { Side = "Start" }, { Side = "End" } })
	Mesher.Panel(paint, Shape.Tub, function(column, row)
		local z = DoorFront(0.9) + (DoorRear(0.9) - DoorFront(0.9)) * column
		return z, if row <= 1 then Shape.TubUp(z, 0.84) + (1 - Shape.TubUp(z, 0.84)) * row else row
	end, 24, { 0, 0.5, 1, 1.2, 1.4, 1.6, 1.8, 2, 2.1 }, PAINT, { { Side = "Start" }, { Side = "End" } })

	-- Rear quarter.
	local deckEdge = Shape.Tub(Shell.DeckEnd, Shell.DeckSide).x
	AroundWheel(paint, DOOR_REAR + GAP, Shape.TailEnd, rear, { { Side = "Start" }, { Side = "End" } })
	Mesher.Panel(paint, Shape.Tub, function(column, row)
		local z = WingColumn(DOOR_REAR + GAP, Shape.TailEnd, math.round(column * WING))
		-- Round the corner it still ends where the tailgate begins.
		local stop = if z > Shell.DeckEnd then Shape.TubAcross(z, deckEdge) else Shell.DeckSide
		return z, 1 + (stop - 1) * row
	end, WING, { 0, 0.18, 0.36, 0.54, 0.72, 0.87, 1 }, PAINT, { { Side = "Start" }, { Side = "End" }, { Side = "Last" } })
	-- The deck behind the rear window, which belongs to the tailgate.
	Mesher.Panel(paint, Shape.Tub, function(column, row)
		return row, Shell.DeckSide + 0.006 + (3 - Shell.DeckSide - 0.006) * column
	end, 14, { 1.7, 1.75, 1.8, Shell.DeckEnd }, PAINT, { { Side = "Start" } })

	-- Sill under the door, and the skirt that joins the blisters.
	TubPanel(paint, function()
		return -0.745
	end, function()
		return 0.745
	end, 12, { 0.216, 0.25, 0.298 }, PAINT, { { Side = "Last" } })
	local skirt = { { 0, 0.306 }, { 0.022, 0.302 }, { 0.034, 0.292 }, { 0.04, 0.272 }, { 0.036, 0.222 }, { 0.028, 0.21 }, { -0.03, 0.206 } }
	Mesher.Grid(trim, #skirt, 17, function(row, column)
		local point = skirt[math.round(row * (#skirt - 1)) + 1]
		local z = -0.79 + 1.58 * column
		return create(Shape.TubSide(z, math.max(point[2], 0.24)) + point[1], point[2], z)
	end, BLACK, create(1, 0.2, 0))

	-- Bonnet.
	Mesher.Panel(
		paint,
		Shape.Tub,
		function(column, row)
			local z = Shape.NoseEnd + (BONNET_REAR - Shape.NoseEnd) * row
			local from = BonnetSide(z) + 0.006
			return z, from + (3 - from) * column
		end,
		22,
		{ 0, 0.03, 0.06, 0.1, 0.16, 0.24, 0.32, 0.4, 0.48, 0.56, 0.64, 0.72, 0.8, 0.88, 0.95, 1 },
		PAINT,
		{
			{ Side = "First", Depth = 0.03 },
			{ Side = "Last" },
			{ Side = "Start" },
		}
	)
	-- Scuttle: a black tray below the glass, with its intake slots.
	Mesher.Grid(trim, 7, 15, function(row, column)
		local x = (0.625 + 0.11 * row * row) * column
		local screen = Shape.Windscreen(math.min(x / 0.7, 1), 0)
		local front = Shape.Tub(BONNET_REAR, 3 - (3 - BonnetSide(BONNET_REAR)) * column)
		local z = front.z - 0.02 + (screen.z + 0.03 - front.z + 0.02) * row
		local dip = 0.012 + 0.012 * math.sin(PI * math.min(1, row * 1.3))
		return create(x, front.y - dip + (screen.y - 0.004 - front.y + dip) * row * row, z)
	end, Shell.Dull, create(0, 1, 0))
	for index = 0, 9 do
		local x = 0.07 + index * 0.058
		local front = Shape.Tub(BONNET_REAR, 3 - (3 - 2.18) * x / 0.7)
		Mesher.Box(
			trim,
			create(x, front.y - 0.017, front.z + 0.045),
			create(0, 0, 1),
			create(-1, 0, 0),
			create(0.045, 0.022, 0.006),
			0.001,
			DARK
		)
	end

	-- What the gaps look into: the tub again, smaller and black.
	for _, piece in { { Shape.NoseEnd, BONNET_REAR, 3 }, { BONNET_REAR, 0.75, 2.05 }, { 0.75, Shape.TailEnd, 2.9 } } do
		Mesher.Grid(
			trim,
			15,
			13,
			function(row, column)
				local z = piece[1] + (piece[2] - piece[1]) * column
				local low = if z > Shape.Rear then Shape.TubUp(z, CUT + 0.03) else 0.02
				local at = Shape.Tub(z, low + (piece[3] - low) * row)
				-- Behind the panels all round, and out of the wheels' way.
				local inside = create(at.x * 0.965 - 0.006, at.y - 0.02, at.z * 0.985)
				local wheel = math.min(math.abs(z - Shape.Front), math.abs(z - Shape.Rear))
				if wheel < 0.45 and inside.y < 0.75 then
					inside = create(math.min(inside.x, 0.46), inside.y, inside.z)
				end
				return inside
			end,
			DARK,
			function(at)
				return create(at.x, at.y - 0.5, 0)
			end
		)
	end
end

local function Cabin(paint: Mesher, trim: Mesher)
	local side = Shape.CabinSide
	-- The front pillar's line and the rear one's, as { z, y } from the belt up to the gutter.
	local BELT = 0.885
	local PillarFront = Shape.Pillar
	local function PillarRear(y: number): number
		return 1.692 - (y - 0.915) * 0.86
	end
	local function Top(z: number): number
		return Shape.Rail(z) - 0.012
	end
	local function Points(corners: { Shape.Corner }): { vector }
		return Shape.Outline(corners, 7, 4)
	end
	-- Door frame round the glass, then the body round the quarter glass.
	local door = Points(Shape.DoorWindow)
	local topFront, topRear = PillarFront(1.268) + 0.03, DOOR_REAR - GAP
	local doorOuter = Points({
		{ X = PillarFront(BELT) + 0.035, Y = BELT, Radius = 0.002 },
		{ X = topFront, Y = Top(topFront) - 0.012, Radius = 0.02 },
		{ X = topRear, Y = Top(topRear) - 0.012, Radius = 0.006 },
		{ X = topRear, Y = BELT, Radius = 0.002 },
	})
	-- The frames' tops follow the gutter's bow.
	local function Bowed(outline: { vector }, below: number)
		for index, at in outline do
			if at.y > 1.24 and at.x > -0.01 then
				outline[index] = create(at.x, math.min(at.y + 0.02, Top(at.x) - below), 0)
			end
		end
	end
	Bowed(doorOuter, 0.012)
	local rows = { 0, 0.3, 0.6, 0.85, 1 }
	Frame(paint, side, doorOuter, door, rows, PAINT, { { Side = "First" }, { Side = "Last", Depth = 0.02 } })
	local quarter = Points(Shape.QuarterWindow)
	local quarterTop = PillarRear(1.29)
	local quarterOuter = Points({
		{ X = DOOR_REAR + GAP, Y = BELT, Radius = 0.002 },
		{ X = DOOR_REAR + GAP, Y = Top(DOOR_REAR), Radius = 0.002 },
		{ X = quarterTop, Y = Top(quarterTop), Radius = 0.002 },
		{ X = PillarRear(BELT), Y = BELT, Radius = 0.002 },
	})
	Bowed(quarterOuter, 0)
	Frame(paint, side, quarterOuter, quarter, Steps(7), PAINT, { { Side = "Last", Depth = 0.02 } })

	-- Front pillar: from the door's frame round to the windscreen's edge.
	-- The glass's own upper corner, which the pillar's top runs into under the roof's edge.
	local corner = Shape.Windscreen(0.985, 1)
	local lid = Shape.Roof(corner.x, Shape.RoofFront).y - 0.001
	local function PillarStrip(row: number, column: number): vector
		local y = BELT + (corner.y + 0.004 - BELT) * column
		local z = PillarFront(y) + 0.035 - 2 * GAP
		local a = side(z, math.min(y, Top(z) - 0.002))
		local up = math.clamp((y - Shape.ScreenFoot.y) / (corner.y - Shape.ScreenFoot.y), -0.1, 1)
		local c = Shape.Windscreen(0.985, up)
		c = create(c.x, math.min(c.y + 0.006, lid), c.z)
		local b = side(z - 0.05, y + 0.004)
		local t = row
		return a * ((1 - t) * (1 - t)) + b * (2 * t * (1 - t)) + c * (t * t)
	end
	Mesher.Grid(paint, 8, 14, PillarStrip, PAINT, create(1, 0.3, -0.5), false, { { Side = "First" }, { Side = "Last", Depth = 0.02 } })

	-- Over the door: gutter and rail up to the roof skin.
	local railFront, railRear = Shape.RoofFront, 1.44
	local function RailPoint(row: number, column: number): vector
		local z = railFront + (railRear - railFront) * column
		local y = Top(z)
		local a = side(z, y)
		local c = Shape.Roof(a.x - 0.05, z)
		local b = create(a.x - 0.004, c.y - 0.006, z)
		local t = row
		return a * ((1 - t) * (1 - t)) + b * (2 * t * (1 - t)) + c * (t * t)
	end
	Mesher.Grid(
		paint,
		8,
		26,
		RailPoint,
		PAINT,
		create(1, 1, 0),
		false,
		{ { Side = "Start", Depth = 0.02 }, { Side = "End", Depth = 0.04 } }
	)
	Mesher.Tube(
		trim,
		(function()
			local points = {}
			for index = 0, 40 do
				local t = index / 40
				local z = -0.7 + (1.425 + 0.7) * t
				local y = if z < railFront then BELT + 0.05 + (z + 0.7) / (railFront + 0.7) * (Top(railFront) - BELT - 0.05) else Top(z)
				local at = side(z, y)
				points[index + 1] = create(at.x + 0.003, y + 0.002, z)
			end
			return points
		end)(),
		0.007,
		6,
		Shell.Seal
	)

	-- The slot between the door's frame and the gutter ends in the dark, not in the daylight of the other side.
	Mesher.Grid(trim, 2, 20, function(row, column)
		local z = railFront + 0.01 + (DOOR_REAR + 0.01 - railFront) * column
		local at = side(z, Top(z) - 0.05 + 0.052 * row)
		return at - create(0.013, 0, 0)
	end, DARK, create(1, 0, 0))

	-- Roof skin, from the windscreen's top edge to the tailgate.
	Mesher.Panel(paint, Shape.Roof, function(column, row)
		local z = railFront + (1.44 - railFront) * row
		local edge = side(z, Top(z)).x - 0.05
		return edge * (1 - column), z
	end, 14, Steps(20), PAINT, { { Side = "Last" } }, create(0, 0, 0.6))
	-- The strip between the glass and the roof.
	local header = Mesher.Grid(paint, 5, 15, function(row, column)
		local across = 1.0 * column
		local a = Shape.Windscreen(across, 0.985)
		local edge = side(railFront, Top(railFront)).x - 0.05
		local c = Shape.Roof(edge * column, railFront)
		local b = create((a.x + c.x) / 2, c.y - 0.006, (a.z + c.z) / 2 - 0.006)
		return a * ((1 - row) * (1 - row)) + b * (2 * row * (1 - row)) + c * (row * row)
	end, PAINT, create(0, 1, -0.4), false, { { Side = "First", Depth = 0.02 } })
	for _, row in header do
		for _, vertex in row do
			paint.Turned[vertex] = true -- so thin that its lining would show
		end
	end

	-- Rear pillar's corner, round to the tailgate.
	Mesher.Grid(paint, 9, 14, function(row, column)
		local y = BELT + (1.325 - BELT) * column
		local z = PillarRear(y)
		local a = side(z, math.min(y, Top(z) + 0.001))
		local c = Shape.RearScreen(1.032, (y - 0.955) / 0.375)
		local b = create(a.x - 0.012, c.y, c.z - 0.004)
		return a * ((1 - row) * (1 - row)) + b * (2 * row * (1 - row)) + c * (row * row)
	end, PAINT, create(1, 0.2, 0.6), false, { { Side = "Last" } })
	-- Tailgate round its glass.
	local opening = Shape.Outline(Shape.RearOpening, 8, 4)
	local gate = Shape.Outline({
		{ X = -1.024, Y = -0.06, Radius = 0.01 },
		{ X = -1.024, Y = 1.03, Radius = 0.03 },
		{ X = 1.024, Y = 1.03, Radius = 0.03 },
		{ X = 1.024, Y = -0.06, Radius = 0.01 },
	}, 8, 4)
	return gate, opening
end

-- Black rubber round a window and the glass in it.
local function Window(
	trim: Mesher,
	glass: Mesher,
	surface: (a: number, b: number) -> vector,
	corners: { Shape.Corner },
	sides: number,
	sink: number,
	out: vector,
	pane: Finish
)
	local outline = Shape.Outline(corners, sides, 4)
	local middle = vector.zero
	for index = 1, #outline - 1 do
		middle += outline[index]
	end
	middle /= #outline - 1
	local function Set(at: vector): vector
		return surface(at.x, at.y) - out * sink
	end
	-- The seal overlaps the edge by a lip and stands a little proud. Its last row closes it behind, or the sky shows through it
	-- from the seats.
	Mesher.Grid(trim, 7, #outline, function(row, column)
		local at = outline[math.round(column * (#outline - 1)) + 1]
		local step = math.round(row * 6) + 1
		local toMiddle = normalize(middle - at)
		local reach = ({ -0.015, -0.013, -0.002, 0.009, 0.015, 0.016, -0.004 })[step]
		local proud = ({ 0, 0.005, 0.008, 0.006, -0.002, -0.012, -0.013 })[step]
		return surface(at.x + toMiddle.x * reach, at.y + toMiddle.y * reach) + out * proud
	end, Shell.Seal, out, true)
	local rings = { 1, 0.8, 0.55, 0.3, 0 }
	Mesher.Grid(glass, #rings, #outline, function(row, column)
		local at = outline[math.round(column * (#outline - 1)) + 1]
		return Set(middle + (at - middle) * rings[math.round(row * (#rings - 1)) + 1])
	end, pane, out, true)
end
Shell.Window = Window

local GLASS = { Colour = Color3.new(0.02, 0.025, 0.024), Kind = 2, Roughness = 0.05, Mud = 0.3 } :: Finish
Shell.Glass = GLASS
local SCREEN = { Colour = Color3.new(0.02, 0.025, 0.024), Kind = 21, Roughness = 0.05, Mud = 0.3 } :: Finish

function Shell.Build(parts: Parts)
	local paint, trim, glass = parts.Paint, parts.Trim, parts.Glass
	LowerBody(paint, trim)
	local cabin = #paint.Triangles
	local gate, opening = Cabin(paint, trim)
	Mesher.Lining(trim, paint, cabin, 0.016, LINING)
	Window(trim, glass, Shape.CabinSide, Shape.DoorWindow, 7, 0.008, normalize(create(1, 0.25, 0)), GLASS)
	Window(trim, glass, Shape.CabinSide, Shape.QuarterWindow, 7, 0.006, normalize(create(1, 0.25, 0)), GLASS)
	for _, part in parts do
		Mesher.Mirror(part)
	end
	-- These cross the car's middle.
	Frame(
		paint,
		Shape.RearScreen,
		gate,
		opening,
		Steps(4),
		PAINT,
		{ { Side = "First" }, { Side = "Last", Depth = 0.02 } },
		create(0, 0.9, 0)
	)
	-- The windscreen as those outside see it. The shader leaves it out for an eye behind it, where the weather draws it.
	Mesher.Grid(glass, 7, 15, function(row, column)
		return Shape.Windscreen(2 * column - 1, row) + create(0, 0.0035, -0.0035)
	end, SCREEN, create(0, 0.9, -0.45))
	Window(trim, glass, Shape.RearScreen, Shape.RearOpening, 8, 0.004, normalize(create(0, 0.7, 0.7)), GLASS)
end

return Shell
