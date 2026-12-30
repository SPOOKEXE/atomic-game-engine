--!native
--!strict
-- The cameras of the concert film. A plan is made from the song sheet: cuts lie on bars, how fast they come and which
-- cameras are used depends on the kind of the section, and a camera that looks along a row of flames is kept for the bars
-- in which they go off.

local Cues = require(script.Parent.Cues)
local Places = require(script.Parent.Places)
local Sheet = require(script.Parent.Sheet)
local Walk = require(script.Parent.Walk)

local Shots = {}

export type View = { Frame: CFrame, Fov: number, Shake: number }
-- `Eye` and `Aim` are where it goes from and to while the shot lasts, and `Fov` likewise. `Who` is the one it follows.
export type Camera = { Eye: { Vector3 }, Aim: { Vector3 }, Fov: { number }, Shake: number, Who: string? }
type Cut = { At: number, To: number, Camera: Camera, Name: string }

local D = Places.Deck
local V = Vector3.new
local function camera(eyeA: Vector3, eyeB: Vector3, aimA: Vector3, aimB: Vector3, fovA: number, fovB: number, shake: number?, who: string?): Camera
	return { Eye = { eyeA, eyeB }, Aim = { aimA, aimB }, Fov = { fovA, fovB }, Shake = shake or 0, Who = who }
end

local CAMERAS: { [string]: Camera } = {
	-- From the crowd.
	Wide = camera(V(0, 11, 46), V(0, 9, 40), V(0, 7.5, 0), V(0, 7.5, 0), 48, 48),
	Hands = camera(V(-5, 2.3, 17), V(-3, 2.5, 15.5), V(1, 4.4, 0), V(0.5, 4.6, 0), 58, 56, 0.6),
	HandsRight = camera(V(8, 2.4, 20), V(6.5, 2.7, 18), V(-1, 5.5, 0), V(-1, 5, 0), 60, 60, 0.6),
	Crane = camera(V(-22, 4, 24), V(-10, 13, 30), V(0, 5, 0), V(0, 5, 0), 56, 56),
	CraneDown = camera(V(18, 16, 30), V(8, 4, 16), V(0, 6, -4), V(0, 5, -4), 54, 58),
	-- Low among the people, wide enough for what bursts over the roof.
	Sky = camera(V(-3, 3.4, 40), V(1, 3.0, 31), V(0, 17, -10), V(0, 12, -10), 74, 74),
	High = camera(V(30, 26, 62), V(18, 24, 66), V(0, 5, 10), V(0, 5, 10), 46, 46),
	-- From the pit.
	Pit = camera(V(-3.4, 2.1, 2.9), V(-1.2, 2.2, 3.1), V(0.2, 3.35, -2.1), V(0, 3.4, -2.1), 52, 48, 0.4, "singer"),
	PitLeft = camera(V(-8.6, 2.2, 1.6), V(-7.2, 2.3, 1.9), V(-6.3, 3.2, -2.9), V(-6.3, 3.3, -2.9), 52, 46, 0.4, "axel"),
	PitRight = camera(V(8.8, 2.2, 1.5), V(7.4, 2.3, 1.8), V(6.3, 3.05, -2.9), V(6.3, 3.1, -2.9), 52, 46, 0.4, "vera"),
	Bass = camera(V(-9.6, 2.3, 0.6), V(-10.6, 2.5, 0.4), V(-11.5, 3.2, -4.4), V(-11.5, 3.3, -4.4), 50, 46, 0.4, "tor"),
	Face = camera(V(1.5, 3.3, 1.0), V(1.1, 3.4, 0.7), V(0, 3.45, -2.1), V(0, 3.48, -2.1), 32, 28, 0.35, "singer"),
	-- On the stage, behind the band with the crowd beyond.
	Behind = camera(V(2.2, 3.7, -5.6), V(1.0, 3.6, -5.2), V(-0.6, 3.2, 6), V(-0.3, 3.2, 6), 62, 62, 0.3, "singer"),
	BehindLeft = camera(V(-8.2, 3.5, -5.6), V(-7.6, 3.4, -5.0), V(-4.4, 2.9, 6), V(-4.6, 2.9, 6), 60, 60, 0.3, "axel"),
	BehindRight = camera(V(8.4, 3.4, -5.4), V(7.6, 3.4, -4.9), V(4.2, 2.9, 6), V(4.6, 2.9, 6), 60, 60, 0.3, "vera"),
	Drums = camera(V(-3.0, 5.6, -6.7), V(-2.3, 5.5, -6.5), V(0, 5.2, -9.0), V(0, 5.2, -9.0), 50, 46, 0.4),
	DrumsBack = camera(V(1.7, 6.3, -11.6), V(1.1, 6.2, -11.4), V(-0.3, 4.4, 0), V(-0.2, 4.4, 0), 66, 66, 0.3),
	Tank = camera(V(-2.6, 2.6, -1.6), V(-1.0, 2.5, -1.2), V(0, 4.0, -8.6), V(0, 4.2, -8.6), 58, 58, 0.2),
	Choir = camera(V(-10.5, 3.2, -5.4), V(-9.0, 3.3, -5.4), V(-7.6, 4.2, -10.6), V(-7.0, 4.2, -10.6), 46, 44),
	-- Over the stage's edge along the front, and back at the people.
	People = camera(V(-4, 4.4, 1.2), V(4, 4.6, 1.2), V(-2, 1.6, 12), V(2, 1.6, 12), 60, 60),
	PeopleHigh = camera(V(16, 9, -2), V(8, 10, -2), V(-3, 0, 28), V(0, 0, 28), 58, 58),
	Along = camera(V(-17.4, 3.3, -1.6), V(-16.2, 3.1, -1.5), V(4, 4.6, -0.6), V(4, 4.6, -0.6), 58, 58, 0.2),
}

