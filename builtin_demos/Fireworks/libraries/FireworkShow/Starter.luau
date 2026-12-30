--!strict
-- The show the demo opens with: a minute that shows each kind by itself, and a finale. It is
-- written in beats of its music, and every shell is lit so early that it bursts on its beat.

local Document = require(script.Parent.Document)
local Tracks = require(script.Parent.Tracks)

type Lookup = (id: string) -> { Lift: number }?

-- Racks nine metres apart in one line, from the left of who watches.
local LINE = {
	{ "L4", "SingleTube" }, { "L3", "SingleTube" }, { "L2", "Straight10" }, { "L1", "Fan5" }, { "Centre", "Triple30" },
	{ "R1", "Fan5" }, { "R2", "Straight10" }, { "R3", "SingleTube" }, { "R4", "SingleTube" },
}
local APART = 9
local MIDDLE = 5

-- Beat, number, place from the middle, lean.
type Row = { any }
local ROWS: { Row } = {
	{ 2, "FW-103", 0, 0 },
	-- One star into five, into twenty-five.
	{ 12, "FW-107", 0, 0 },
	{ 22, "FW-110", -1, -10 }, { 22, "FW-110", 1, 10 },
	{ 24, "FW-501", -3, 0 }, { 24, "FW-501", 3, 0 },
	{ 28, "FW-206", -2, -8 }, { 30, "FW-207", 2, 8 },
	{ 34, "FW-111", 0, 0 },
	{ 38, "FW-208", -2, -12 }, { 39, "FW-209", 2, 12 }, { 40, "FW-208", -1, -6 }, { 41, "FW-209", 1, 6 },
	{ 44, "FW-112", -1, -8 }, { 45, "FW-112", 1, 8 },
	-- The drums come in: colours in turn from the sides, and mines on the bar.
	{ 48, "FW-401", -2, 0 }, { 48, "FW-401", 2, 0 }, { 49, "FW-201", -3, -8 }, { 50, "FW-202", 3, 8 }, { 51, "FW-203", 0, 0 },
	{ 52, "FW-402", -2, 0 }, { 52, "FW-402", 2, 0 }, { 53, "FW-204", -1, -6 }, { 54, "FW-205", 1, 6 }, { 55, "FW-210", 0, 0 },
	{ 58, "FW-113", -1, -9 }, { 59, "FW-113", 1, 9 },
	{ 64, "FW-104", 0, 0 }, { 66, "FW-213", -2, -9 }, { 67, "FW-213", 2, 9 },
	{ 70, "FW-108", -1, -6 }, { 72, "FW-215", 1, 6 }, { 74, "FW-105", -2, -8 }, { 75, "FW-105", 2, 8 },
	{ 77, "FW-102", 0, 0 },
	-- Quiet before the end.
	{ 80, "FW-502", -4, 0 }, { 80, "FW-502", -2, 0 }, { 80, "FW-502", 2, 0 }, { 80, "FW-502", 4, 0 },
	{ 84, "FW-109", 0, 0 }, { 88, "FW-217", -1, -7 }, { 89, "FW-217", 1, 7 },
}

local function Finale(rows: { Row }, from: number)
	local function Put(beat: number, work: string, place: number, lean: number)
		table.insert(rows, { from + beat, work, place, lean })
	end
	local COMETS = { "FW-301", "FW-304", "FW-303", "FW-304", "FW-302" }
	-- Comets out of the grass, one after another from one side to the other.
	local function Sweep(beat: number, way: number)
		for at = -4, 4 do
			Put(beat + (at * way + 4) * 0.25, COMETS[(at + 4) % #COMETS + 1], at, at * 6)
		end
	end
	local function Mines(beat: number, work: string)
		for at = -4, 4, 2 do
			Put(beat, work, at, at * 2)
		end
	end
	Sweep(0, 1)
	Mines(2, "FW-114")
	local waves = { { "FW-101", "FW-103" }, { "FW-110", "FW-104" }, { "FW-112", "FW-107" }, { "FW-108", "FW-211" } }
	for wave, kinds in waves do
		local beat = 4 + (wave - 1) * 6
		Put(beat, kinds[1], -2, -11)
		Put(beat, kinds[1], 2, 11)
		Put(beat + 1, kinds[2], 0, 0)
		if wave == 1 then
			Put(beat + 2, "FW-215", -3, -9)
			Put(beat + 3, "FW-215", 3, 9)
		elseif wave == 2 then
			Sweep(beat + 2, -1)
		elseif wave == 3 then
			Mines(beat + 2, "FW-403")
			Put(beat + 4, "FW-214", -1, -6)
			Put(beat + 4.5, "FW-214", 1, 6)
		else
			Put(beat + 2, "FW-113", -3, -13)
			Put(beat + 2, "FW-113", 3, 13)
		end
	end
	Mines(27.5, "FW-404")
	Sweep(28, 1)
	for index = 0, 3 do
		Put(30 + index * 0.5, "FW-214", ({ -3, 3, -1, 1 })[index + 1], ({ -10, 10, -4, 4 })[index + 1])
	end
	-- The last chord: a curtain of gold that crackles.
	Put(40, "FW-216", 0, 0)
	for side = -1, 1, 2 do
		Put(36, "FW-109", side * 2, side * 9)
		Put(38, "FW-109", side * 4, side * 14)
		Put(40, "FW-216", side * 3, side * 12)
		Put(42, "FW-108", side * 1, side * 9)
	end
end

local Starter = {}

local function Line(show: Document.Show, stock: Document.Stock): Document.Show
	for index, row in LINE do
		show = Document.Apply(show, stock, { Op = "AddPlace", Name = row[1], X = (index - MIDDLE) * APART, Z = 0, Turn = 0, Rack = row[2] }) :: Document.Show
	end
	return show
end

-- The racks with nothing in them, to begin a show of one's own on.
function Starter.Empty(stock: Document.Stock): Document.Show
	return Line(Document.New("New Show"), stock)
end

-- `onlyFinale` leaves out the minute before it.
function Starter.Show(stock: Document.Stock, look: Lookup, onlyFinale: boolean): Document.Show
	local track = Tracks.List[1]
	local show = Line(Document.New("Night Field"), stock)
	local rows: { Row } = if onlyFinale then {} else table.clone(ROWS)
	Finale(rows, if onlyFinale then 2 else 96)
	show = Document.Apply(show, stock, {
		Op = "Head",
		Track = if onlyFinale then "" else track.Id,
		Bpm = track.Bpm,
		First = track.First,
		Seconds = if onlyFinale then 38 else 98,
	}) :: Document.Show
	local cues = {}
	for _, row in rows do
		local lift = (look(row[2]) :: { Lift: number }).Lift
		table.insert(cues, {
			Time = track.First + row[1] * 60 / track.Bpm - lift,
			Work = row[2],
			Place = show.Places[MIDDLE + row[3]].Id,
			Lean = row[4],
		})
	end
	local made, why = Document.Apply(show, stock, { Op = "Add", Cues = cues })
	return assert(made, why)
end

-- One work again and again, straight up from the middle rack, for a picture or a measurement.
function Starter.Only(stock: Document.Stock, work: string, every: number): Document.Show
	local show = Line(Document.New("One Shell"), stock)
	show = Document.Apply(show, stock, { Op = "Head", Seconds = every }) :: Document.Show
	return Document.Apply(show, stock, { Op = "Add", Cues = { { Time = 0.3, Work = work, Place = show.Places[MIDDLE].Id } } }) :: Document.Show
end

return Starter
