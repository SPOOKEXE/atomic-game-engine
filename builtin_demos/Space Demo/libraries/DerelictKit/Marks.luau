--!strict
--!native
-- Lettering, signs and marks, laid on a patch as thin paint in the batch, so a wall of
-- labels costs one draw for each colour of paint. The letters are our own.

local Mesh = require(script.Parent.Mesh)
local Shapes = require(script.Parent.Shapes)
type Batch = Mesh.Batch
type Patch = Shapes.Patch

local Marks = {}

-- Each letter is strokes on a grid 4 wide and 6 high from the lower left; a stroke is
-- pairs of digits, strokes are parted by spaces. The number after | is the letter's width.
local LETTERS: { [string]: string } = {
	A = "000416364440 0242|4",
	B = "00063645443303 3342413000|4",
	C = "4536160501103041|4",
	D = "00063645413000|4",
	E = "46060040 0333|4",
	F = "000646 0333|4",
	G = "45361605011030414323|4",
	H = "0006 4046 0343|4",
	I = "0006|0",
	J = "4641301001|4",
	K = "0006 0246 1340|4",
	L = "060040|4",
	M = "0006234640|4",
	N = "00064046|4",
	O = "103041453616050110|4",
	P = "0006364544331303|4",
	Q = "103041453616050110 2240|4",
	R = "0006364544331303 2340|4",
	S = "453616050413334241301001|4",
	T = "0646 2620|4",
	U = "060110304146|4",
	V = "062046|4",
	W = "0610243046|4",
	X = "0046 0640|4",
	Y = "062346 2320|4",
	Z = "06460040|4",
	["0"] = "103041453616050110|4",
	["1"] = "052620 1030|3",
	["2"] = "05163645440040|4",
	["3"] = "0516364544334241301001 1333|4",
	["4"] = "30360242|4",
	["5"] = "460603334241301001|4",
	["6"] = "4536160501103041423303|4",
	["7"] = "064620|4",
	["8"] = "13040516364544331302011030414233|4",
	["9"] = "0110304145361605041343|4",
	["-"] = "0333|3",
	["/"] = "0046|4",
	["."] = "0001|0",
	[":"] = "0102 0405|0",
	["!"] = "0001 0206|0",
	["+"] = "0343 2521|4",
	["%"] = "0046 0506 4140|4",
	["("] = "26150120|2",
	[")"] = "06151100|1",
	["<"] = "461340|4",
	[">"] = "064300|4",
	["_"] = "0040|4",
	["'"] = "0605|0",
	[" "] = "|2",
}

export type Stroke = { Vector2 }
local glyphs: { [string]: { Strokes: { Stroke }, Width: number } } = {}
for letter, text in LETTERS do
	local parts = string.split(text, "|")
	local strokes: { Stroke } = {}
	for _, digits in string.split(parts[1], " ") do
		local line: Stroke = {}
		for index = 1, #digits - 1, 2 do
			local x = tonumber(string.sub(digits, index, index)) :: number
			local y = tonumber(string.sub(digits, index + 1, index + 1)) :: number
			table.insert(line, Vector2.new(x, y))
		end
		if #line > 1 then
			table.insert(strokes, line)
		end
	end
	glyphs[letter] = { Strokes = strokes, Width = tonumber(parts[2]) :: number }
end

-- The strokes of a text, letters `height` high, and how wide it is. Letters it does not
-- know leave a gap. The origin is the lower left.
function Marks.Strokes(text: string, height: number): ({ Stroke }, number)
	local grid = height / 6
	local x = 0
	local lines: { Stroke } = {}
	for index = 1, #text do
		local glyph = glyphs[string.upper(string.sub(text, index, index))] or glyphs[" "]
		for _, stroke in glyph.Strokes do
			local line: Stroke = {}
			for _, point in stroke do
				table.insert(line, Vector2.new((x + point.X) * grid, point.Y * grid))
			end
			table.insert(lines, line)
		end
		x += glyph.Width + 1.9
	end
	return lines, math.max(x - 1.9, 0) * grid
end

-- How far paint stands off its ground, so that it does not flicker into it: a little more
-- for big letters, which are seen from far away.
local function Lift(size: number): number
	return 0.0008 + size * 0.006
end

-- A flat piece of paint with corners in order, turning left. `tall` is the height of the mark it
-- belongs to: the ink flakes only where that is many pixels.
local function Paint(batch: Batch, ink: string, patch: Patch, points: { Vector2 }, high: number, tall: number)
	local bag = Mesh.Bag(batch, ink)
	local first = bag.VertexCount
	for _, point in points do
		local place = batch.Frame * patch.At(point.X, point.Y, high)
		Mesh.Vertex(bag, place.Position, place.ZVector, point.X, point.Y, batch.Seed, tall, 0)
	end
	for corner = 1, #points - 2 do
		Mesh.Triangle(bag, first, first + corner, first + corner + 1)
	end
