--!strict
-- What the village is carpentered from: sticks, boards, ropes, thatch, turned pots and cloth, put together in
-- a few large meshes, one to a material, so that a stall with all its jars is a handful of draws.

local Nature = require(script.Parent.Parent.TuftNature)
local Shapes = require(script.Parent.Parent.TuftNature.Shapes)

local Paint = require(script.Parent.Paint)

local Joinery = {}

local Chance = Shapes.Chance
local TAU = 2 * math.pi

-- Colours are factors on the surface they lie on.
Joinery.Wood = Vector3.new(1.5, 1.35, 1.1)
Joinery.Dark = Vector3.new(0.75, 0.68, 0.6)
Joinery.Pale = Vector3.new(2.7, 2.4, 1.8)

export type Bench = {
	-- Bark with its own grain: sticks, posts, straw.
	Bark: Shapes.Builder,
	Board: Shapes.Builder,
	Rope: Shapes.Builder,
	-- Pots, fruit and wool: smooth things that are all colour.
	Clay: Shapes.Builder,
	Cloth: Shapes.Builder,
	Count: number,
}

function Joinery.New(): Bench
	return { Bark = Shapes.New(6000), Board = Shapes.New(2000), Rope = Shapes.New(1500), Clay = Shapes.New(2000), Cloth = Shapes.New(500), Count = 0 }
end

