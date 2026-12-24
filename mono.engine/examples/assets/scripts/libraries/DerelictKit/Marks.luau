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
	D = "000626444220 00|4",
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
	["0"] = "103041453616050110 1234|4",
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

-- A flat piece of paint with corners in order, turning left.
local function Paint(batch: Batch, ink: string, patch: Patch, points: { Vector2 }, high: number)
	local bag = Mesh.Bag(batch, ink)
	local first = bag.VertexCount
	for _, point in points do
		local place = batch.Frame * patch.At(point.X, point.Y, high)
		Mesh.Vertex(bag, place.Position, place.ZVector, point.X, point.Y, batch.Seed, 0, 0)
	end
	for corner = 1, #points - 2 do
		Mesh.Triangle(bag, first, first + corner, first + corner + 1)
	end
end

-- A line of paint `wide` across, square at its ends.
local function Line(batch: Batch, ink: string, patch: Patch, a: Vector2, b: Vector2, wide: number, high: number)
	local way = (b - a).Unit
	local half = way * wide / 2
	local side = Vector2.new(-way.Y, way.X) * wide / 2
	-- Pieces short enough for bent ground.
	local long = (b - a).Magnitude + wide
	local pieces = math.max(1, math.ceil(math.abs(b.X - a.X) / patch.Step))
	for piece = 0, pieces - 1 do
		local from = a - half + way * (long * piece / pieces)
		local to = a - half + way * (long * (piece + 1) / pieces)
		Paint(batch, ink, patch, { from - side, to - side, to + side, from + side }, high)
	end
end

export type TextOptions = {
	-- Letter height in metres.
	Height: number?,
	-- InkBlack, InkWhite, InkYellow, InkOrange or InkRed.
	Ink: string?,
	-- Stroke width as a share of the height, 0.13 unless said.
	Weight: number?,
	-- "Left" (the middle of the text otherwise) puts the start at u.
	From: string?,
	-- Metres above the ground, beside the paint's own.
	Lift: number?,
}

-- Paints a text with its middle at (u, v). Answers its width. About 11 tris a letter.
function Marks.Text(batch: Batch, patch: Patch, u: number, v: number, text: string, options: TextOptions?): number
	local choice: TextOptions = options or {}
	local height = choice.Height or 0.05
	local strokes, width = Marks.Strokes(text, height)
	local start = if choice.From == "Left" then u else u - width / 2
	local wide = height * (choice.Weight or 0.13)
	local high = Lift(height) + (choice.Lift or 0)
	for _, stroke in strokes do
		for index = 1, #stroke - 1 do
			local offset = Vector2.new(start, v - height / 2)
			Line(batch, choice.Ink or "InkBlack", patch, stroke[index] + offset, stroke[index + 1] + offset, wide, high)
		end
	end
	return width
end

-- A painted rectangle, for the ground of a label or a coloured band.
function Marks.Band(batch: Batch, ink: string, patch: Patch, u0: number, v0: number, u1: number, v1: number)
	local pieces = math.max(1, math.ceil((u1 - u0) / patch.Step))
	for piece = 0, pieces - 1 do
		local a, b = u0 + (u1 - u0) * piece / pieces, u0 + (u1 - u0) * (piece + 1) / pieces
		Paint(batch, ink, patch, { Vector2.new(a, v0), Vector2.new(b, v0), Vector2.new(b, v1), Vector2.new(a, v1) }, 0.0006 + (v1 - v0) * 0.001)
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
		}, Lift(tall))
	end
end

-- A warning triangle with its mark, `size` high, round (u, v). 14 tris.
function Marks.Warning(batch: Batch, ink: string, patch: Patch, u: number, v: number, size: number)
	local a = Vector2.new(u - size * 0.56, v - size * 0.45)
	local b = Vector2.new(u + size * 0.56, v - size * 0.45)
	local c = Vector2.new(u, v + size * 0.5)
	local wide, high = size * 0.09, Lift(size)
	Line(batch, ink, patch, a, b, wide, high)
	Line(batch, ink, patch, b, c, wide, high)
	Line(batch, ink, patch, c, a, wide, high)
	Line(batch, ink, patch, Vector2.new(u, v - size * 0.08), Vector2.new(u, v + size * 0.14), wide, high)
	Line(batch, ink, patch, Vector2.new(u, v - size * 0.26), Vector2.new(u, v - size * 0.25), wide, high)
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
	Paint(batch, ink, patch, { turned(-0.5, -0.12), turned(0.05, -0.12), turned(0.05, 0.12), turned(-0.5, 0.12) }, high)
	Paint(batch, ink, patch, { turned(0.05, -0.34), turned(0.5, 0), turned(0.05, 0.34) }, high)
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
		}, Lift(height) * 0.5)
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