end

-- The part of a shape with corners in order where `at` along `way` is not past `limit`.
local function Cut(points: { Vector2 }, way: Vector2, limit: number): { Vector2 }
	local kept: { Vector2 } = {}
	for index, point in points do
		local after = points[index % #points + 1]
		local here, there = point:Dot(way) - limit, after:Dot(way) - limit
		if here <= 0 then
			table.insert(kept, point)
		end
		if (here < 0 and there > 0) or (here > 0 and there < 0) then
			table.insert(kept, point:Lerp(after, here / (here - there)))
		end
	end
	return kept
end

-- A flat shape in pieces short enough for bent ground.
local function Bent(batch: Batch, ink: string, patch: Patch, points: { Vector2 }, high: number, tall: number)
	local low = points[1].X
	local top = low
	for _, point in points do
		low = math.min(low, point.X)
		top = math.max(top, point.X)
	end
	local pieces = math.max(1, math.ceil((top - low) / patch.Step))
	if pieces == 1 then
		Paint(batch, ink, patch, points, high, tall)
		return
	end
	for piece = 0, pieces - 1 do
		local from, to = low + (top - low) * piece / pieces, low + (top - low) * (piece + 1) / pieces
		local part = Cut(Cut(points, Vector2.xAxis, to), -Vector2.xAxis, -from)
		if #part > 2 then
			Paint(batch, ink, patch, part, high, tall)
		end
	end
end

-- Takes the gentle corners of a line down to half their turn, so that an O is round and an E stays square.
local function Rounded(line: Stroke, closed: boolean): Stroke
	local count = if closed then #line - 1 else #line
	local round: Stroke = {}
	for index = 1, count do
		local here = line[index]
		local before = if index > 1 then line[index - 1] elseif closed then line[count] else nil
		local after = if index < count then line[index + 1] elseif closed then line[1] else nil
		if before == nil or after == nil or (here - before).Unit:Dot((after - here).Unit) < 0.6 then
			table.insert(round, here)
			continue
		end
		local back, on = before - here, after - here
		table.insert(round, here + back.Unit * math.min(0.35, back.Magnitude * 0.4))
		table.insert(round, here + on.Unit * math.min(0.35, on.Magnitude * 0.4))
	end
	if closed then
		table.insert(round, round[1])
	end
	return round
end

-- The solid shape of a line `wide` across: one piece for each step of it, joined without a gap or a
-- bump. Loose ends are square, and a point such as that of a V runs on until `low` and `high` cut it flat.
local function Solid(line: Stroke, wide: number, low: Vector2, high: Vector2): { { Vector2 } }
	local half, count = wide / 2, #line
	local closed = count > 2 and (line[1] - line[count]).Magnitude < 1e-6
	local lefts: { Vector2 }, rights: { Vector2 } = {}, {}
	for index = 1, count do
		local here = line[index]
		local before = if index > 1 then line[index - 1] elseif closed then line[count - 1] else nil
		local after = if index < count then line[index + 1] elseif closed then line[2] else nil
		if before ~= nil and after ~= nil then
			local a, b = (here - before).Unit, (after - here).Unit
			local middle = Vector2.new(-a.Y - b.Y, a.X + b.X).Unit
			local reach = middle * half / math.max(middle:Dot(Vector2.new(-a.Y, a.X)), 0.2)
			lefts[index], rights[index] = here + reach, here - reach
			continue
		end
		local way = if after ~= nil then (after - here).Unit else (here - (before :: Vector2)).Unit
		local out = if after ~= nil then -way else way
		-- A slanted end that meets another stroke stops there; one at the rim runs on and is cut.
		local slanted = math.abs(way.X) > 0.01 and math.abs(way.Y) > 0.01
		local rim = here.Y - half < low.Y + 1e-3 or here.Y + half > high.Y - 1e-3 or here.X - half < low.X + 1e-3
		local tip = here + out * (if not slanted then half elseif rim then wide * 1.5 else 0)
		local side = Vector2.new(-way.Y, way.X) * half
		lefts[index], rights[index] = tip + side, tip - side
	end
	local shapes: { { Vector2 } } = {}
	for index = 1, count - 1 do
		local shape = { rights[index], rights[index + 1], lefts[index + 1], lefts[index] }
		shape = Cut(Cut(shape, Vector2.xAxis, high.X), -Vector2.xAxis, -low.X)
		shape = Cut(Cut(shape, Vector2.yAxis, high.Y), -Vector2.yAxis, -low.Y)
		if #shape > 2 then
			table.insert(shapes, shape)
		end
	end
	return shapes
end

-- The solid letters made so far, by letter and weight, on the grid of the strokes.
local letters: { [string]: { { Vector2 } } } = {}
local function Letter(letter: string, weight: number, round: boolean): { { Vector2 } }
	local key = `{letter}{weight}{round}`
	local ready = letters[key]
	if ready ~= nil then
		return ready
	end
	local glyph = glyphs[letter]
	local wide = weight * 6
	local low = Vector2.new(-wide / 2, -wide / 2)
	local high = Vector2.new(glyph.Width + wide / 2, 6 + wide / 2)
	local shapes: { { Vector2 } } = {}
	for _, stroke in glyph.Strokes do
		local closed = #stroke > 2 and stroke[1] == stroke[#stroke]
		table.move(Solid(if round then Rounded(stroke, closed) else stroke, wide, low, high), 1, 32, #shapes + 1, shapes)
	end
	letters[key] = shapes
	return shapes
end

export type TextOptions = {
	-- Letter height in metres.
	Height: number?,
	-- InkBlack, InkWhite, InkYellow, InkOrange or InkRed.
	Ink: string?,
	-- Stroke width as a share of the height, 0.19 unless said and never under 0.17: a thinner stroke
	-- is less than a pixel of the film in most shots, and breaks up.
	Weight: number?,
	-- "Left" (the middle of the text otherwise) puts the start at u.
	From: string?,
	-- Metres above the ground, beside the paint's own.
	Lift: number?,
}

-- Paints a text with its middle at (u, v), in a plain solid type. Answers its width. About 13 tris
-- a letter, and twice that from 4 cm up, where round letters are rounder.
function Marks.Text(batch: Batch, patch: Patch, u: number, v: number, text: string, options: TextOptions?): number
	local choice: TextOptions = options or {}
	local height = choice.Height or 0.05
	local _, width = Marks.Strokes(text, height)
	local start = if choice.From == "Left" then u else u - width / 2
	-- The smallest texts are heavier, as on real labels.
	local weight = math.max(choice.Weight or (if height < 0.03 then 0.21 else 0.19), 0.17)
	local high = Lift(height) + (choice.Lift or 0)
	local grid = height / 6
	local x = 0
	for index = 1, #text do
		local letter = string.upper(string.sub(text, index, index))
		if glyphs[letter] == nil then
			letter = " "
		end
		local corner = Vector2.new(start + x * grid, v - height / 2)
		for _, shape in Letter(letter, weight, height >= 0.04 and batch.Detail >= 0.5) do
			local points: { Vector2 } = {}
			for at, point in shape do
				points[at] = corner + point * grid
			end
			Bent(batch, choice.Ink or "InkBlack", patch, points, high, height)
		end
		x += glyphs[letter].Width + 1.9
	end
	return width
end

-- A painted rectangle, for the ground of a label or a coloured band.
function Marks.Band(batch: Batch, ink: string, patch: Patch, u0: number, v0: number, u1: number, v1: number)
	local pieces = math.max(1, math.ceil((u1 - u0) / patch.Step))
	for piece = 0, pieces - 1 do
		local a, b = u0 + (u1 - u0) * piece / pieces, u0 + (u1 - u0) * (piece + 1) / pieces
		Paint(batch, ink, patch, { Vector2.new(a, v0), Vector2.new(b, v0), Vector2.new(b, v1), Vector2.new(a, v1) }, 0.0006 + (v1 - v0) * 0.001, v1 - v0)
	end
end

-- Leaning stripes in a band, as on the edge of a hatch. 2 tris a stripe.
function Marks.Stripes(batch: Batch, ink: string, patch: Patch, u0: number, v0: number, u1: number, v1: number)
	local tall = v1 - v0
	local count = math.max(2, math.floor((u1 - u0 - tall) / (tall * 1.1)))
	local step = (u1 - u0 - tall) / count
	for stripe = 0, count - 1 do
		local u = u0 + stripe * step
		Paint(batch, ink, patch, {
			Vector2.new(u, v0),
			Vector2.new(u + step * 0.5, v0),
			Vector2.new(u + step * 0.5 + tall, v1),
			Vector2.new(u + tall, v1),
		}, Lift(tall), tall)
	end
end

-- A warning triangle with its mark, `size` high, round (u, v). 14 tris.
function Marks.Warning(batch: Batch, ink: string, patch: Patch, u: number, v: number, size: number)
	local a = Vector2.new(u - size * 0.56, v - size * 0.45)
	local b = Vector2.new(u + size * 0.56, v - size * 0.45)
	local c = Vector2.new(u, v + size * 0.5)
	local wide, high = size * 0.11, Lift(size)
	local far = Vector2.one * size
	local lines: { Stroke } = {
		{ a, b, c, a },
		{ Vector2.new(u, v - size * 0.08), Vector2.new(u, v + size * 0.13) },
		{ Vector2.new(u, v - size * 0.26), Vector2.new(u, v - size * 0.25) },
	}
	for _, line in lines do
		for _, shape in Solid(line, wide, c - far * 2, c + far * 2) do
			Bent(batch, ink, patch, shape, high, size)
		end
	end
end

-- An arrow `size` long round (u, v), pointing `degrees` left of +u. 3 tris.
function Marks.Arrow(batch: Batch, ink: string, patch: Patch, u: number, v: number, size: number, degrees: number?)
	local angle = math.rad(degrees or 0)
	local function turned(x: number, y: number): Vector2
		return Vector2.new(
			u + (x * math.cos(angle) - y * math.sin(angle)) * size,
			v + (x * math.sin(angle) + y * math.cos(angle)) * size
		)
	end
	local high = Lift(size)
	Paint(batch, ink, patch, { turned(-0.5, -0.12), turned(0.05, -0.12), turned(0.05, 0.12), turned(-0.5, 0.12) }, high, size)
	Paint(batch, ink, patch, { turned(0.05, -0.34), turned(0.5, 0), turned(0.05, 0.34) }, high, size)
end

-- A bar code from (u, v) to the right, `width` by `height`. 2 tris a bar, about 30 bars.
function Marks.Barcode(batch: Batch, ink: string, patch: Patch, u: number, v: number, width: number, height: number)
	local at, unit = 0, width / 90
	while at < width - unit * 4 do
		local wide = unit * batch.Random:NextInteger(1, 3)
		Paint(batch, ink, patch, {
			Vector2.new(u + at, v),
			Vector2.new(u + at + wide, v),
			Vector2.new(u + at + wide, v + height),
			Vector2.new(u + at, v + height),
		}, Lift(height) * 0.5, height)
		at += wide + unit * batch.Random:NextInteger(1, 3)
	end
end

-- A metal plate with rivets, a title, a line of numbers and a bar code, its middle at
-- (u, v). About 470 tris.
function Marks.SerialPlate(batch: Batch, patch: Patch, u: number, v: number, width: number, title: string, number: string)
	local height = width * 0.42
	local thick = width * 0.02
	Mesh.Piece(batch)
	Shapes.Plate(batch, "Aluminium", patch, u - width / 2, v - height / 2, u + width / 2, v + height / 2, thick)
	for _, x in { -0.45, 0.45 } do
		Shapes.Screw(batch, "Metal", patch.At(u + x * width, v, thick), width * 0.02)
	end
	local _, long = Marks.Strokes(title, 1)
	local _, longer = Marks.Strokes(number, 0.75)
	local letter = math.min(width * 0.085, width * 0.78 / math.max(long, longer))
	Marks.Text(batch, patch, u - width * 0.38, v + height * 0.24, title, { Height = letter, From = "Left", Lift = thick })
	Marks.Text(batch, patch, u - width * 0.38, v - height * 0.02, number, { Height = letter * 0.75, From = "Left", Lift = thick })
	local raised: Patch = {
		Width = patch.Width,
		Height = patch.Height,
		Step = patch.Step,
		At = function(x: number, y: number, h: number): CFrame
			return patch.At(x, y, h + thick)
		end,
	}
	Marks.Barcode(batch, "InkBlack", raised, u - width * 0.38, v - height * 0.36, width * 0.5, height * 0.18)
end

export type LabelOptions = {
	Height: number?,
	Ink: string?,
	-- A plate of this surface under the text; none unless said.
	Plate: string?,
	-- A painted band of this ink under the text; none unless said.
	Band: string?,
}

-- One line of text round (u, v), on a small plate or a painted band if asked.
function Marks.Label(batch: Batch, patch: Patch, u: number, v: number, text: string, options: LabelOptions?)
	local choice: LabelOptions = options or {}
	local height = choice.Height or 0.05
	local _, width = Marks.Strokes(text, height)
	local half, tall = width / 2 + height * 0.8, height * 0.95
	local lift = 0
	Mesh.Piece(batch)
	if choice.Plate ~= nil then
		lift = height * 0.14
		Shapes.Plate(batch, choice.Plate, patch, u - half, v - tall, u + half, v + tall, lift)
	elseif choice.Band ~= nil then
		Marks.Band(batch, choice.Band, patch, u - half, v - tall, u + half, v + tall)
	end
	Marks.Text(batch, patch, u, v, text, { Height = height, Ink = choice.Ink or (if choice.Plate == "Black" then "InkWhite" else "InkBlack"), Lift = lift })
end

return Marks