-- Which cameras each kind of section has, and how many bars each is held.
local PLANS: { [string]: { Bars: number, Cameras: { string } } } = {
	Intro = { Bars = 2, Cameras = { "High", "Tank", "Choir", "Crane" } },
	Riff = { Bars = 1, Cameras = { "Wide", "Pit", "PitLeft", "BehindRight", "Hands", "PitRight", "Drums", "Along" } },
	Verse = { Bars = 2, Cameras = { "Face", "PitLeft", "Pit", "Bass", "People", "PitRight", "Face", "BehindLeft" } },
	Build = { Bars = 1, Cameras = { "Face", "Drums", "People", "Pit", "Choir", "DrumsBack", "Face", "Hands" } },
	Chorus = { Bars = 1, Cameras = { "Wide", "Behind", "Pit", "PeopleHigh", "Hands", "PitRight", "DrumsBack", "Along", "Crane", "Face", "BehindLeft", "HandsRight" } },
	Solo = { Bars = 1, Cameras = { "PitLeft", "BehindLeft", "PitLeft", "Crane", "PitRight", "BehindRight", "PitRight", "Wide" } },
	Break = { Bars = 2, Cameras = { "PeopleHigh", "Face", "People", "HandsRight" } },
	Finale = { Bars = 1, Cameras = { "High", "Sky", "Behind", "CraneDown", "Drums", "Wide", "PeopleHigh", "PitLeft", "Hands", "Along", "Face", "DrumsBack" } },
	Outro = { Bars = 1, Cameras = { "Sky", "Behind", "Wide", "Sky" } },
}

local cuts: { Cut } = {}
local song: Sheet.Song
local cues: { Cues.Cue } = {}