-- A stick through places. `thick` at the first and `thin` at the last. `crook` bends it a little.
function Joinery.Stick(bench: Bench, places: { Vector3 }, thick: number, thin: number?, colour: Vector3?, crook: number?, moss: number?)
	bench.Count += 1
	local own, bend = bench.Count, crook or 0
	local knots: { Shapes.Knot } = {}
	local pieces = if bend > 0 then math.max(3, math.ceil(8 / (#places - 1))) else 1
	for index = 1, #places - 1 do
		for piece = 0, pieces - 1 do
			local t = piece / pieces
			local at = places[index]:Lerp(places[index + 1], t)
			local along = (index - 1 + t) / (#places - 1)
			local free = math.min(along, 1 - along, 0.2) * 5 * bend
			at += Vector3.new(math.noise(along * 3, own * 1.3, 0.5), math.noise(along * 3, own * 1.3, 4.5) * 0.6, math.noise(along * 3, own * 1.3, 9.5)) * free
			table.insert(knots, { At = at, Radius = thick + ((thin or thick) - thick) * along })
		end
	end
	table.insert(knots, { At = places[#places], Radius = thin or thick })
	local tone = (colour or Joinery.Wood) * (0.75 + 0.5 * Chance(own, 3, 5))
	Shapes.Tube(bench.Bark, knots, {
		Sides = if thick > 0.09 then 12 elseif thick > 0.03 then 7 else 5,
		Colour = tone,
		Close = true,
		Relief = if thick > 0.05
			then function(turn: number, along: number, knot: number): number
				return knots[knot].Radius * 0.35 * math.abs(math.noise(math.cos(turn * TAU) * 2 + own, along * 0.8, math.sin(turn * TAU) * 2))
			end
			else nil,
		Paint = function(): (number, number)
			return moss or 0, 0
		end,
	})
end

function Joinery.Rope(bench: Bench, from: Vector3, to: Vector3, sag: number, thick: number)
	local knots: { Shapes.Knot } = {}
	local steps = if sag > 0 then 14 else 3
	for step = 0, steps do
		local t = step / steps
		knots[step + 1] = { At = from:Lerp(to, t) - Vector3.yAxis * sag * 4 * t * (1 - t), Radius = thick }
	end
	Shapes.Tube(bench.Rope, knots, { Sides = 6 })
end

-- A piece of rope for a close look, from zero to one metre along -Z, to be drawn `long` metres long: three strands wind
-- round it, a whole number of turns to a piece, so that they go on from one piece to the next, and its ends are shut.
-- `tile` is the `Metres` of its material.
function Joinery.Cord(bench: Bench, thick: number, long: number, tile: number)
	local b = bench.Rope
	local first, sides = b.Count, 8
	Shapes.Tube(b, { { At = Vector3.zero, Radius = thick }, { At = -Vector3.zAxis, Radius = thick } }, { Sides = sides, Close = true })
	-- The picture of a rope has three strands across and four up. One goes round once in seven times the thickness.
	local strands = math.max(math.round(long * 3 / (thick * 7)), 1)
	for ring = 0, 1 do
		for step = 0, sides do
			local at = (first + ring * (sides + 1) + step) * 80 + 24
			buffer.writef32(b.Points, at, step / sides * tile)
			buffer.writef32(b.Points, at + 4, ring * strands / 4 * tile)
		end
	end
end

-- Turns of rope that tie two sticks at a place; `way` is the stick they go round.
function Joinery.Tie(bench: Bench, at: Vector3, way: Vector3, reach: number)
	local side = if math.abs(way.Unit.Y) > 0.9 then Vector3.xAxis else way:Cross(Vector3.yAxis).Unit
	local other = way.Unit:Cross(side)
	local knots: { Shapes.Knot } = {}
	for step = 0, 30 do
		local angle = step / 10 * TAU
		knots[step + 1] = { At = at + way.Unit * (step / 30 - 0.5) * reach * 1.3 + (side * math.cos(angle) + other * math.sin(angle)) * reach, Radius = 0.014 }
	end
	Shapes.Tube(bench.Rope, knots, { Sides = 5 })
end

-- A board: `size` is width, thickness and length along the frame's X, Y and Z. Its ends are sawn by eye.
function Joinery.Board(bench: Bench, at: CFrame, size: Vector3, colour: Vector3?)
	bench.Count += 1
	local own, b = bench.Count, bench.Board
	local tone = (colour or Vector3.one) * (0.7 + 0.6 * Chance(own, 1, 6))
	local strip = (own % 4) * 0.3 + 0.03
	local half = size * 0.5
	local rough = math.min(size.X, size.Z) * 0.1
	local corners: { Vector3 } = {}
	for index = 0, 7 do
		local place = Vector3.new(
			(bit32.band(index, 1) * 2 - 1) * (half.X - rough * 0.6 * Chance(own, index % 4, 7)),
			(bit32.band(bit32.rshift(index, 1), 1) * 2 - 1) * half.Y + (Chance(own, index, 8) - 0.5) * size.Y * 0.25,
			(bit32.rshift(index, 2) * 2 - 1) * (half.Z - rough * Chance(own, index // 4 * 2 + index % 2, 9))
		)
		corners[index + 1] = place
	end
	local function face(a: number, c: number, d: number, e: number, wide: number, long: number, shade: number)
		local normal = at:VectorToWorldSpace((corners[c] - corners[a]):Cross(corners[d] - corners[a]).Unit)
		local first = b.Count
		local shift = Chance(own, 2, 6) * 3
		for index, corner in { a, c, e, d } do
			local across, along = (index - 1) % 3 // 1, (index - 1) // 2
			local u = if index == 2 or index == 3 then 1 else 0
			Shapes.Point(b, at:PointToWorldSpace(corners[corner]), normal, strip + u * wide, shift + along * long + across * 0, tone)
			-- One end of some boards has moss in the corner.
			Shapes.Row(b, 0, if own % 4 == 0 and corners[corner].Z * (own % 8 - 2) > 0 then 0.75 else 0, shade, 0, 0)
		end
		Shapes.Triangle(b, first, first + 1, first + 2)
		Shapes.Triangle(b, first, first + 2, first + 3)
	end
	-- Corner numbers are 1 + x + 2y + 4z. Each face goes round counter-clockwise from outside.
	face(3, 7, 4, 8, 0.24, size.X, 0)
	face(1, 2, 5, 6, 0.24, size.Z, 0.5)
	face(1, 5, 3, 7, 0.1, size.Y, 0.15)
	face(2, 4, 6, 8, 0.1, size.Z, 0.15)
	face(1, 3, 2, 4, 0.08, size.X, 0.1)
	face(5, 6, 7, 8, 0.24, size.Y, 0.1)
end

export type Outline = { Vector2 }

-- Turns an outline round the frame's Y axis: X is metres out and Y metres up. `colour` may differ by height.
function Joinery.Turned(b: Shapes.Builder, at: CFrame, outline: Outline, sides: number, colour: (row: number, turn: number) -> Vector3)
	local first = b.Count
	for row, place in outline do
		local before, after = outline[math.max(row - 1, 1)], outline[math.min(row + 1, #outline)]
		local slope = after - before
		for step = 0, sides do
			local turn = (step % sides) / sides * TAU
			local way = Vector3.new(math.cos(turn), 0, math.sin(turn))
			local normal = way * slope.Y - Vector3.yAxis * slope.X
			local index = Shapes.Point(
				b,
				at:PointToWorldSpace((way * place.X + Vector3.yAxis * place.Y)),
				at:VectorToWorldSpace(if normal.Magnitude > 1e-4 then normal.Unit else Vector3.yAxis),
				step / sides * 0.8,
				place.Y,
				colour(row, step / sides)
			)
			if step == sides then
				Shapes.Weld(b, index, index - sides)
			end
		end
	end
	for row = 0, #outline - 2 do
		for step = 0, sides - 1 do
			local a = first + row * (sides + 1) + step
			local c = a + sides + 1
			Shapes.Triangle(b, a, c, a + 1)
			Shapes.Triangle(b, a + 1, c, c + 1)
		end
	end
end

function Joinery.Ball(bench: Bench, at: Vector3, radius: number, colour: Vector3, flat: number?)
	local outline = {}
	for row = 0, 7 do
		local up = (row / 7 - 0.5) * math.pi
		outline[row + 1] = Vector2.new(math.max(math.cos(up), 0.001) * radius, math.sin(up) * radius * (flat or 1))
	end
	Joinery.Turned(bench.Clay, CFrame.new(at), outline, 10, function(row)
		return colour * (0.75 + row * 0.05)
	end)
end

local JARS: { Outline } = {
	-- A round jug, a tall bottle, a wide pot.
	{ Vector2.new(0.001, 0), Vector2.new(0.1, 0.005), Vector2.new(0.17, 0.09), Vector2.new(0.18, 0.18), Vector2.new(0.13, 0.27), Vector2.new(0.055, 0.32), Vector2.new(0.05, 0.4), Vector2.new(0.066, 0.42), Vector2.new(0.04, 0.42), Vector2.new(0.001, 0.4) },
	{ Vector2.new(0.001, 0), Vector2.new(0.09, 0.004), Vector2.new(0.12, 0.1), Vector2.new(0.1, 0.22), Vector2.new(0.045, 0.36), Vector2.new(0.036, 0.54), Vector2.new(0.05, 0.56), Vector2.new(0.03, 0.57), Vector2.new(0.001, 0.56) },
	{ Vector2.new(0.001, 0), Vector2.new(0.12, 0.004), Vector2.new(0.19, 0.12), Vector2.new(0.17, 0.24), Vector2.new(0.13, 0.27), Vector2.new(0.15, 0.3), Vector2.new(0.1, 0.3), Vector2.new(0.001, 0.29) },
}

function Joinery.Jar(bench: Bench, at: CFrame, kind: number, size: number, colour: Vector3)
	local outline = {}
	for index, place in JARS[(kind - 1) % #JARS + 1] do
		outline[index] = place * size
	end
	Joinery.Turned(bench.Clay, at, outline, 16, function(row)
		return if row <= 2 then colour * 0.6 else colour * (0.8 + 0.04 * row)
	end)
	-- A cork, or a cloth tied over it.
	local top = outline[#outline].Y
	Joinery.Ball(bench, at:PointToWorldSpace(Vector3.new(0, top + 0.01 * size, 0)), 0.04 * size, Vector3.new(0.5, 0.35, 0.2), 0.8)
end

-- A barrel of staves with withy hoops, standing on `at`.
function Joinery.Barrel(bench: Bench, at: CFrame, radius: number, tall: number)
	local outline = {
		Vector2.new(0.001, 0.02), Vector2.new(radius * 0.8, 0.02), Vector2.new(radius * 0.82, 0), Vector2.new(radius * 0.95, tall * 0.25), Vector2.new(radius, tall * 0.5),
		Vector2.new(radius * 0.95, tall * 0.75), Vector2.new(radius * 0.82, tall), Vector2.new(radius * 0.74, tall), Vector2.new(radius * 0.73, tall - 0.04), Vector2.new(0.001, tall - 0.04),
	}
	local first = bench.Board.Count
	Joinery.Turned(bench.Board, at, outline, 28, function(row, turn)
		return Vector3.new(1, 0.86, 0.72) * (if row > 7 then 0.55 else 0.75 + 0.4 * Chance(math.floor(turn * 14), 3, 12))
	end)
	-- Staves run up the barrel: a board of the picture to every other side.
	for index = first, bench.Board.Count - 1 do
		local offset = index * 80
		buffer.writef32(bench.Board.Points, offset + 24, (index - first) % 29 * 0.15)
	end
	for _, up in { 0.12, 0.3, 0.72, 0.9 } do
		local reach = radius * (1.02 - 0.72 * (up - 0.5) ^ 2)
		local knots: { Shapes.Knot } = {}
		for step = 0, 20 do
			local angle = step / 20 * TAU
			knots[step + 1] = { At = at:PointToWorldSpace(Vector3.new(math.cos(angle) * reach, up * tall, math.sin(angle) * reach)), Radius = 0.016 }
		end
		Shapes.Tube(bench.Bark, knots, { Sides = 5, Colour = Joinery.Dark })
	end
end

-- A woven basket, its rim at `tall`.
function Joinery.Basket(bench: Bench, at: CFrame, radius: number, tall: number)
	for ring = 0, 6 do
		local up = ring / 6
		local reach = radius * (0.72 + 0.28 * up)
		local knots: { Shapes.Knot } = {}
		for step = 0, 24 do
			local angle = step / 24 * TAU
			knots[step + 1] = {
				At = at:PointToWorldSpace(Vector3.new(math.cos(angle) * (reach + 0.012 * math.cos(step * math.pi + ring * math.pi)), up * tall, math.sin(angle) * (reach + 0.012 * math.cos(step * math.pi + ring * math.pi)))),
				Radius = if ring == 6 then 0.026 else tall / 12,
			}
		end
		Shapes.Tube(bench.Bark, knots, { Sides = 5, Colour = Joinery.Wood * (0.9 + 0.12 * (ring % 3)) })
	end
	Joinery.Turned(bench.Bark, at, { Vector2.new(radius * 0.72, 0.02), Vector2.new(radius * 0.9, tall * 0.7), Vector2.new(0.001, tall * 0.7) }, 12, function()
		return Joinery.Dark * 0.5
	end)
end

-- A heap of round fruit over a place.
function Joinery.Fruit(bench: Bench, at: Vector3, count: number, spread: number, size: number, colour: Vector3)
	for index = 1, count do
		local angle, out = index * 2.39996, math.sqrt((index - 0.5) / count) * spread
		local tone = colour * (0.7 + 0.6 * Chance(index, count, 13))
		Joinery.Ball(bench, at + Vector3.new(math.cos(angle) * out, (1 - out / spread) * spread * 0.55, math.sin(angle) * out), size * (0.85 + 0.3 * Chance(index, count, 14)), tone, 0.88)
	end
end

local FLAGS = { Vector3.new(0.85, 0.07, 0.05), Vector3.new(1.35, 0.95, 0.28), Vector3.new(1.3, 1.35, 1.45), Vector3.new(0.12, 0.42, 0.32), Vector3.new(1.2, 0.34, 0.08) }

-- Flags on a string, as a bench of its own, so that the string can swing. Zero is at `from`.
function Joinery.Bunting(from: Vector3, to: Vector3, sag: number, seed: number): Bench
	local bench = Joinery.New()
	local way = to - from
	Joinery.Rope(bench, Vector3.zero, way, sag, 0.012)
	local count = math.max(math.round(way.Magnitude / 0.34), 3)
	local along = way.Unit
	local out = along:Cross(Vector3.yAxis).Unit
	for index = 1, count - 1 do
		local t = index / count
		local top = way * t - Vector3.yAxis * sag * 4 * t * (1 - t)
		local colour = FLAGS[(index + seed) % #FLAGS + 1] * (0.8 + 0.3 * Chance(seed, index, 15))
		local curl = (Chance(seed, index, 16) - 0.5) * 0.12
		for side = 1, -1, -2 do
			local first = bench.Cloth.Count
			for _, corner in { Vector2.new(-0.1, 0), Vector2.new(0.1, 0), Vector2.new(0.05, -0.14), Vector2.new(-0.05, -0.14), Vector2.new(0, -0.28) } do
				local bend = curl * (corner.Y / 0.28) ^ 2 + 0.015 * math.sin(corner.X * 30 + index)
				Shapes.Point(bench.Cloth, top + along * corner.X + Vector3.yAxis * corner.Y + out * (bend + side * 0.002), out * side, corner.X, corner.Y, colour)
			end
			local function triangle(a: number, c: number, d: number)
				if side > 0 then
					Shapes.Triangle(bench.Cloth, first + a, first + c, first + d)
				else
					Shapes.Triangle(bench.Cloth, first + a, first + d, first + c)
				end
			end
			triangle(0, 3, 2)
			triangle(0, 2, 1)
			triangle(3, 4, 2)
		end
	end
	return bench
end

-- Weathered boards. Moss below 0: none lies on them but where a corner is painted with it.
function Joinery.Planks(): Material
	return Nature.Material("Planks", { Metres = 1.2, Along = true, Moss = -0.45, Relief = 1.2, Tint = Color3.new(1.15, 1.1, 1.02) })
end

-- Makes the parts of a bench, one to a material, at a frame of the world.
function Joinery.Finish(bench: Bench, name: string, at: CFrame, parent: Instance): { MeshPart }
	local parts: { MeshPart } = {}
	local function add(kind: string, b: Shapes.Builder, smooth: boolean, material: Material, painted: boolean?)
		if b.Corners > 0 then
			table.insert(parts, Shapes.Part(`{name}{kind}`, (if painted then Paint.Finish else Shapes.Finish)(b, `{name}{kind}`, smooth), material, at, parent))
		end
	end
	add("Bark", bench.Bark, true, Nature.Material("BarkRedwood", { Metres = 0.7, Along = true, Moss = 0.06, Relief = 1, Tint = Color3.new(1, 1.05, 1) }))
	add("Board", bench.Board, false, Joinery.Planks())
	add("Rope", bench.Rope, true, Nature.Material("Rope", { Metres = 0.09, Along = true }))
	add("Clay", bench.Clay, true, Paint.Material({ Rough = 0.38, Grain = 60, Show = 0.14 }), true)
	add("Cloth", bench.Cloth, false, Paint.Material({ Rough = 0.85, Grain = 220, Show = 0.3 }), true)
	return parts
end

return Joinery
