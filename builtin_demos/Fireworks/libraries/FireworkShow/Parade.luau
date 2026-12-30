--!strict
-- The long show: three minutes in seven acts, written to `source/music/parade.py`. Every act has
-- one idea, so that none looks like the one before it, and the largest shells are kept for the
-- gold and for the end. The numbers are those of `Catalogue.luau`.

local Document = require(script.Parent.Document)
local Score = require(script.Parent.Score)

-- Eleven racks, one of each kind there is among them. The wings are for cakes and for salutes.
local LINE: Score.Line = {
	{ "Wing L", "CompactV10" }, { "L4", "Straight10" }, { "L3", "Fan5" }, { "L2", "Straight10" }, { "L1", "Fan5" },
	{ "Centre", "Triple30" },
	{ "R1", "Fan5" }, { "R2", "Straight10" }, { "R3", "Fan5" }, { "R4", "Straight10" }, { "Wing R", "CompactV10" },
}
-- The first beat of each act. A bar has four.
local DUSK, COLOURS, DANCE, GOLD, STORM, HUSH, FINALE, CHORD = 0, 32, 96, 144, 192, 240, 256, 328
local SECONDS = 188

local BRIGHT = { "FW-301", "FW-303", "FW-302", "FW-304" }
local WHITE = { "FW-304" }
local GILT = { "FW-106" }

-- Few and slow: gold and silver, one thing at a time.
local function Dusk(score: Score.Score, from: number)
	score.Put(from + 4, "FW-103", 0)
	score.Pair(from + 8, "FW-304", 4, -14)
	score.Pair(from + 9, "FW-304", 3, -10)
	score.Pair(from + 10, "FW-304", 2, -6)
	score.Put(from + 12, "FW-109", 0)
	score.Pair(from + 14, "FW-601", 4, 0)
	score.Pair(from + 16, "FW-217", 2, 9)
	score.Put(from + 20, "FW-111", 0)
	score.Pair(from + 22, "FW-110", 2, 12, 1)
	score.Pair(from + 26, "FW-213", 1, 9, 1)
	-- In from both ends, up to the first bar with drums.
	for step = 0, 4 do
		score.Pair(from + 29.5 + step * 0.5, "FW-106", 5 - step, -4)
	end
end

-- One side asks and the other answers, first with single balls and then with all of it.
local function Colours(score: Score.Score, from: number)
	local calls = {
		{ "FW-201", "FW-202", "FW-206" }, { "FW-204", "FW-205", "FW-103" }, { "FW-203", "FW-201", "FW-207" }, { "FW-202", "FW-204", "FW-210" },
		{ "FW-205", "FW-203", "FW-206" }, { "FW-201", "FW-202", "FW-211" }, { "FW-204", "FW-201", "FW-207" }, { "FW-203", "FW-205", "FW-104" },
	}
	for bar, call in calls do
		local beat = from + (bar - 1) * 4
		score.Pair(beat, if bar % 2 == 1 then "FW-401" else "FW-402", 2 + bar % 2, 4)
		score.Put(beat + 1, call[1], -3, -12)
		score.Put(beat + 2, call[2], 3, 12)
		score.Put(beat + 3, call[3], 0)
	end
	local answers = { "FW-210", "FW-107", "FW-211", "FW-206", "FW-213", "FW-105", "FW-207" }
	for bar, middle in answers do
		local beat = from + 32 + (bar - 1) * 4
		score.Put(beat, "FW-208", -3, -13)
		score.Put(beat, "FW-209", 3, 13)
		score.Wall(beat, if bar % 2 == 1 then "FW-403" else "FW-402", 4, 4, 3)
		score.Put(beat + 1, middle, 0)
		score.Pair(beat + 2, if bar % 2 == 1 then "FW-204" else "FW-202", 1, 16)
		-- The five tubes of a fan, one after another.
		for step = 0, 4 do
			score.Put(beat + 2 + step * 0.25, BRIGHT[bar % 4 + 1], -3, (step - 2) * 11)
			score.Put(beat + 3 + step * 0.25, BRIGHT[bar % 4 + 1], 3, (2 - step) * 11)
		end
	end
	score.Run(from + 60, WHITE, 1, 0.2, 5, 4)
	score.Run(from + 62, WHITE, -1, 0.2, 5, 4)
end

