--!strict
-- What a diver hears: the low room of the sea, the crackle of the reef's shrimps, waves going over, bubbles, and
-- water that something large pushes aside as it goes by.
--
-- How loud each is depends on the clock and the place of the eye alone. What sounds once begins when the clock
-- goes over its second, so a film that is held is only the sea.


local Ground = require(script.Parent.Parent.ReefBed.Ground)
local Shots = require(script.Parent.Parent.ReefShow.Shots)

local SoundService = game:GetService("SoundService")

local Sounds = {}

local FILES = "demoassets/Reef/audio/"

type Cue = { Sound: Sound, At: number, Seconds: number }
local loops: { [string]: Sound } = {}
local cues: { Cue } = {}
local group: SoundGroup

local function make(name: string, looped: boolean): Sound
	local sound = Instance.new("Sound")
	sound.Name = `Reef{name}`
	sound.SoundId = `{FILES}{name}.wav`
	sound.Looped = looped
	sound.Volume = 0
	sound.SoundGroup = group
	sound.Parent = group
	return sound
end

local function cue(name: string, at: number, seconds: number, loud: number, pitch: number?)
	local sound = make(name, false)
	sound.Volume = loud
	sound.PlaybackSpeed = pitch or 1
	table.insert(cues, { Sound = sound, At = at, Seconds = seconds })
end

-- The second at which an animal is nearest to the eye in its shot, how near, and nil where there is none.
local function nearest(name: string, shot: string): (number?, number)
	local beasts = script.Parent.Parent:FindFirstChild("ReefBeasts")
	local file = beasts and beasts:FindFirstChild("Paths")
	if file == nil then
		return nil, 0
	end
	local paths = (require :: any)(file)
	local start, seconds = Shots.Named(shot)
	local best: number?, least = nil, math.huge
	for step = 1, math.floor(seconds * 10) - 1 do
		local clock = start + step / 10
		local place: CFrame? = paths.Place(name, clock)
		if place then
			local far = (place.Position - Shots.View(clock).Frame.Position).Magnitude
			if far < least then
				best, least = clock, far
			end
		end
	end
	return best, least
end

function Sounds.Make()
	group = Instance.new("SoundGroup")
	group.Name = "ReefSound"
	group.Volume = 0.9
	group.Parent = SoundService
	for _, name in { "deep", "crackle", "swell", "bubbles", "pad" } do
		loops[name] = make(name, true)
	end
	local down, manta = Shots.Named("Down"), Shots.Named("Manta")
	cue("plunge", down + 0.05, 5, 0.6)
	cue("breath", down + 8.6, 3, 0.28)
	cue("breath", manta + 9.5, 3, 0.25, 0.92)
	-- Each of these files has its loudest moment at the second given here.
	for _, by in { { "Shark1", "Shark", "shark", 2.0, 4.5, 0.55 }, { "Manta", "Manta", "manta", 3.2, 7, 0.6 } } :: { { any } } do
		local at, far = nearest(by[1], by[2])
		if at then
			cue(by[3], math.max(at - by[4], Shots.Named(by[2]) + 0.05), by[5], by[6] * math.clamp(2.6 / math.max(far, 1), 0.3, 1))
		end
	end
end

local last = -1

-- Lets everything sound as it should at a second of the film, for an ear at `ear`.
function Sounds.Step(clock: number, ear: Vector3)
	local jumped = clock < last or clock - last > 0.5
	-- Rock is where the shrimps live. Over the drop they are far away.
	local rock = math.exp(-math.max(Ground.Distance(ear), 0) / 5)
	local depth = math.clamp(-ear.Y / 12, 0, 1)
	-- Loud and soft by the shot would be heard as a cut, so the film's own dark is all that fades it.
	local there = 1 - Shots.Dark(clock)
	loops.deep.Volume = (0.30 + 0.16 * depth) * (0.35 + 0.65 * there)
	loops.crackle.Volume = (0.03 + 0.11 * rock) * there
	loops.swell.Volume = (0.30 - 0.17 * depth) * there
	loops.bubbles.Volume = (0.02 + 0.05 * rock) * there
	loops.pad.Volume = 0.075 * there
	for _, sound in loops do
		if sound.IsLoaded and (jumped or not sound.IsPlaying) then
			sound.TimePosition = clock % math.max(sound.TimeLength, 0.1)
			sound:Play()
		end
	end
	for _, one in cues do
		if jumped and one.Sound.IsPlaying then
			one.Sound:Stop()
		end
		-- After a jump the ones that have only just begun are still in time.
		local late = clock - one.At
		if late >= 0 and late < 0.3 and (jumped or last < one.At) and clock ~= last and one.Sound.IsLoaded then
			one.Sound.TimePosition = late
			one.Sound:Play()
		end
	end
	last = clock
end

return Sounds
