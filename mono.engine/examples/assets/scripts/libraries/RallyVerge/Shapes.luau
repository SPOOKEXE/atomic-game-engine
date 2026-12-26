--!strict
-- The solid shapes of the verge, each built once and shared by every copy: stones, a length of dry stone wall, posts,
-- signs, logs, fallen wood, a gate, drains.

local Pen = require(script.Parent.Pen)
local Skin = require(script.Parent.Skin)

local Shapes = {}

-- Position, normal, coordinates, then the two rows `Skin` reads.
local STRIDE = 64
local TURN = 2 * math.pi

-- A place that a piece of wood goes through, and how thick it is there.
export type Knot = { At: Vector3, Thick: number }
-- `Wood` is what a trunk goes through, from one end to the other, in the space that `Middle` is in.
export type Shape = { Id: string, Size: Vector3, Middle: Vector3, Wood: { Knot }? }
export type Sheet = {
	Points: buffer,
	Order: buffer,
	Count: number,
	Corners: number,
	Colour: Vector3,
	Made: number,
	Moss: number,
	Rough: number,
	Picture: number,
}

function Shapes.New(): Sheet
	return {
		Points = buffer.create(512 * STRIDE), Order = buffer.create(12288), Count = 0, Corners = 0,
		Colour = Vector3.one * 0.2, Made = Skin.STONE, Moss = 0, Rough = 0.6, Picture = 0,
	}
end

local function Room(bytes: buffer, need: number): buffer
	if need <= buffer.len(bytes) then
		return bytes
	end
	local larger = buffer.create(math.max(need, buffer.len(bytes) * 2))
	buffer.copy(larger, 0, bytes)
	return larger
end

-- Adds a point in the sheet's present colour and stuff. Without a normal, `Finish` works one out.
function Shapes.Point(s: Sheet, at: Vector3, normal: Vector3?, u: number?, v: number?, open: number?): number
	local offset = s.Count * STRIDE
	s.Points = Room(s.Points, offset + STRIDE)
	local bytes, up = s.Points, normal or Vector3.yAxis
	buffer.writef32(bytes, offset, at.X)
	buffer.writef32(bytes, offset + 4, at.Y)
	buffer.writef32(bytes, offset + 8, at.Z)
	buffer.writef32(bytes, offset + 12, up.X)
	buffer.writef32(bytes, offset + 16, up.Y)
	buffer.writef32(bytes, offset + 20, up.Z)
	buffer.writef32(bytes, offset + 24, u or 0)
	buffer.writef32(bytes, offset + 28, v or 0)
	buffer.writef32(bytes, offset + 32, s.Colour.X)
	buffer.writef32(bytes, offset + 36, s.Colour.Y)
	buffer.writef32(bytes, offset + 40, s.Colour.Z)
	buffer.writef32(bytes, offset + 44, s.Made)
	buffer.writef32(bytes, offset + 48, s.Moss)
	buffer.writef32(bytes, offset + 52, open or 1)
	buffer.writef32(bytes, offset + 56, s.Rough)
	buffer.writef32(bytes, offset + 60, s.Picture)
	s.Count += 1
	return s.Count - 1
end

function Shapes.Triangle(s: Sheet, a: number, b: number, c: number)
	local offset = s.Corners * 4
	s.Order = Room(s.Order, offset + 12)
	buffer.writeu32(s.Order, offset, a)
	buffer.writeu32(s.Order, offset + 4, b)
	buffer.writeu32(s.Order, offset + 8, c)
	s.Corners += 3
end

local function Quad(s: Sheet, a: Vector3, b: Vector3, c: Vector3, d: Vector3)
	local normal = (b - a):Cross(c - a).Unit
	local first = Shapes.Point(s, a, normal, 0, 0)
	Shapes.Point(s, b, normal, 1, 0)
	Shapes.Point(s, c, normal, 1, 1)
	Shapes.Point(s, d, normal, 0, 1)
	Shapes.Triangle(s, first, first + 1, first + 2)
	Shapes.Triangle(s, first, first + 2, first + 3)
end

-- A box round `middle`. Its front is +Z.
function Shapes.Box(s: Sheet, middle: CFrame, size: Vector3)
	local half = size * 0.5
	local function At(x: number, y: number, z: number): Vector3
		return middle:PointToWorldSpace(Vector3.new(half.X * x, half.Y * y, half.Z * z))
	end
	Quad(s, At(-1, -1, 1), At(1, -1, 1), At(1, 1, 1), At(-1, 1, 1))
	Quad(s, At(1, -1, -1), At(-1, -1, -1), At(-1, 1, -1), At(1, 1, -1))
	Quad(s, At(1, -1, 1), At(1, -1, -1), At(1, 1, -1), At(1, 1, 1))
	Quad(s, At(-1, -1, -1), At(-1, -1, 1), At(-1, 1, 1), At(-1, 1, -1))
	Quad(s, At(-1, 1, 1), At(1, 1, 1), At(1, 1, -1), At(-1, 1, -1))
	Quad(s, At(-1, -1, -1), At(1, -1, -1), At(1, -1, 1), At(-1, -1, 1))
