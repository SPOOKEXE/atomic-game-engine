--!strict
-- The sounds of the spells, made by source/audio, and how loud each is.

local LIST: { [string]: number } = {
	chime = 0.45, shimmer = 0.45, charge = 0.45, launch = 0.75, impact = 0.95, knock = 0.6, rumble = 0.6, tide = 0.75, water = 0.45, splash = 0.75,
	flame = 0.6, roar = 0.9, breath = 0.35, thunder = 0.9, crackle = 0.5, grow = 0.3, shatter = 0.75, void = 0.95, wings = 0.4, daybreak = 0.8,
}

local Sounds = {}

function Sounds.Play(name: string, parent: Instance, volume: number?, pitch: number?)
	local loud = assert(LIST[name], `there is no sound named {name}`)
	local sound = Instance.new("Sound")
	sound.SoundId = `demoassets/Orrery/audio/{name}.wav`
	sound.Volume = loud * (volume or 1)
	sound.PlaybackSpeed = pitch or 1
	sound.Parent = parent
	sound:Play()
end

-- The wind over the summit, without end.
function Sounds.Night(parent: Instance): Sound
	local wind = Instance.new("Sound")
	wind.Name = "Night"
	wind.SoundId = "demoassets/Orrery/audio/night.wav"
	wind.Volume = 0.22
	wind.Looped = true
	wind.Parent = parent
	wind:Play()
	return wind
end

return Sounds
