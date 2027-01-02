--!strict
-- What the fire sounds like, over the song: each cue is heard where it goes off, once, when the clock goes over it.
-- Those that go off together are one sound in their middle.

local Mesh = require(script.Parent.ConcertKit.Mesh)
local Cues = require(script.Parent.ConcertShow.Cues)
local Sheet = require(script.Parent.ConcertShow.Sheet)
local Types = require(script.Parent.ConcertShow.Types)

local SoundService = game:GetService("SoundService")

local Sound = {}

local FILES = "demoassets/Concert/audio/"
-- The file of each kind of cue, how loud, how many can sound at a time, and how long after the cue it is due.
local KINDS: { [string]: { File: string, Loud: number, Voices: number, After: number } } = {
	Jet = { File = "flame", Loud = 0.34, Voices = 6, After = 0 },
	Bang = { File = "burst", Loud = 0.5, Voices = 2, After = 0 },
	Ball = { File = "burst", Loud = 0.4, Voices = 3, After = 0 },
	Cannon = { File = "cannon", Loud = 0.75, Voices = 2, After = 0 },
	Rocket = { File = "rocket", Loud = 0.4, Voices = 4, After = 0.85 },
	Fountain = { File = "sparks", Loud = 0.16, Voices = 2, After = 0 },
	Fall = { File = "sparks", Loud = 0.14, Voices = 2, After = 0 },
}

type Due = { At: number, Kind: string, Where: Vector3, Loud: number }
type Voice = { Holder: BasePart, Sound: any }
local due: { Due } = {}
local voices: { [string]: { Voice } } = {}
local turn: { [string]: number } = {}
local before: number? = nil

function Sound.Build(stage: Types.Stage)
	local group = Instance.new("SoundGroup")
	group.Name = "ConcertFire"
	group.Volume = 0.8
	group.Parent = SoundService
	for name, kind in KINDS do
		voices[name], turn[name] = {}, 0
		for _ = 1, kind.Voices do
			local holder = Mesh.Holder(Vector3.zero, stage.Root)
			local sound = Instance.new("Sound")
			sound.SoundId = `{FILES}{kind.File}.wav`
			sound.RollOffMinDistance = 14
			sound.RollOffMaxDistance = 260
			sound.SoundGroup = group
			sound.Parent = holder
			table.insert(voices[name], { Holder = holder, Sound = sound })
		end
	end
	-- The cues lie in order, so those of a kind that go off together are found by looking back a little.
	local last: { [string]: { Due: Due, Count: number } } = {}
	for _, cue in stage.Cues do
		local kind = KINDS[cue.Kind]
		if kind == nil then
			continue
		end
		local held = last[cue.Kind]
		if held and cue.At - held.Due.At < 0.07 then
			held.Count += 1
			held.Due.Where += (cue.Where - held.Due.Where) / held.Count
			held.Due.Loud = kind.Loud * math.min(1.6, 1 + 0.08 * held.Count)
		else
			local new: Due = { At = cue.At, Kind = cue.Kind, Where = cue.Where, Loud = kind.Loud }
			table.insert(due, new)
			last[cue.Kind] = { Due = new, Count = 1 }
		end
	end
end

function Sound.Step(clock: number, _: CFrame, _: Sheet.Now)
	local from = before
	before = clock
	-- After a jump in the song nothing that was jumped over is heard.
	if from == nil or clock <= from or clock - from > 0.2 then
		return
	end
	for _, one in due do
		local kind = KINDS[one.Kind]
		local at = one.At + kind.After
		if at > from and at <= clock then
			turn[one.Kind] = turn[one.Kind] % kind.Voices + 1
			local voice = voices[one.Kind][turn[one.Kind]]
			voice.Holder.Position = one.Where + (if one.Kind == "Rocket" then Vector3.new(0, 30, 0) else Vector3.new(0, 3, 0))
			voice.Sound.Volume = one.Loud
			voice.Sound.PlaybackSpeed = 0.92 + 0.16 * Mesh.Chance(31, math.floor(one.At * 100))
			voice.Sound:Play()
		elseif one.At > clock then
			break
		end
	end
end

return Sound
