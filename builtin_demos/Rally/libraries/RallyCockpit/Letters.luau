--!strict
-- Letters for labels, tape and the display, drawn from strokes into one small sheet that holds distances instead of
-- ink, so they stay sharp at any size.

local Builder = require(script.Parent.Builder)
local Pace = require(script.Parent.Parent.RallyShared.Pace)

local Letters = {}

Letters.Columns, Letters.Rows = 8, 8
local WIDE, TALL = 40, 56 -- pixels of one cell
local REACH = 8 -- pixels from the middle of a stroke to nothing in the sheet
local LETTER = 420 -- microseconds that one costs, for `Pace`

-- Every stroke is a run of points on a field 4 wide and 6 high, bottom left first. The two hex digits of a point are
-- its place across and up, in halves: 0 to 8 and 0 to c.
local STROKES: { [string]: string } = {
	["0"] = "2060828a6c2c0a0220",
	["1"] = "1a4c40",
	["2"] = "0a2c6c8a870080",
	["3"] = "0a2c6c8a876636668482602002",
	["4"] = "6c0383 6c60",
	["5"] = "8c0c07678582602002",
	["6"] = "7c2c0a02206082856707",
	["7"] = "0c8c30",
	["8"] = "26080a2c6c8a8866260402206082846626",
	["9"] = "1060828a6c2c0a07255587",
	A = "004c80 2464",
	B = "0c006082846606 66888a6c0c",
	C = "8a6c2c0a02206082",
	D = "0c0050828a5c0c",
	E = "8c0c0080 0666",
	F = "8c0c00 0666",
	G = "8a6c2c0a022060828656",
	H = "0c00 8c80 0686",
	I = "4c40",
	J = "8c82602002",
	K = "0c00 8c05 2780",
	L = "0c0080",
	M = "000c478c80",
	N = "000c808c",
	O = "2060828a6c2c0a0220",
	P = "000c6c8a876505",
	Q = "2060828a6c2c0a0220 5380",
	R = "000c6c8a876606 4680",
	S = "8a6c2c0a08268482602002",
	T = "0c8c 4c40",
	U = "0c022060828c",
	V = "0c408c",
	W = "0c2047608c",
	X = "0c80 008c",
	Y = "0c468c 4640",
	Z = "0c8c0080",
	["-"] = "1676",
	["."] = "4041",
	["/"] = "007c",
	["+"] = "1676 4349",
	-- A few signs of the switch panel.
	["^"] = "004b8000", -- hazard
	["*"] = "2282 2585 2888 0c00", -- lamp
	["~"] = "0024446486 0428486c8a", -- demist
	["!"] = "4c44 4041",
	["#"] = "3c3a5a5c3c 460680464a", -- fan
	["_"] = "0080",
	-- What the notes need, as a hand with a marker writes it: strokes that overshoot, bowls that do not close. The lower case
	-- letter stands for its capital, and z i o q n for 2 1 0 4 9.
	b = "1c01 0b4c7a6716 1657841100",
	e = "1c01 0b8c 1667 0081",
	l = "2c0081",
	t = "0b8c 5c30",
	s = "7b3c092765734010",
	f = "2c00 1b8c 1667",
	r = "1c00 0b5c7a5716 3781",
	p = "1c00 0b5c8a6615",
	z = "0a2c6c7a560181",
	i = "294c30",
	o = "5c1a052060837a3c",
	q = "5c0484 6930",
	n = "7a4c1a285779 7b51",
}
local MARKER: { [string]: string } = { ["2"] = "z", ["1"] = "i", ["0"] = "o", ["4"] = "q", ["9"] = "n", ["."] = "." }
local ORDER = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-./+^*~!#_beltsfrpzioqn"

-- The digits and the capitals stand before all other signs. They are drawn with a pen, so their blunt turns are curves; the
-- corners of a 1, 4 or 7 stay corners.
local DRAWN = 36

local function Rounded(points: { Vector2 }): { Vector2 }
	for _ = 1, 2 do
		local count, out = #points, {}
		local closed = count > 3 and (points[1] - points[count]).Magnitude < 1e-3
		for index, here in points do
			local before = points[index - 1] or (if closed then points[count - 1] else nil)
			local after = points[index + 1] or (if closed then points[2] else nil)
			local into, away = if before then here - before else Vector2.zero, if after then after - here else Vector2.zero
			if into:Dot(away) > 0.2 * into.Magnitude * away.Magnitude then
				table.insert(out, here - into * 0.25)
				if index < count then
					table.insert(out, here + away * 0.25)
				end
			else
				table.insert(out, here)
			end
		end
		points = out
	end
	return points
end

local cellOf: { [string]: number } = {}
for index = 1, #ORDER do
	cellOf[ORDER:sub(index, index)] = index - 1
end