end

-- A round thing from one end to the other, with flat ends in `cap`'s stuff, or open ones.
function Shapes.Rod(s: Sheet, from: Vector3, to: Vector3, thick: number, thin: number, sides: number, cap: number?, open: boolean?)
	local way = (to - from).Unit
	local side = way:Cross(if math.abs(way.Y) > 0.8 then Vector3.xAxis else Vector3.yAxis).Unit
	local other = way:Cross(side)
	local first = s.Count
	for step = 0, sides do
		local angle = TURN * step / sides
		local out = side * math.cos(angle) + other * math.sin(angle)
		Shapes.Point(s, from + out * thick, out, step / sides, 0)
		Shapes.Point(s, to + out * thin, out, step / sides, 1)
	end
	for step = 0, sides - 1 do
		local a = first + step * 2
		Shapes.Triangle(s, a, a + 2, a + 3)
		Shapes.Triangle(s, a, a + 3, a + 1)
	end
	if open then
		return
	end
	local made = s.Made
	s.Made = cap or made
	for finish = 0, 1 do
		local at, radius = if finish == 0 then from else to, if finish == 0 then thick else thin
		local normal = if finish == 0 then -way else way
		local middle = Shapes.Point(s, at, normal, 0, 0)
		for step = 0, sides do
			local angle = TURN * step / sides
			Shapes.Point(s, at + (side * math.cos(angle) + other * math.sin(angle)) * radius, normal, math.cos(angle), math.sin(angle))
		end
		for step = 1, sides do
			if finish == 0 then
				Shapes.Triangle(s, middle, middle + step + 1, middle + step)
			else
				Shapes.Triangle(s, middle, middle + step, middle + step + 1)
			end
		end
	end
	s.Made = made
end

-- A ball of triangles whose points are shared, so light runs over it without seams. Directions, then corners.
local balls: { [number]: { Points: { Vector3 }, Corners: { number } } } = {}
local function Ball(splits: number): { Points: { Vector3 }, Corners: { number } }
	local known = balls[splits]
	if known then
		return known
	end
	local g = (1 + math.sqrt(5)) / 2
	local points: { Vector3 } = {}
	for _, p in {
		{ -1, g, 0 }, { 1, g, 0 }, { -1, -g, 0 }, { 1, -g, 0 }, { 0, -1, g }, { 0, 1, g },
		{ 0, -1, -g }, { 0, 1, -g }, { g, 0, -1 }, { g, 0, 1 }, { -g, 0, -1 }, { -g, 0, 1 },
	} do
		table.insert(points, Vector3.new(p[1], p[2], p[3]).Unit)
	end
	local corners = {
		1, 12, 6, 1, 6, 2, 1, 2, 8, 1, 8, 11, 1, 11, 12, 2, 6, 10, 6, 12, 5, 12, 11, 3, 11, 8, 7, 8, 2, 9,
		4, 10, 5, 4, 5, 3, 4, 3, 7, 4, 7, 9, 4, 9, 10, 5, 10, 6, 3, 5, 12, 7, 3, 11, 9, 7, 8, 10, 9, 2,
	}
	for _ = 1, splits do
		local halves: { [number]: number } = {}
		local function Half(a: number, b: number): number
			local key = math.min(a, b) * 65536 + math.max(a, b)
			local found = halves[key]
			if not found then
				table.insert(points, (points[a] + points[b]).Unit)
				found = #points
				halves[key] = found
			end
			return found
		end
		local finer = {}
		for index = 1, #corners, 3 do
			local a, b, c = corners[index], corners[index + 1], corners[index + 2]
			local ab, bc, ca = Half(a, b), Half(b, c), Half(c, a)
			for _, corner in { a, ab, ca, b, bc, ab, c, ca, bc, ab, bc, ca } do
				table.insert(finer, corner)
			end
		end
		corners = finer
	end
	local ball = { Points = points, Corners = corners }
	balls[splits] = ball
	return ball
end

export type Cut = { Way: Vector3, Far: number }

-- Flat faces at random round a stone of half size one.
function Shapes.Cuts(random: Random, count: number): { Cut }
	local cuts = {}
	for _ = 1, count do
		local way = Vector3.new(random:NextNumber() - 0.5, random:NextNumber() - 0.42, random:NextNumber() - 0.5)
		table.insert(cuts, { Way = way.Unit, Far = 0.68 + 0.3 * random:NextNumber() })
	end
	return cuts
end

-- The six faces of a block, each a little askew.
function Shapes.Block(random: Random, askew: number): { Cut }
	local cuts = {}
	for _, way in { Vector3.xAxis, -Vector3.xAxis, Vector3.yAxis, -Vector3.yAxis, Vector3.zAxis, -Vector3.zAxis } do
		local off = Vector3.new(random:NextNumber() - 0.5, random:NextNumber() - 0.5, random:NextNumber() - 0.5) * askew
		table.insert(cuts, { Way = (way + off).Unit, Far = 0.9 })
	end
	return cuts
end

