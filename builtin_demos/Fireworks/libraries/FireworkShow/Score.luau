--!strict
-- Writes a show down in beats of its music, for the shows the demo brings along. A firework is put
-- on the beat it bursts on, and lit as much earlier as it needs to climb. Racks are counted from
-- the middle of the line: -1 is the first on the left of who watches.

local Document = require(script.Parent.Document)
local Tracks = require(script.Parent.Tracks)

-- What the writer has to know of a firework.
export type Lookup = (id: string) -> { Lift: number }?
export type Line = { { string } } -- name and kind of each rack, from the left; the middle one is place 0
export type Score = {
	Put: (beat: number, work: string, place: number, lean: number?) -> (),
	-- The same on both sides, leaning away from each other. `late` beats later on the right.
	Pair: (beat: number, work: string, place: number, lean: number, late: number?) -> (),
	-- One of `works` after another along the line, `every` beats apart. `way` is 1 to the right.
	Run: (beat: number, works: { string }, way: number, every: number, reach: number, lean: number) -> (),
	-- All at once on every `apart`th rack out to `reach`.
	Wall: (beat: number, work: string, reach: number, apart: number, lean: number) -> (),
	Show: (name: string, track: string, seconds: number) -> Document.Show,
}

local APART = 9 -- metres between two racks

local Score = {}

function Score.Stand(stock: Document.Stock, name: string, line: Line): Document.Show
	local show = Document.New(name)
	for index, row in line do
		show = Document.Apply(show, stock, { Op = "AddPlace", Name = row[1], X = (index - (#line + 1) / 2) * APART, Z = 0, Turn = 0, Rack = row[2] }) :: Document.Show
	end
	return show
end

function Score.New(stock: Document.Stock, look: Lookup, line: Line): Score
	local rows: { { Beat: number, Work: string, Place: number, Lean: number } } = {}
	local self = {} :: Score

	function self.Put(beat: number, work: string, place: number, lean: number?)
		table.insert(rows, { Beat = beat, Work = work, Place = place, Lean = lean or 0 })
	end
	function self.Pair(beat: number, work: string, place: number, lean: number, late: number?)
		self.Put(beat, work, -place, -lean)
		self.Put(beat + (late or 0), work, place, lean)
	end
	function self.Run(beat: number, works: { string }, way: number, every: number, reach: number, lean: number)
		for step = 0, reach * 2 do
			local place = (step - reach) * way
			self.Put(beat + step * every, works[step % #works + 1], place, place * lean)
		end
	end
	function self.Wall(beat: number, work: string, reach: number, apart: number, lean: number)
		for place = -reach, reach, apart do
			self.Put(beat, work, place, place * lean)
		end
	end
	function self.Show(name: string, track: string, seconds: number): Document.Show
		local music = Tracks.Get(track) :: Tracks.Track
		local show = Score.Stand(stock, name, line)
		show = Document.Apply(show, stock, { Op = "Head", Track = track, Bpm = music.Bpm, First = music.First, Seconds = seconds }) :: Document.Show
		local cues = {}
		for index, row in rows do
			local burst = music.First + row.Beat * 60 / music.Bpm
			cues[index] = {
				Time = math.max(burst - (look(row.Work) :: { Lift: number }).Lift, 0),
				Work = row.Work,
				Place = show.Places[(#line + 1) // 2 + row.Place].Id,
				Lean = row.Lean,
			}
		end
		local made, why = Document.Apply(show, stock, { Op = "Add", Cues = cues })
		return assert(made, why)
	end
	return self
end

return Score