-- What runs along the ground keeps step with the plucked notes, and small things crackle above.
local function Dance(score: Score.Score, from: number)
	local above = { "FW-215", "FW-212", "FW-108", "FW-213", "FW-215", "FW-218", "FW-108", "FW-212" }
	local middle = { "FW-207", "FW-110", "FW-206", "FW-103", "FW-210", "FW-211", "FW-110", "FW-113" }
	score.Pair(from, "FW-602", 5, -6)
	for bar, work in above do
		local beat, way = from + (bar - 1) * 4, if bar % 2 == 1 then 1 else -1
		for step = 0, 7 do
			local place = (step - 3.5) * way
			local rack = if place > 0 then math.ceil(place) else math.floor(place)
			score.Put(beat + step / 2, BRIGHT[(step + bar) % 4 + 1], rack, place * 5)
		end
		score.Put(beat + 1, work, -way * 4, -way * 11)
		score.Put(beat + 2, middle[bar], 0, way * 3)
		score.Put(beat + 3, work, way * 4, way * 11)
	end
	score.Pair(from + 20, "FW-602", 5, -6)
	local steps = { "FW-401", "FW-403", "FW-402", "FW-404" }
	for bar = 0, 2 do
		for step = 0, 3 do
			score.Pair(from + 32 + bar * 4 + step, steps[step + 1], if bar % 2 == 0 then step + 1 else 4 - step, 5)
		end
		score.Put(from + 34 + bar * 4, "FW-215", 0)
		score.Pair(from + 33 + bar * 4, ({ "FW-209", "FW-208", "FW-103" })[bar + 1], 4, 10)
	end
	score.Wall(from + 44, "FW-114", 4, 2, 3)
	score.Run(from + 45, GILT, 1, 0.25, 5, 3)
end

-- Half as fast. Willows and crowns hang over fountains until the next ones open behind them.
local function Gold(score: Score.Score, from: number)
	score.Wall(from, "FW-502", 4, 2, 0)
	score.Put(from, "FW-216", 0)
	score.Pair(from + 6, "FW-109", 2, 14)
	score.Put(from + 12, "FW-107", 0)
	score.Pair(from + 16, "FW-216", 3, 12)
	score.Put(from + 16, "FW-111", 0)
	score.Wall(from + 18, "FW-502", 4, 2, 0)
	score.Pair(from + 22, "FW-217", 1, 9, 1)
	score.Pair(from + 26, "FW-109", 4, 10)
	score.Put(from + 28, "FW-109", 0)
	score.Pair(from + 32, "FW-216", 2, 9)
	score.Pair(from + 36, "FW-112", 3, 12, 1)
	score.Put(from + 38, "FW-112", 0)
	score.Pair(from + 40, "FW-111", 2, 10)
	score.Wall(from + 44, "FW-106", 4, 2, 5)
end