-- A stone: a ball that flat cuts have been taken off, with worn edges and lumps.
function Shapes.Stone(s: Sheet, at: CFrame, size: Vector3, cuts: { Cut }, splits: number, lumps: number, seed: number, ground: number?)
	local ball = Ball(splits)
	local first = s.Count
	for _, way in ball.Points do
		-- A sum of high powers is the nearest cut with its edges rounded off.
		local sum = 0.35
		for _, cut in cuts do
			local facing = way:Dot(cut.Way) / cut.Far
			if facing > 0 then
				sum += facing ^ 11
			end
		end
		local radius = sum ^ (-1 / 11)
		radius *= 1
			+ lumps * math.noise(way.X * 1.7 + seed, way.Y * 1.7, way.Z * 1.7)
			+ lumps * 0.45 * math.noise(way.X * 4.3, way.Y * 4.3 + seed, way.Z * 4.3)
		local place = at:PointToWorldSpace(way * radius * size)
		-- Little sky reaches the foot of a stone.
		local open = if ground then math.clamp(0.42 + (place.Y - ground) * 1.1, 0.35, 1) else 0.9
		Shapes.Point(s, place, nil, 0, 0, open)
	end
	local corners = ball.Corners
	for index = 1, #corners, 3 do
		Shapes.Triangle(s, first + corners[index] - 1, first + corners[index + 1] - 1, first + corners[index + 2] - 1)
	end
end

-- Uploads a sheet. `smooth` works the normals out from the triangles.
function Shapes.Finish(s: Sheet, name: string, store: Instance, smooth: boolean): Shape
	local low, high = Vector3.one * math.huge, Vector3.one * -math.huge
	for index = 0, s.Count - 1 do
		local offset = index * STRIDE
		local at = Vector3.new(buffer.readf32(s.Points, offset), buffer.readf32(s.Points, offset + 4), buffer.readf32(s.Points, offset + 8))
		low, high = low:Min(at) :: Vector3, high:Max(at) :: Vector3
	end
	local points, order = buffer.create(s.Count * STRIDE), buffer.create(s.Corners * 4)
	buffer.copy(points, 0, s.Points, 0, buffer.len(points))
	buffer.copy(order, 0, s.Order, 0, buffer.len(order))
	local mesh = Instance.new("EditableMesh")
	mesh.Name = name
	mesh.Parent = store
	Pen.Upload(mesh, {
		VertexCount = s.Count,
		IndexFormat = "u32",
		Stride = STRIDE,
		Position = 0,
		Normal = 12,
		UV = 24,
		Attribute0 = 32,
		Attribute1 = 48,
	}, points, order, smooth)
	return { Id = mesh.ContentId, Size = high - low, Middle = (high + low) * 0.5 }
end

local GRANITE = Pen.Colour(128, 126, 120)
local SLATE = Pen.Colour(104, 104, 102)
local GREY_WOOD = Pen.Colour(124, 118, 106)
local BARK = Pen.Colour(84, 66, 52)
local SAWN = Pen.Colour(176, 134, 88)
local GALVANISED = Pen.Colour(118, 122, 124)
local WHITE = Pen.Colour(206, 206, 198)
local RED = Pen.Colour(158, 40, 34)
local IRON = Pen.Colour(58, 54, 52)

export type Set = {
	Boulders: { Shape },
	Outcrops: { Shape },
	Walls: { Shape },
	Marker: Shape,
	Post: { Shape },
	Reflector: Shape,
	ChevronRight: Shape, -- its arrows point to the reader's right
	ChevronLeft: Shape,
	BendRight: Shape,
	BendLeft: Shape,
	Caution: Shape,
	Logs: { Shape }, -- a stack, one that has slid apart, thin poles
	Limbs: { Shape },
	Trunks: { Shape },
	Stumps: { Shape },
	Gate: Shape, -- from its hinge along +X
	GatePost: Shape,
	Drain: Shape,
}
-- Metres of wall in one length of it, and of a gate.
Shapes.WALL = 3
Shapes.GATE = 3.5

-- A low cushion of moss that sits round a piece of wood at `at`: longer than wide, uneven, sunk into it for the most part.
local function Cushion(s: Sheet, random: Random, at: Vector3, way: Vector3, size: Vector3)
	local ball = Ball(1)
	local first = s.Count
	local turned = CFrame.lookAt(at, at + way)
	local seed = random:NextNumber() * 50
	for _, point in ball.Points do
		local lump = 1 + 0.7 * math.noise(point.X * 1.9 + seed, point.Y * 1.9, point.Z * 1.9)
		local normal = turned:VectorToWorldSpace((point / size).Unit)
		Shapes.Point(s, turned:PointToWorldSpace(point * size * lump), normal, 0, 0, 0.55 + 0.4 * math.max(normal.Y, 0))
	end
	for index = 1, #ball.Corners, 3 do
		Shapes.Triangle(s, first + ball.Corners[index] - 1, first + ball.Corners[index + 1] - 1, first + ball.Corners[index + 2] - 1)
	end
end

