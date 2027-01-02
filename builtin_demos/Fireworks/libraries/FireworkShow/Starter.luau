--!strict
-- The short show: a minute that shows each kind by itself, and a finale. The end to end test
-- reads its first shells.

local Document = require(script.Parent.Document)
local Score = require(script.Parent.Score)

-- Racks nine metres apart in one line, from the left of who watches.
local LINE: Score.Line = {
	{ "L4", "SingleTube" }, { "L3", "SingleTube" }, { "L2", "Straight10" }, { "L1", "Fan5" }, { "Centre", "Triple30" },
	{ "R1", "Fan5" }, { "R2", "Straight10" }, { "R3", "SingleTube" }, { "R4", "SingleTube" },
}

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

local COMETS = { "FW-301", "FW-304", "FW-303", "FW-304", "FW-302" }
local function Finale(score: Score.Score, from: number)
	-- Comets out of the grass, one after another from one side to the other.
	local function Sweep(beat: number, way: number)
		score.Run(from + beat, COMETS, way, 0.25, 4, 6)
	end
	local function Mines(beat: number, work: string)
		score.Wall(from + beat, work, 4, 2, 2)
	end
	Sweep(0, 1)
	Mines(2, "FW-114")
	local waves = { { "FW-101", "FW-103" }, { "FW-110", "FW-104" }, { "FW-112", "FW-107" }, { "FW-108", "FW-211" } }
	for wave, kinds in waves do
		local beat = 4 + (wave - 1) * 6
		score.Pair(from + beat, kinds[1], 2, 11)
		score.Put(from + beat + 1, kinds[2], 0)
		if wave == 1 then
			score.Pair(from + beat + 2, "FW-215", 3, 9, 1)
		elseif wave == 2 then
			Sweep(beat + 2, -1)
		elseif wave == 3 then
			Mines(beat + 2, "FW-403")
			score.Pair(from + beat + 4, "FW-214", 1, 6, 0.5)
		else
			score.Pair(from + beat + 2, "FW-113", 3, 13)
		end
	end
	Mines(27.5, "FW-404")
	Sweep(28, 1)
	score.Pair(from + 30, "FW-214", 3, 10, 0.5)
	score.Pair(from + 31, "FW-214", 1, 4, 0.5)
	-- The last chord: a curtain of gold that crackles.
	score.Put(from + 40, "FW-216", 0)
	score.Pair(from + 36, "FW-109", 2, 9)
	score.Pair(from + 38, "FW-109", 4, 14)
	score.Pair(from + 40, "FW-216", 3, 12)
	score.Pair(from + 42, "FW-108", 1, 9)
end

local Starter = {}

-- The racks with nothing in them, to begin a show of one's own on.
function Starter.Empty(stock: Document.Stock): Document.Show
	return Score.Stand(stock, "New Show", LINE)
end

-- `onlyFinale` leaves out the minute before it, and the music.
function Starter.Show(stock: Document.Stock, look: Score.Lookup, onlyFinale: boolean?): Document.Show
	local score = Score.New(stock, look, LINE)
	for _, row in if onlyFinale then {} else ROWS do
		score.Put(row[1], row[2], row[3], row[4])
	end
	Finale(score, if onlyFinale then 2 else 96)
	local show = score.Show("Night Field", "Overture", if onlyFinale then 38 else 98)
	return if onlyFinale then Document.Apply(show, stock, { Op = "Head", Track = "" }) :: Document.Show else show
end

-- One work again and again, straight up from the middle rack, for a picture or a measurement.
function Starter.Only(stock: Document.Stock, work: string, every: number): Document.Show
	local show = Score.Stand(stock, "One Shell", LINE)
	show = Document.Apply(show, stock, { Op = "Head", Seconds = every }) :: Document.Show
	return Document.Apply(show, stock, { Op = "Add", Cues = { { Time = 0.3, Work = work, Place = show.Places[(#LINE + 1) // 2].Id } } }) :: Document.Show
end

return Starter