-- Red, white and loud. Salutes fall on the drums.
local function Storm(score: Score.Score, from: number)
	score.Pair(from, "FW-602", 5, 0)
	for bar = 0, 10 do
		local beat = from + bar * 4
		if bar % 2 == 0 then
			score.Wall(beat, "FW-404", 4, 2, 4)
			score.Pair(beat, "FW-214", 4, 12)
			score.Pair(beat + 1.5, "FW-214", 2, 6)
			score.Pair(beat + 2, ({ "FW-104", "FW-113", "FW-218" })[bar // 2 % 3 + 1], 2, 13)
		else
			score.Pair(beat, "FW-214", 3, 14)
			score.Pair(beat, "FW-208", 1, 15)
			score.Put(beat + 1, ({ "FW-113", "FW-105", "FW-104" })[bar // 2 % 3 + 1], 0)
			score.Pair(beat + 2.75, "FW-214", 1, 8)
			score.Run(beat + 2, { "FW-301", "FW-304" }, if bar % 4 == 1 then 1 else -1, 0.2, 4, 7)
		end
	end
	score.Pair(from + 24, "FW-602", 5, 0)
	-- Faster and faster, and then nothing.
	for step = 0, 15 do
		local side = if step % 2 == 0 then -1 else 1
		score.Put(from + 44 + step / 4, "FW-214", side * (4 - step // 4), side * (16 - step))
	end
	score.Put(from + 48, "FW-102", 0)
end

local function Hush(score: Score.Score, from: number)
	score.Pair(from + 3, "FW-501", 1, 0)
	score.Put(from + 6, "FW-217", 0)
	score.Pair(from + 10, "FW-110", 3, 10)
	for step = 0, 4 do
		score.Pair(from + 13.5 + step * 0.5, "FW-106", 5 - step, -3)
	end
end

local function Finale(score: Score.Score, from: number)
	local wide = { "FW-101", "FW-102", "FW-208", "FW-110", "FW-103", "FW-209", "FW-112", "FW-101" }
	local centre = { "FW-103", "FW-206", "FW-113", "FW-107", "FW-207", "FW-104", "FW-111", "FW-210" }
	local mines = { "FW-114", "FW-401", "FW-403", "FW-402" }
	for bar = 1, 8 do
		local beat = from + (bar - 1) * 4
		score.Wall(beat, mines[bar % 4 + 1], 4, 2, 3)
		score.Pair(beat, wide[bar], 3, 13)
		score.Put(beat + 1, centre[bar], 0)
		score.Pair(beat + 2, if bar % 2 == 0 then "FW-215" else "FW-108", 1, 12)
		if bar % 2 == 0 then
			score.Run(beat + 2, BRIGHT, if bar % 4 == 0 then 1 else -1, 0.2, 5, 5)
		end
	end
	-- The tune comes again an octave higher, and the sky does not get dark any more.
	score.Pair(from + 32, "FW-602", 5, -8)
	score.Pair(from + 48, "FW-602", 5, -8)
	local more = { "FW-211", "FW-113", "FW-104", "FW-110", "FW-105", "FW-218", "FW-107", "FW-113" }
	local broad = { "FW-109", "FW-103", "FW-208", "FW-107" }
	for bar = 1, 8 do
		local beat = from + 32 + (bar - 1) * 4
		score.Wall(beat, if bar % 2 == 0 then "FW-404" else "FW-114", 4, 2, 3)
		score.Pair(beat, if bar % 2 == 0 then "FW-101" else "FW-209", 4, 11)
		score.Put(beat + 1, more[bar], 0)
		score.Pair(beat + 1, ({ "FW-201", "FW-202", "FW-204", "FW-205" })[bar % 4 + 1], 3, 6)
		score.Pair(beat + 1.5, "FW-215", 2, 11)
		-- The other half of the bar is held by the far ends of the line.
		score.Pair(beat + 2, broad[bar % 4 + 1], 5, 12)
		score.Pair(beat + 3, if bar % 2 == 0 then "FW-206" else "FW-207", 1, 17)
		score.Run(beat + 2, BRIGHT, if bar % 2 == 0 then 1 else -1, 0.2, 5, 5)
	end
	-- Two bars that climb, one of drums, one of nothing but noise.
	local climb = { "FW-103", "FW-110", "FW-101", "FW-112", "FW-103", "FW-102", "FW-208", "FW-101" }
	-- None of these burns on into the gold.
	local ends = { "FW-103", "FW-208", "FW-102", "FW-101" }
	for beat = 1, 8 do
		score.Pair(from + 63 + beat, climb[beat], (beat - 1) % 4 + 1, 4 + beat)
		-- Wider with every beat, until the whole line is lit.
		score.Pair(from + 63 + beat, ends[(beat - 1) % 4 + 1], 5, 4 + beat * 2)
		score.Pair(from + 63.5 + beat, "FW-214", 5 - (beat - 1) % 4, 6)
		if beat % 2 == 1 or beat > 5 then
			score.Wall(from + 63 + beat, mines[beat % 4 + 1], 4, 2, 4)
		end
	end
end

-- The last chord is held for two bars: nothing but gold, which comes all the way down.
local function Chord(score: Score.Score, from: number)
	score.Wall(from, "FW-216", 4, 2, 4)
	score.Wall(from, "FW-502", 4, 2, 0)
	score.Pair(from + 2, "FW-101", 3, 14)
	score.Pair(from + 4, "FW-109", 1, 8)
	score.Pair(from + 6, "FW-108", 2, 12)
	score.Put(from + 7, "FW-108", 0)
end

local Parade = {}

function Parade.Show(stock: Document.Stock, look: Score.Lookup): Document.Show
	local score = Score.New(stock, look, LINE)
	Dusk(score, DUSK)
	Colours(score, COLOURS)
	Dance(score, DANCE)
	Gold(score, GOLD)
	Storm(score, STORM)
	Hush(score, HUSH)
	Finale(score, FINALE)
	Chord(score, CHORD)
	return score.Show("Midnight Parade", "Parade", SECONDS)
end

return Parade
