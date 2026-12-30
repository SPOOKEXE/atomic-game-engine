--!strict
-- The sounds of the spells, made by source/audio. A name without a file is silent.

local LIST: { [string]: number } = {}

local Sounds = {}

function Sounds.Play(name: string, parent: Instance, volume: number?, pitch: number?)
	if LIST[name] == nil then
		return
	end
	local sound = Instance.new("Sound")
	sound.SoundId = `demoassets/Orrery/audio/{name}.wav`
	sound.Volume = LIST[name] * (volume or 1)
	sound.PlaybackSpeed = pitch or 1
	sound.Parent = parent
	sound:Play()
end

return Sounds