function Shots.Plan(ofSong: Sheet.Song, ofCues: { Cues.Cue })
	song, cues = ofSong, ofCues
	table.clear(cuts)
	local turns: { [string]: number } = {}
	for _, section in song.Sections do
		local plan = PLANS[section.Kind]
		local bar = 0
		-- The second time a kind comes, it begins somewhere else in its list.
		local turn = turns[section.Kind] or 0
		while bar < section.Bars do
			local bars = math.min(plan.Bars, section.Bars - bar)
			-- A song that is slow is cut no slower.
			local name = plan.Cameras[turn % #plan.Cameras + 1]
			turn += 1
			local at = if bar == 0 then section.From else Sheet.Second(song, section.Bar + bar)
			table.insert(cuts, { At = at, To = 0, Camera = CAMERAS[name], Name = name })
			bar += bars
		end
		turns[section.Kind] = turn
	end
	for index, cut in cuts do
		cut.To = if cuts[index + 1] then cuts[index + 1].At else song.Seconds
	end
end

function Shots.At(clock: number): number
	local found = 1
	for index, cut in cuts do
		if cut.At <= clock + 1e-4 then
			found = index
		end
	end
	return found
end

function Shots.Start(shot: number): number
	return cuts[math.clamp(shot, 1, #cuts)].At
end

function Shots.Name(clock: number): string
	return cuts[Shots.At(clock)].Name
end

function Shots.View(clock: number): View
	local cut = cuts[Shots.At(clock)]
	local part = math.clamp((clock - cut.At) / (cut.To - cut.At), 0, 1)
	-- Slow at both ends, but never standing still.
	local t = part * 0.6 + part * part * (3 - 2 * part) * 0.4
	local c = cut.Camera
	-- Those that watch one of the band stand where they do for that one's place, moved as far as they have gone. The way is
	-- taken over a second, so a camera is calmer than who it follows.
	local moved = Vector3.zero
	if c.Who then
		for step = -2, 2 do
			moved += (Walk.Where(c.Who, song, clock + step * 0.25) - Places.Band[c.Who].At) / 5
		end
	end
	return {
		Frame = CFrame.lookAt(c.Eye[1]:Lerp(c.Eye[2], t) + moved, c.Aim[1]:Lerp(c.Aim[2], t) + moved),
		Fov = c.Fov[1] + (c.Fov[2] - c.Fov[1]) * t,
		Shake = c.Shake,
	}
end

-- What a hand on the camera and the thump of the fire do to it.
function Shots.Shake(clock: number, strength: number): CFrame
	local low, high = 1, #cues + 1
	while low < high do
		local middle = (low + high) // 2
		if cues[middle].At <= clock then
			low = middle + 1
		else
			high = middle
		end
	end
	local thump = 0
	for index = low - 1, math.max(1, low - 40), -1 do
		local cue = cues[index]
		if cue.Kind == "Bang" or cue.Kind == "Cannon" or cue.Kind == "Ball" then
			thump = math.max(thump, math.exp(-(clock - cue.At) / 0.22))
		end
	end
	local hand = strength * 0.007
	local jolt = thump * 0.010 * math.min(strength + 0.4, 1)
	return CFrame.Angles(
		hand * (math.sin(clock * 1.9) + 0.5 * math.sin(clock * 4.7 + 1)) + jolt * math.sin(clock * 88),
		hand * (math.sin(clock * 1.4 + 2) + 0.5 * math.sin(clock * 3.9)) + jolt * math.sin(clock * 71 + 1),
		hand * 0.6 * math.sin(clock * 1.1 + 4)
	)
end

Shots.Fixed = {
	{ Frame = CFrame.lookAt(V(-2.5, 1.95, 13), V(0, 4.6, 0)), Fov = 68, Shake = 0.3 },
	{ Frame = CFrame.lookAt(V(0, 6.5, 42), V(0, 7.4, 0)), Fov = 46, Shake = 0 },
	{ Frame = CFrame.lookAt(V(4.6, 3.5, -5.8), V(-1, 3.0, 8)), Fov = 68, Shake = 0 },
} :: { View }

return Shots
