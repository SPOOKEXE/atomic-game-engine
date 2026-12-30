--!strict
-- What the film hands to each part of the concert.

local Cues = require(script.Parent.Cues)
local Sheet = require(script.Parent.Sheet)

export type Stage = {
	Root: Instance,
	Song: Sheet.Song,
	Cues: { Cues.Cue },
	-- How many people come to it.
	People: number,
	-- Hands a frame to the engine if this one has had enough work. Call it between things made.
	Pause: () -> (),
}

-- What a part of the concert gives: `Build` makes it, and `Step` puts it where it belongs at a second of the song. A
-- part is stepped after those it asks things of.
export type Set = {
	Build: (stage: Stage) -> (),
	Step: ((clock: number, eye: CFrame, now: Sheet.Now) -> ())?,
}

return {}
