--!strict
-- Letters for labels, tape and the display, drawn from strokes into one small sheet that holds distances instead of
-- ink, so they stay sharp at any size.

local Builder = require(script.Parent.Builder)
local Pace = require(script.Parent.Parent.RallyShared.Pace)

local Letters = {}

Letters.Columns, Letters.Rows = 8, 8
local WIDE, TALL = 40, 56 -- pixels of one cell
local REACH = 8 -- pixels from the middle of a stroke to nothing in the sheet
local LETTER = 650 -- microseconds that one costs, for `Pace`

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

-- Draws the sheet. Red is 0.5 at the edge of a stroke of ordinary weight and goes up inside it.
function Letters.Sheet(parent: Instance): EditableImage
	local width, height = WIDE * Letters.Columns, TALL * Letters.Rows
	local pixels = buffer.create(width * height * 4)
	for index = 1, #ORDER do
		Pace.Spend(LETTER)
		local letter = ORDER:sub(index, index)
		local left, top = (index - 1) % Letters.Columns * WIDE, (index - 1) // Letters.Columns * TALL
		local segments: { { number } } = {}
		for run in STROKES[letter]:gmatch("%S+") do
			local lastX, lastY = nil :: number?, nil :: number?
			for at = 1, #run - 1, 2 do
				local x = REACH + (tonumber(run:sub(at, at), 16) :: number) / 8 * (WIDE - 2 * REACH)
				local y = TALL - REACH - (tonumber(run:sub(at + 1, at + 1), 16) :: number) / 12 * (TALL - 2 * REACH)
				if lastX ~= nil and lastY ~= nil then
					table.insert(segments, { lastX, lastY, x - lastX, y - lastY, math.max((x - lastX) ^ 2 + (y - lastY) ^ 2, 1e-6) })
				end
				lastX, lastY = x, y
			end
		end
		for y = 0, TALL - 1 do
			for x = 0, WIDE - 1 do
				local best = REACH * REACH
				for _, line in segments do
					local dx, dy = x + 0.5 - line[1], y + 0.5 - line[2]
					local share = math.clamp((dx * line[3] + dy * line[4]) / line[5], 0, 1)
					local gapX, gapY = dx - line[3] * share, dy - line[4] * share
					local square = gapX * gapX + gapY * gapY
					if square < best then
						best = square
					end
				end
				local value = math.floor((1 - math.sqrt(best) / REACH) * 255 + 0.5)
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