-- The corners of a letter's cell in the sheet, 0 to 1.
function Letters.Cell(letter: string): (Vector2, Vector2)
	local cell = cellOf[letter] or 0
	local column, row = cell % Letters.Columns, cell // Letters.Columns
	return Vector2.new(column / Letters.Columns, row / Letters.Rows),
		Vector2.new((column + 1) / Letters.Columns, (row + 1) / Letters.Rows)
end

-- Lays `text` flat on `place`, middle at its origin, letters `height` tall and read along +X.
function Letters.Write(builder: Builder.Builder, text: string, place: CFrame, height: number)
	-- A cell is the letter with a margin, as `Paint` lays it out.
	local tall = height * TALL / (TALL - 2 * REACH)
	local wide = tall * WIDE / TALL
	-- The strokes are bold, so letters closer than this run into each other.
	local step = height * 0.86
	for index = 1, #text do
		local letter = text:sub(index, index)
		if letter ~= " " then
			local from, to = Letters.Cell(letter)
			local x = (index - (#text + 1) / 2) * step
			builder:Card(place * CFrame.new(x, 0, 0), wide, tall, from, to)
		end
	end
end

-- One letter of a note by hand, the `index`th of its word: each leans and stands a little otherwise, all a little to the right.
function Letters.Note(builder: Builder.Builder, letter: string, index: number, place: CFrame, height: number)
	local sway, lift, tall = math.sin(index * 2.3 + 0.4), math.sin(index * 4.1 + 1), math.sin(index * 3.1 + 2)
	Letters.Write(builder, MARKER[letter] or letter:lower(), place * CFrame.new(0, height * 0.07 * lift, 0) * CFrame.Angles(0, 0, -0.13 + 0.10 * sway), height * (1.04 + 0.12 * tall))
end

-- Lowers `best`, a cell's squares of the distance to the nearest stroke, by the stroke between two points. It goes only where the
-- stroke reaches, as a curve is many short ones.
local function Stroke(best: { number }, from: Vector2, to: Vector2)
	local fromX, fromY, wayX, wayY = from.X, from.Y, to.X - from.X, to.Y - from.Y
	local long = math.max(wayX * wayX + wayY * wayY, 1e-6)
	local left, right = math.max(math.floor(math.min(from.X, to.X) - REACH), 0), math.min(math.ceil(math.max(from.X, to.X) + REACH), WIDE) - 1
	local top, bottom = math.max(math.floor(math.min(from.Y, to.Y) - REACH), 0), math.min(math.ceil(math.max(from.Y, to.Y) + REACH), TALL) - 1
	for y = top, bottom do
		for x = left, right do
			local dx, dy = x + 0.5 - fromX, y + 0.5 - fromY
			local share = math.clamp((dx * wayX + dy * wayY) / long, 0, 1)
			local gapX, gapY = dx - wayX * share, dy - wayY * share
			local square, place = gapX * gapX + gapY * gapY, y * WIDE + x + 1
			if square < best[place] then
				best[place] = square
			end
		end
	end
end

-- Draws the sheet. Red is 0.5 at the edge of a stroke of ordinary weight and goes up inside it.
function Letters.Sheet(parent: Instance): EditableImage
	local width, height = WIDE * Letters.Columns, TALL * Letters.Rows
	local pixels = buffer.create(width * height * 4)
	for index = 1, #ORDER do
		Pace.Spend(LETTER)
		local letter = ORDER:sub(index, index)
		local left, top = (index - 1) % Letters.Columns * WIDE, (index - 1) // Letters.Columns * TALL
		local best = table.create(WIDE * TALL, REACH * REACH)
		for run in STROKES[letter]:gmatch("%S+") do
			local points: { Vector2 } = {}
			for at = 1, #run - 1, 2 do
				local across, up = tonumber(run:sub(at, at), 16) :: number, tonumber(run:sub(at + 1, at + 1), 16) :: number
				table.insert(points, Vector2.new(REACH + across / 8 * (WIDE - 2 * REACH), TALL - REACH - up / 12 * (TALL - 2 * REACH)))
			end
			if index <= DRAWN then
				points = Rounded(points)
			end
			for at = 2, #points do
				Stroke(best, points[at - 1], points[at])
			end
		end
		for y = 0, TALL - 1 do
			for x = 0, WIDE - 1 do
				local value = math.floor((1 - math.sqrt(best[y * WIDE + x + 1]) / REACH) * 255 + 0.5)
				local at = ((top + y) * width + left + x) * 4
				buffer.writeu8(pixels, at, value)
				buffer.writeu8(pixels, at + 1, value)
				buffer.writeu8(pixels, at + 2, value)
				buffer.writeu8(pixels, at + 3, 255)
			end
		end
	end
	local image = Instance.new("EditableImage")
	image.Name = "CabinLetters"
	image.Parent = parent
	image:Resize(width, height)
	assert(image:FromBuffer(pixels), "the letters' sheet was refused")
	return image
end

return Letters
