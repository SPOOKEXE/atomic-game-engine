--!native
--!strict
-- What the show knows of the song at a second: its bar, its part, how loud it is and which drum was just hit. It is
-- read from a song sheet of `ConcertSongs`, which `source/song/sheet.py` writes for any sound file.

local Sheet = {}

export type Line = { How: string, Words: string, At: { number }, Sounds: string, List: { string }, From: number, To: number }
export type Section = { Name: string, Kind: string, Bar: number, Bars: number, From: number, To: number, Index: number }
export type Song = {
	Title: string,
	Artist: string,
	Sound: string,
	Seconds: number,
	Bpm: number,
	First: number,
	Sections: { Section },
	Drums: { [string]: { number } },
	Strokes: { number },
	Tune: { number },
	Lines: { Line },
	Level: string,
	Voice: string,
	-- Seconds in a beat and in a bar of four.
	Beat: number,
	Bar: number,
}

-- One moment of the song. `Bar` counts from 0, `InBar` is from 0 to 4 beats, and what is an echo falls from 1 to 0.
export type Now = {
	Clock: number,
	Beat: number,
	Bar: number,
	InBar: number,
	Section: Section,
	-- Bars since the section began and until it ends.
	In: number,
	Left: number,
	Level: number,
	Voice: number,
	Kick: number,
	Snare: number,
	Crash: number,
	Stroke: number,
}

local KINDS = { Intro = true, Riff = true, Verse = true, Build = true, Chorus = true, Solo = true, Break = true, Finale = true, Outro = true }

function Sheet.Load(module: Instance): Song
	local raw = (require :: any)(module)
	local song = table.clone(raw) :: any
	song.Beat = 60 / raw.Bpm
	song.Bar = song.Beat * 4
	song.Sections = {}
	for index, part in raw.Sections do
		assert(KINDS[part[2]], `{module.Name}: a section cannot be a {part[2]}`)
		local from = if index == 1 then 0 else raw.First + part[3] * song.Bar
		song.Sections[index] = { Name = part[1], Kind = part[2], Bar = part[3], Bars = part[4], From = from, To = raw.Seconds, Index = index }
		if index > 1 then
			song.Sections[index - 1].To = from
		end
	end
	for _, line in song.Lines do
		line.List = string.split(line.Sounds, " ")
		line.From, line.To = line.At[1], line.At[#line.At]
	end
	return song
end

-- The place in a rising list of the last number that is not above `value`, or 0.
function Sheet.Last(list: { number }, value: number): number
	local low, high = 0, #list
	while low < high do
		local middle = (low + high + 1) // 2
		if list[middle] <= value then
			low = middle
		else
			high = middle - 1
		end
	end
	return low
end

local function echo(list: { number }?, clock: number, fades: number): number
	if list == nil then
		return 0
	end
	local at = Sheet.Last(list, clock)
	return if at == 0 then 0 else math.exp(-(clock - list[at]) / fades)
end

-- A mark of a loudness row, smoothed between two.
local function mark(row: string, clock: number): number
	local place = math.clamp(clock * 20, 0, #row - 2)
	local index = math.floor(place)
	local a, b = string.byte(row, index + 1), string.byte(row, index + 2)
	return (a + (b - a) * (place - index) - 48) / 63
end

function Sheet.SectionAt(song: Song, clock: number): Section
	local found = song.Sections[1]
	for _, section in song.Sections do
		if section.From <= clock + 1e-4 then
			found = section
		end
	end
	return found
end

function Sheet.At(song: Song, clock: number): Now
	local beat = (clock - song.First) / song.Beat
	local section = Sheet.SectionAt(song, clock)
	return {
		Clock = clock,
		Beat = beat,
		Bar = math.floor(beat / 4 + 1e-4),
		InBar = beat % 4,
		Section = section,
		In = (clock - section.From) / song.Bar,
		Left = (section.To - clock) / song.Bar,
		Level = mark(song.Level, clock),
		Voice = mark(song.Voice, clock),
		Kick = echo(song.Drums.Kick, clock, 0.11),
		Snare = echo(song.Drums.Snare, clock, 0.13),
		Crash = echo(song.Drums.Crash, clock, 0.7),
		Stroke = echo(song.Strokes, clock, 0.12),
	}
end

-- The second of a bar, and of a beat in it.
function Sheet.Second(song: Song, bar: number, beat: number?): number
	return song.First + (bar * 4 + (beat or 0)) * song.Beat
end

-- The line that one of `who` sings at a second, and the sound the mouth makes: `a`, `e`, `i`, `o`, `u`, or `m` for closed.
function Sheet.Sings(song: Song, clock: number, who: { [string]: boolean }): (Line?, string)
	for _, line in song.Lines do
		if who[line.How] and clock >= line.From - 0.05 and clock <= line.To + 0.1 then
			local at = Sheet.Last(line.At, clock + 0.04)
			return line, if at == 0 then "" else line.List[at]
		end
	end
	return nil, ""
end

return Sheet