-- Cushions along wood that goes through `knots`, in bunches with gaps, and more on its upper side.
local function Overgrown(s: Sheet, random: Random, knots: { Knot }, count: number)
	local colour, moss = s.Colour, s.Moss
	s.Moss = 1.0
	local bunch = 0
	for _ = 1, count do
		bunch = if random:NextNumber() < 0.45 then random:NextNumber() else math.clamp(bunch + 0.1 * (random:NextNumber() - 0.3), 0, 1)
		-- Never past the ends: `Things` spaces the wood along the road by the length of its mesh.
		local place = 1 + (0.07 + 0.84 * bunch) * (#knots - 1)
		local a, b = knots[math.floor(place)], knots[math.floor(place) + 1]
		local from, to = a.At, b.At
		local thick = a.Thick + (b.Thick - a.Thick) * (place % 1)
		local side = Vector3.new(0, 0.55, 1.5 * (random:NextNumber() - 0.5)) * thick
		local wide = thick * (0.55 + 0.45 * random:NextNumber())
		Cushion(s, random, from:Lerp(to, place % 1) + side, to - from, Vector3.new(wide, thick * (0.5 + 0.35 * random:NextNumber()), 0.1 + 0.2 * random:NextNumber()))
	end
	s.Colour, s.Moss = colour, moss
end

-- Wood that bends and thins from one end to the other: a trunk, or a bough with its twigs. Broken at both ends. Gives the
-- places it goes through, with how thick it is there.
local function Bough(s: Sheet, random: Random, from: Vector3, way: Vector3, thick: number, sides: number, knots: number, twigs: number): { Knot }
	local through = { { At = from, Thick = thick } :: Knot }
	local at, radius = from, thick
	local step = way / knots
	for knot = 1, knots do
		local off = Vector3.new(random:NextNumber() - 0.5, 0.5 * (random:NextNumber() - 0.5), random:NextNumber() - 0.5) * step.Magnitude * 0.22
		local to = at + step + off
		if to.Y < 0.3 * radius then
			to = Vector3.new(to.X, 0.3 * radius, to.Z)
		end
		local thin = thick * (1 - 0.78 * knot / knots)
		Shapes.Rod(s, at, to, radius, thin, sides, Skin.CUT, knot > 1 and knot < knots)
		at, radius = to, thin
		table.insert(through, { At = to, Thick = thin })
		if knot <= twigs then
			local out = step.Unit:Cross(Vector3.new(random:NextNumber() - 0.5, 0.7, random:NextNumber() - 0.5)).Unit * (if random:NextNumber() < 0.5 then -1 else 1)
			local reach = (step.Unit * 0.7 + out + Vector3.yAxis * (0.15 + 0.4 * random:NextNumber())).Unit * way.Magnitude * (0.16 + 0.24 * random:NextNumber())
			local bend = at + reach * 0.55 + Vector3.yAxis * 0.05
			Shapes.Rod(s, at, bend, thin * 0.55, thin * 0.35, 5, nil, true)
			Shapes.Rod(s, bend, at + reach + out * reach.Magnitude * 0.12, thin * 0.35, thin * 0.1, 4, nil, true)
		end
	end
	return through
end

-- Every solid shape. Origins are where a thing stands on the ground, and its face looks along +Z.
function Shapes.Make(store: Instance): Set
	local random = Random.new(4111)
	local function Tone(base: Vector3): Vector3
		return base * (0.8 + 0.4 * random:NextNumber())
	end
	local boulders, outcrops, walls, posts = {}, {}, {}, {}
	for index = 1, 7 do
		local s = Shapes.New()
		s.Colour, s.Moss = Tone(GRANITE), if index % 3 == 0 then 0.85 else 0.45
		local size = Vector3.new(0.55 + 0.3 * random:NextNumber(), 0.4 + 0.2 * random:NextNumber(), 0.45 + 0.2 * random:NextNumber())
		Shapes.Stone(s, CFrame.new(0, size.Y * 0.35, 0), size, Shapes.Cuts(random, 9 + index), 3, 0.2, index * 3.7, 0)
		boulders[index] = Shapes.Finish(s, `Boulder{index}`, store, true)
	end
	for index = 1, 3 do
		-- Beds of rock that lean the same way out of the ground.
		local s = Shapes.New()
		local lean = CFrame.Angles(0.28, 0, 0.12)
		for bed = 1, 6 do
			s.Colour, s.Moss = Tone(GRANITE), 0.35 + 0.4 * random:NextNumber()
			local size = Vector3.new(0.9 + 0.9 * random:NextNumber(), 0.45 + 0.35 * random:NextNumber(), 0.7 + 0.5 * random:NextNumber())
			local at = Vector3.new((bed - 3.5) * 0.75, 0.15 + 0.75 * math.sin(math.pi * bed / 7) * random:NextNumber(), random:NextNumber() * 1.3 - 0.6)
			Shapes.Stone(s, CFrame.new(at) * lean * CFrame.Angles(0, random:NextNumber() * 0.7, 0), size, Shapes.Cuts(random, 12), 3, 0.17, bed * 5.1 + index, 0)
		end
		outcrops[index] = Shapes.Finish(s, `Outcrop{index}`, store, true)
	end
	for index = 1, 3 do
		-- Courses of flat stones, a row of upright ones on top, a little gone from the middle one.
		local s = Shapes.New()
		local tall = if index == 2 then 4 else 5
		for course = 1, tall do
			local along = -Shapes.WALL / 2 - 0.1
			while along < Shapes.WALL / 2 do
				local wide = 0.17 + 0.16 * random:NextNumber()
				s.Colour, s.Moss = Tone(if random:NextNumber() < 0.5 then GRANITE else SLATE), 0.25 + 0.1 * course
				local size = Vector3.new(wide * 1.08, 0.105, 0.27 - course * 0.018)
				local at = Vector3.new(along + wide, -0.02 + course * 0.165 + 0.02 * random:NextNumber(), 0.03 * (random:NextNumber() - 0.5))
				Shapes.Stone(s, CFrame.new(at) * CFrame.Angles(0, 0.2 * (random:NextNumber() - 0.5), 0.12 * (random:NextNumber() - 0.5)), size, Shapes.Block(random, 0.32), 1, 0.12, along * 9 + course, -0.1)
				along += wide * 1.9
			end
		end
		for cope = 0, 13 do
			if index == 2 and cope > 4 and cope < 9 then
				continue
			end
			s.Colour, s.Moss = Tone(SLATE), 0.75
			local at = Vector3.new((cope / 13 - 0.5) * (Shapes.WALL - 0.1), tall * 0.165 + 0.2, 0)
			Shapes.Stone(s, CFrame.new(at) * CFrame.Angles(0, 0, 0.5 * (random:NextNumber() - 0.3)), Vector3.new(0.09, 0.16, 0.2), Shapes.Block(random, 0.4), 1, 0.15, cope * 3.3, -0.1)
		end
		walls[index] = Shapes.Finish(s, `Wall{index}`, store, true)
	end

	local block = Shapes.New()
	block.Colour, block.Made, block.Moss = WHITE, Skin.WHITE, 0.22
	Shapes.Stone(block, CFrame.new(0, 0.24, 0), Vector3.new(0.46, 0.31, 0.24), Shapes.Block(random, 0.12), 3, 0.05, 2.2, 0)

	for index = 1, 3 do
		local s = Shapes.New()
		s.Colour, s.Made, s.Moss = Tone(GREY_WOOD), Skin.TIMBER, 0.35
		local top = Vector3.new(0.09 * (random:NextNumber() - 0.5), 1.12 + 0.16 * random:NextNumber(), 0.09 * (random:NextNumber() - 0.5))
		Shapes.Rod(s, Vector3.new(0, -0.35, 0), top, 0.058, 0.048, 9)
		posts[index] = Shapes.Finish(s, `Post{index}`, store, false)
	end

	local reflector = Shapes.New()
	reflector.Made, reflector.Rough = Skin.PAINT, 0.4
	reflector.Colour = WHITE
	Shapes.Box(reflector, CFrame.new(0, 0.36, 0), Vector3.new(0.105, 0.96, 0.045))
	reflector.Colour = RED
	Shapes.Box(reflector, CFrame.new(0, 0.91, 0), Vector3.new(0.107, 0.14, 0.047))
	reflector.Colour = WHITE
	Shapes.Box(reflector, CFrame.new(0, 1.0, 0), Vector3.new(0.105, 0.04, 0.045))

	-- A plate on one or two legs. Its face carries the picture, turned about if asked, and its back is bare metal.
	local function Plate(name: string, wide: number, tall: number, foot: number, picture: number, legs: number, turned: boolean?): Shape
		local s = Shapes.New()
		s.Made, s.Rough, s.Colour = Skin.PAINT, 0.45, GALVANISED
		for leg = 1, legs do
			local x = if legs == 1 then 0 else (leg - 1.5) * wide * 0.62
			Shapes.Rod(s, Vector3.new(x, -0.3, -0.045), Vector3.new(x, foot + tall * 0.94, -0.045), 0.03, 0.03, 10)
		end
		local function Face(front: boolean)
			local z = if front then 0.012 else -0.004
			local normal = if front then Vector3.zAxis else -Vector3.zAxis
			local first = s.Count
			local across = if picture == Skin.CHEVRON then wide / tall else 1
			local corners = if picture == Skin.CHEVRON
				then { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } }
				else { { 0.03, 0.09 }, { 0.97, 0.09 }, { 0.5, 0.98 } }
			for _, corner in corners do
				local u = if turned then 1 - corner[1] else corner[1]
				Shapes.Point(s, Vector3.new((corner[1] - 0.5) * wide, foot + corner[2] * tall, z), normal, u * across, corner[2])
			end
			for index = 1, #corners - 2 do
				if front then
					Shapes.Triangle(s, first, first + index, first + index + 1)
				else
					Shapes.Triangle(s, first, first + index + 1, first + index)
				end
			end
		end
		Face(false)
		s.Made, s.Picture = Skin.FACE, picture
		Face(true)
		return Shapes.Finish(s, name, store, false)
	end
	local bendRight = Plate("BendRight", 0.92, 0.84, 1.35, Skin.BEND, 1)
	local bendLeft = Plate("BendLeft", 0.92, 0.84, 1.35, Skin.BEND, 1, true)
	local caution = Plate("Caution", 0.92, 0.84, 1.35, Skin.CAUTION, 1)
	local chevronRight = Plate("ChevronRight", 1.7, 0.52, 0.62, Skin.CHEVRON, 2)
	local chevronLeft = Plate("ChevronLeft", 1.7, 0.52, 0.62, Skin.CHEVRON, 2, true)

	-- Logs as they lie across Z, sawn at both ends.
	local function Log(s: Sheet, at: Vector3, way: Vector3, thick: number, moss: number)
		s.Colour, s.Made, s.Moss = Tone(BARK), Skin.TIMBER, moss
		local half = way * 0.5
		Shapes.Rod(s, at - half, at + half, thick, thick * 0.92, 12)
		-- The ends again just outside, sawn.
		s.Colour, s.Made, s.Moss = Tone(SAWN), Skin.CUT, 0
		local out = way.Unit * 0.002
		Shapes.Rod(s, at + half + out, at + half + out * 5, thick * 0.92, thick * 0.92, 12)
		Shapes.Rod(s, at - half - out * 5, at - half - out, thick, thick, 12)
	end
	local logs = {}
	local stack = Shapes.New()
	for row = 0, 4 do
		for place = 0, 6 - row do
			local thick = 0.15 + 0.05 * random:NextNumber()
			local at = Vector3.new((place - (6 - row) / 2) * 0.37, 0.17 + row * 0.31, 0.25 * (random:NextNumber() - 0.5))
			Log(stack, at, Vector3.zAxis * 4, thick, if row == 4 then 0.4 else 0.1)
		end
	end
	logs[1] = Shapes.Finish(stack, "Logs1", store, false)
	-- Years ago, and it has slid apart.
	local slid = Shapes.New()
	for _, one in { { -0.55, 0, 3.4, 0.02 }, { -0.12, 0, 3.1, -0.05 }, { 0.34, 0, 3.5, 0.06 }, { -0.3, 1, 3.2, 0.1 }, { 0.98, 0, 3.0, 0.34 }, { 1.5, 0, 2.6, -0.5 } } do
		local thick = 0.17 + 0.05 * random:NextNumber()
		Log(slid, Vector3.new(one[1], 0.15 + one[2] * 0.31, 0.5 * (random:NextNumber() - 0.5)), Vector3.new(math.sin(one[4]), 0.01, math.cos(one[4])) * one[3], thick, 0.75)
	end
	logs[2] = Shapes.Finish(slid, "Logs2", store, false)
	local poles = Shapes.New()
	for index = 1, 15 do
		local row = if index <= 7 then 0 elseif index <= 12 then 1 else 2
		local place = if row == 0 then index - 4 elseif row == 1 then index - 10 else index - 14
		local turn = 0.09 * (random:NextNumber() - 0.5)
		Log(poles, Vector3.new(place * 0.17, 0.07 + row * 0.13, 0.9 * (random:NextNumber() - 0.5)), Vector3.new(math.sin(turn), 0.004, math.cos(turn)) * (4.4 + random:NextNumber()), 0.05 + 0.03 * random:NextNumber(), 0.3)
	end
	logs[3] = Shapes.Finish(poles, "Logs3", store, false)

	local limbs, trunks, stumps = {}, {}, {}
	for index = 1, 4 do
		local s = Shapes.New()
		s.Colour, s.Made, s.Moss = Tone(if index == 2 then GREY_WOOD else BARK), Skin.TIMBER, if index == 3 then 0.6 else 0.15
		local long = 1.6 + 0.45 * index
		Bough(s, random, Vector3.new(-long / 2, 0.06, 0), Vector3.new(long, 0.1, 0.2 * (index - 2)), 0.042 + 0.009 * index, 7, 6, 6)
		if index > 2 then
			Bough(s, random, Vector3.new(-long * 0.2, 0.05, 0.3), Vector3.new(long * 0.4, 0.2, 0.55), 0.024, 6, 4, 4)
		end
		limbs[index] = Shapes.Finish(s, `Limb{index}`, store, false)
	end
	for index = 1, 2 do
		-- The wind threw it. Dead stubs stand off it all round.
		local s = Shapes.New()
		s.Colour, s.Made, s.Moss = Tone(BARK), Skin.TIMBER, 0.35 + 0.2 * index
		local long = 5.2 + 1.4 * index
		local from, way = Vector3.new(-long / 2, 0.16, 0), Vector3.new(long, 0.12, 0)
		-- Its moss has dice of its own, so that no other shape changes with it.
		local wood = Bough(s, random, from, way, 0.13 + 0.02 * index, 11, 7, 0)
		Overgrown(s, Random.new(8800 + index), wood, 5 + 5 * index)
		s.Colour = Tone(GREY_WOOD) * 0.8
		for stub = 1, 16 do
			local t = 0.12 + 0.85 * stub / 16
			local angle = stub * 2.4
			local at = from + way * t
			local out = Vector3.new(0.35, math.abs(math.cos(angle)) * 0.9 + 0.1, math.sin(angle)).Unit * (0.25 + 0.55 * random:NextNumber())
			Shapes.Rod(s, at, at + out, 0.017, 0.006, 5, nil, true)
		end
		trunks[index] = Shapes.Finish(s, `Trunk{index}`, store, false)
		trunks[index].Wood = wood
	end
	for index = 1, 2 do
		local s = Shapes.New()
		s.Colour, s.Made, s.Moss = Tone(BARK), Skin.TIMBER, 0.7
		local thick, high = 0.2 + 0.05 * index, 0.28 + 0.14 * index
		Shapes.Rod(s, Vector3.new(0, -0.1, 0), Vector3.new(0.02, high, 0), thick * 1.25, thick, 13)
		for root = 1, 5 do
			local angle = root * 1.26 + random:NextNumber() * 0.6
			local out = Vector3.new(math.cos(angle), 0, math.sin(angle))
			Shapes.Rod(s, out * thick * 0.7 + Vector3.yAxis * 0.13, out * thick * (2 + random:NextNumber()) - Vector3.yAxis * 0.05, 0.075, 0.025, 6, nil, true)
		end
		s.Colour, s.Made, s.Moss = Tone(SAWN) * 0.6, Skin.CUT, 0.2
		Shapes.Rod(s, Vector3.new(0.02, high + 0.002, 0), Vector3.new(0.02, high + 0.01, 0), thick, thick, 13)
		stumps[index] = Shapes.Finish(s, `Stump{index}`, store, false)
	end

	-- Five bars of steel tube, a brace across them.
	local gate = Shapes.New()
	gate.Colour, gate.Made, gate.Rough = GALVANISED, Skin.PAINT, 0.42
	local wide = Shapes.GATE
	for _, high in { 0.26, 0.44, 0.63, 0.85, 1.12 } do
		Shapes.Rod(gate, Vector3.new(0.08, high, 0), Vector3.new(wide, high, 0), 0.019, 0.019, 8)
	end
	for _, x in { 0.08, wide * 0.5, wide } do
		Shapes.Rod(gate, Vector3.new(x, 0.22, 0), Vector3.new(x, 1.15, 0), 0.023, 0.023, 8)
	end
	Shapes.Rod(gate, Vector3.new(0.08, 0.26, 0.02), Vector3.new(wide * 0.5, 1.12, 0.02), 0.016, 0.016, 6, nil, true)
	Shapes.Rod(gate, Vector3.new(wide * 0.5, 0.26, 0.02), Vector3.new(wide, 1.12, 0.02), 0.016, 0.016, 6, nil, true)
	local gatePost = Shapes.New()
	gatePost.Colour, gatePost.Made, gatePost.Moss = Tone(GREY_WOOD) * 0.85, Skin.TIMBER, 0.3
	Shapes.Rod(gatePost, Vector3.new(0, -0.35, 0), Vector3.new(0.02, 1.42, 0.01), 0.105, 0.095, 11)

	local drain = Shapes.New()
	drain.Colour, drain.Made, drain.Moss = Pen.Colour(120, 118, 112), Skin.STONE, 0.2
	for _, edge in { { 0, 0.3, 0.72, 0.1 }, { 0, -0.3, 0.72, 0.1 }, { 0.31, 0, 0.1, 0.5 }, { -0.31, 0, 0.1, 0.5 } } do
		Shapes.Box(drain, CFrame.new(edge[1], 0.0, edge[2]), Vector3.new(edge[3], 0.1, edge[4]))
	end
	drain.Colour, drain.Made, drain.Moss, drain.Rough = IRON, Skin.PAINT, 0, 0.45
	for bar = -4, 4 do
		Shapes.Box(drain, CFrame.new(bar * 0.06, 0.02, 0), Vector3.new(0.024, 0.03, 0.52))
	end
	drain.Colour = Vector3.one * 0.004
	Shapes.Box(drain, CFrame.new(0, -0.03, 0), Vector3.new(0.54, 0.02, 0.52))

	return {
		Boulders = boulders,
		Outcrops = outcrops,
		Walls = walls,
		Marker = Shapes.Finish(block, "Marker", store, true),
		Post = posts,
		Reflector = Shapes.Finish(reflector, "Reflector", store, false),
		ChevronRight = chevronRight,
		ChevronLeft = chevronLeft,
		BendRight = bendRight,
		BendLeft = bendLeft,
		Caution = caution,
		Logs = logs,
		Limbs = limbs,
		Trunks = trunks,
		Stumps = stumps,
		Gate = Shapes.Finish(gate, "Gate", store, false),
		GatePost = Shapes.Finish(gatePost, "GatePost", store, false),
		Drain = Shapes.Finish(drain, "Drain", store, false),
	}
