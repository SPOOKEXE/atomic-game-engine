--!strict
-- The fire master's list: what goes off when. It is made from the song sheet once, by the kind of each section and by the
-- drums, so another song has a show of its own.
--
-- To choose moments by hand, give a sheet a list `Cues = { { 61.5, "Jet", "Front", 0.6 }, ... }` of second, kind, row and
-- seconds long, and `Auto = false` if nothing else shall go off.

local Places = require(script.Parent.Places)
local Sheet = require(script.Parent.Sheet)

local Cues = {}

-- `At` is the second, `Place` which one of the row, `Hold` how long it is fed, `Size` and `Seed` for its looks.
export type Cue = { At: number, Kind: string, Row: string, Place: number, Hold: number, Size: number, Seed: number, Where: Vector3 }

local ROWS: { [string]: { Vector3 } } = {
	Balls = Places.Balls,
	Fountains = Places.Fountains,
	Falls = Places.Falls,
	Muzzle = { Places.Muzzle },
	Smoke = Places.Smoke,
	Rockets = Places.Rockets,
	Paper = Places.Paper,
}
for name, fire in Places.Fires do
	ROWS[name] = fire.At
end

function Cues.Make(song: Sheet.Song): { Cue }
	local list: { Cue } = {}
	local seed = 0
	local function add(at: number, kind: string, row: string, place: number, hold: number, size: number?)
		seed += 1
		local base = if Places.Fires[row] then Places.Fires[row].Size else 1
		table.insert(list, {
			At = at,
			Kind = kind,
			Row = row,
			Place = place,
			Hold = hold,
			Size = base * (size or 1),
			Seed = seed,
			Where = ROWS[row][place],
		})
	end
	local function all(at: number, kind: string, row: string, hold: number, size: number?, only: ((number) -> boolean)?)
		for place = 1, #ROWS[row] do
			if only == nil or only(place) then
				add(at, kind, row, place, hold, size)
			end
		end
	end
	-- One after another from the middle to both sides, or back.
	local function wave(at: number, kind: string, row: string, hold: number, seconds: number, inward: boolean?, size: number?)
		local count = #ROWS[row]
		for place = 1, count do
			local out = math.abs((place - 0.5) / count * 2 - 1)
			add(at + (if inward then 1 - out else out) * seconds, kind, row, place, hold, size)
		end
	end
	local function run(at: number, kind: string, row: string, hold: number, seconds: number, back: boolean?)
		local count = #ROWS[row]
		for place = 1, count do
			local along = (place - 1) / (count - 1)
			add(at + (if back then 1 - along else along) * seconds, kind, row, place, hold)
		end
	end
	local beat = song.Beat
	local odd = function(place: number): boolean
		return place % 2 == 1
	end
	local even = function(place: number): boolean
		return place % 2 == 0
	end
	-- Everything there is, for the first beat of what matters.
	local function hit(at: number, large: boolean)
		all(at, "Jet", "Front", 0.45, 1.1)
		all(at, "Jet", "Back", 0.6, 1.1)
		all(at, "Jet", "Wings", 0.5, 1.1)
		if large then
			all(at, "Ball", "Balls", 0, 1)
			all(at, "Jet", "Far", 0.5, 1)
			all(at, "Bang", "Balls", 0, 1)
		end
	end

	local rules: { [string]: (Sheet.Section, number, number) -> () } = {}
	function rules.Intro(section, bar, at)
		local left = section.Bars - bar
		if left == 1 then
			wave(at, "Fountain", "Fountains", song.Bar * 0.95, beat * 2, true)
		end
	end
	function rules.Riff(_, bar, at)
		if bar == 0 then
			hit(at, true)
			add(at, "Cannon", "Muzzle", 1, 0, 1)
			return
		end
		if bar % 4 == 0 then
			add(at, "Cannon", "Muzzle", 1, 0, 1)
			all(at, "Ball", "Balls", 0, 0.9, even)
		end
		if bar % 4 == 1 then
			run(at, "Jet", "Front", 0.16, beat * 3.4, bar % 8 == 5)
		elseif bar % 4 == 2 then
			all(at, "Jet", "Back", 0.3)
			all(at + beat * 2, "Jet", "Back", 0.3)
		elseif bar % 4 == 3 then
			for step = 0, 3 do
				all(at + step * beat, "Jet", "Front", 0.14, 0.95, if step % 2 == 0 then odd else even)
			end
			all(at + beat * 3, "Jet", "Wings", 0.3)
		else
			all(at, "Jet", "Front", 0.35)
		end
	end
	function rules.Verse(section, bar, at)
		-- The words come first, so only the ends of the lines have fire.
		if bar == 0 then
			all(at, "Jet", "Wings", 0.4)
		elseif bar % 8 == 7 then
			wave(at + beat * 2, "Jet", "Front", 0.15, beat * 1.5)
		elseif bar % 4 == 3 then
			all(at + beat * 3, "Jet", "Back", 0.18, 0.8, if bar % 8 == 3 then odd else even)
		elseif bar % 4 == 0 and bar >= section.Bars / 2 then
			all(at, "Jet", "Wings", 0.3)
		end
	end
	function rules.Build(section, bar, at)
		local left = section.Bars - bar
		if left == 1 then
			for step = 0, 2 do
				all(at + step * beat, "Jet", "Back", 0.12, 0.7 + step * 0.15)
			end
		elseif left <= 5 then
			all(at, "Fountain", "Fountains", song.Bar * 0.98, 0.7 + (5 - left) * 0.12, if left > 3 then odd else nil)
		elseif bar % 2 == 0 then
			all(at, "Smoke", "Smoke", 1.2)
		end
	end
	function rules.Chorus(section, bar, at)
		if bar % 8 == 0 then
			hit(at, bar == 0)
			if bar > 0 then
				all(at, "Ball", "Balls", 0, 1, odd)
			end
		elseif bar % 8 == 4 then
			all(at, "Jet", "Front", 0.35)
			all(at, "Ball", "Balls", 0, 0.9, even)
			all(at, "Jet", "Far", 0.4)
		elseif bar % 4 == 1 then
			all(at, "Jet", "Back", 0.3)
			all(at + beat * 2, "Jet", "Front", 0.2, 0.9, odd)
		elseif bar % 4 == 2 then
			all(at, "Jet", "Front", 0.2, 0.9, even)
			all(at + beat * 2, "Jet", "Back", 0.3)
		else
			wave(at, "Jet", "Front", 0.14, beat * 1.6, bar % 8 == 7)
			all(at + beat * 3, "Jet", "Wings", 0.3)
			if bar == section.Bars - 1 then
				all(at + beat * 3, "Jet", "Back", 0.25)
			end
		end
	end
	function rules.Solo(section, bar, at)
		if bar == 0 then
			all(at, "Jet", "Wings", 0.5)
			all(at, "Jet", "Back", 0.4)
		end
		if bar < section.Bars / 2 then
			all(at, "Jet", "Back", 0.2, 0.85, if bar % 2 == 0 then odd else even)
		else
			all(at, "Fall", "Falls", song.Bar * 1.02, 1)
			if bar == section.Bars - 1 then
				run(at + beat * 2, "Jet", "Front", 0.15, beat * 1.7)
			end
		end
	end
	function rules.Break(section, bar, at)
		if bar == 0 then
			all(at, "Smoke", "Smoke", 1.6)
		elseif bar == section.Bars - 1 then
			all(at + beat * 2, "Fountain", "Fountains", beat * 2)
		end
	end
	function rules.Finale(section, bar, at)
		rules.Chorus(section, bar, at)
		if bar == 0 or bar == section.Bars // 2 then
			all(at, "Paper", "Paper", 1.4)
		end
		if bar % 2 == 0 then
			all(at + beat * 2, "Rocket", "Rockets", 0, 1, if bar % 4 == 0 then odd else even)
		end
		if bar % 4 == 3 then
			all(at + beat * 2, "Smoke", "Smoke", 0.7)
		end
		if bar >= section.Bars - 4 then
			all(at, "Fountain", "Fountains", song.Bar * 0.98, 1)
		end
	end
	function rules.Outro(section, bar, at)
		if bar == 0 then
			hit(at, true)
			all(at, "Rocket", "Rockets", 0, 1.2)
		elseif bar < section.Bars - 1 then
			all(at, "Jet", "Front", 0.3)
			all(at + beat * 2, "Jet", "Back", 0.3)
		else
			hit(at, true)
			all(at, "Rocket", "Rockets", 0, 1.3)
			all(at, "Paper", "Paper", 1)
		end
	end

	local given = (song :: any).Cues
	if (song :: any).Auto ~= false then
		for _, section in song.Sections do
			for bar = 0, section.Bars - 1 do
				rules[section.Kind](section, bar, Sheet.Second(song, section.Bar + bar))
			end
		end
	end
	for _, line in given or {} :: { { any } } do
		assert(ROWS[line[3]], `a cue names no row: {line[3]}`)
		all(line[1], line[2], line[3], line[4] or 0.3)
	end
	table.sort(list, function(a: Cue, b: Cue): boolean
		return a.At < b.At or (a.At == b.At and a.Seed < b.Seed)
	end)
	return list
end

return Cues