end

-- What stands on the road's edge once only.
export type Single = {
	Slab: Shape, -- a pale flat stone that has cracked in two
	Taped: Shape, -- a post wrapped in red tape, with more of it hanging to a stick along +Z
	Coil: Shape, -- a roll of old wire against its last posts
}

-- Drawn from dice of their own, so that the shapes of `Make` stay as they are.
function Shapes.Single(store: Instance): Single
	local random = Random.new(727)
	local slab = Shapes.New()
	slab.Colour, slab.Moss, slab.Rough = Pen.Colour(96, 94, 88), 0, 0.5
	Shapes.Stone(slab, CFrame.new(0, 0.22, 0) * CFrame.Angles(0.2, 0, 0.26), Vector3.new(0.84, 0.17, 0.6), Shapes.Block(random, 0.55), 3, 0.2, 4.4, 0)
	Shapes.Stone(slab, CFrame.new(1.02, 0.08, 0.2) * CFrame.Angles(-0.1, 0.35, -0.24), Vector3.new(0.38, 0.14, 0.46), Shapes.Block(random, 0.6), 3, 0.2, 9.1, 0)

	local taped = Shapes.New()
	local lean = Vector3.new(0.09, 1.22, -0.05)
	taped.Colour, taped.Made, taped.Moss = GREY_WOOD, Skin.TIMBER, 0.2
	Shapes.Rod(taped, Vector3.new(0, -0.35, 0), lean, 0.055, 0.05, 9)
	Shapes.Rod(taped, Vector3.new(-0.03, -0.3, 2.6), Vector3.new(0.05, 0.86, 2.66), 0.017, 0.014, 6)
	taped.Made, taped.Moss, taped.Rough = Skin.PAINT, 0, 0.3
	local tape = Pen.Colour(172, 36, 30)
	-- Wound on by hand, so no turn lies quite over the last.
	for turn = 1, 6 do
		local high = 0.62 + turn * 0.075
		local at = lean * (high / lean.Y)
		local askew = Vector3.new((random:NextNumber() - 0.5) * 0.03, 0.085, (random:NextNumber() - 0.5) * 0.03)
		taped.Colour = if turn == 3 then WHITE else tape
		Shapes.Rod(taped, at, at + askew, 0.063 + 0.003 * (turn % 2), 0.062, 9, nil, true)
	end
	local function Ribbon(places: { Vector3 }, wide: number)
		for index = 2, #places do
			local a, b = places[index - 1], places[index]
			local twist = Vector3.new(0.02 * math.sin(index * 1.9), wide, 0.02 * math.cos(index * 1.3))
			taped.Colour = if index % 3 == 0 then WHITE else tape
			Quad(taped, a, b, b + twist, a + twist)
			Quad(taped, b, a, a + twist, b + twist)
		end
	end
	local line = {}
	for step = 0, 9 do
		local t = step / 9
		table.insert(line, Vector3.new(0.06 * math.sin(t * 7), 0.98 - 0.2 * t - 1.5 * t * (1 - t), 0.05 + 2.58 * t))
	end
	Ribbon(line, 0.055)
	-- The torn end, which the wind has laid over the grass.
	Ribbon({ Vector3.new(0.09, 1.0, -0.08), Vector3.new(0.16, 0.86, -0.3), Vector3.new(0.12, 0.62, -0.46), Vector3.new(0.2, 0.4, -0.62), Vector3.new(0.18, 0.3, -0.86) }, 0.06)

	local coil = Shapes.New()
	coil.Colour, coil.Made, coil.Moss = GREY_WOOD * 0.9, Skin.TIMBER, 0.3
	Shapes.Rod(coil, Vector3.new(0, -0.35, 0), Vector3.new(-0.12, 1.16, 0.04), 0.056, 0.05, 9)
	Shapes.Rod(coil, Vector3.new(-0.3, 0.07, -0.9), Vector3.new(0.1, 0.12, 0.8), 0.055, 0.05, 9)
	Shapes.Rod(coil, Vector3.new(-0.1, 0.07, -0.7), Vector3.new(-0.42, 0.2, 0.9), 0.052, 0.05, 9)
	coil.Colour, coil.Made, coil.Moss, coil.Rough = Pen.Colour(132, 118, 104), Skin.PAINT, 0, 0.45
	for ring = 1, 7 do
		local wide = 0.27 + 0.05 * random:NextNumber()
		local turned = CFrame.new(0.13 + ring * 0.018, wide + 0.02, 0.03) * CFrame.Angles(0, 0.12 * (random:NextNumber() - 0.5), 0.28 + 0.1 * random:NextNumber())
		for step = 1, 14 do
			local a, b = TURN * (step - 1) / 14, TURN * step / 14
			Shapes.Rod(coil, turned:PointToWorldSpace(Vector3.new(0, math.cos(a), math.sin(a)) * wide), turned:PointToWorldSpace(Vector3.new(0, math.cos(b), math.sin(b)) * wide), 0.005, 0.005, 3, nil, true)
		end
	end
	return {
		Slab = Shapes.Finish(slab, "Slab", store, true),
		Taped = Shapes.Finish(taped, "Taped", store, false),
		Coil = Shapes.Finish(coil, "Coil", store, false),
	}
end

return Shapes
