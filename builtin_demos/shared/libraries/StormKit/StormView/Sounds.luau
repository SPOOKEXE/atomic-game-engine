--!strict
-- What a storm sounds like where the player stands: loops for wind, rain, hail, the roar of a tornado
-- and the rubbish in it, each as loud as what it stands for, and thunder that comes as late as it is
-- far away.
local RunService = game:GetService("RunService")
local SoundService = game:GetService("SoundService")

local Sounds = {}

local AUDIO = "demoassets/shared/audio/storm/"
-- Metres a second that sound travels.
local SOUND = 343
-- How fast a loop follows, as the share of the way it goes in a second.
local FOLLOW = 1.8

type Loop = { Sound: Sound, Wanted: number, Pitch: number }
local loops: { [string]: Loop } = {}

local function loop(name: string, file: string)
	local sound = Instance.new("Sound")
	sound.Name = name
	sound.SoundId = AUDIO .. file
	sound.Volume = 0
	sound.Looped = true
	sound.Parent = SoundService
	loops[name] = { Sound = sound, Wanted = 0, Pitch = 1 }
end

local function number(state: Instance, key: string): number
	local value = state:GetAttribute(key)
	return if type(value) == "number" then value else 0
end

-- Plays the thunder of a stroke at `at` when it gets here. From far off it is low and soft.
function Sounds.Thunder(at: Vector3)
	local camera = workspace.CurrentCamera :: Camera?
	if camera == nil then
		return
	end
	local far = (camera.CFrame.Position - at).Magnitude
	task.delay(far / SOUND, function()
		local sound = Instance.new("Sound")
		sound.Name = "Thunder"
		sound.SoundId = AUDIO .. "thunder.wav"
		sound.Volume = math.clamp(1.1 - far / 1100, 0.18, 1)
		sound.PlaybackSpeed = math.clamp(1.12 - far / 1400, 0.62, 1.1) * (0.94 + math.random() * 0.12)
		sound.Parent = SoundService
		sound:Play()
		task.delay(12, function()
			sound:Destroy()
		end)
	end)
end

-- Keeps the loops at what `state` says of the weather.
function Sounds.Start(state: Instance)
	loop("Wind", "wind.wav")
	loop("Rain", "rain.wav")
	loop("Hail", "hail.wav")
	loop("Roar", "circulation.wav")
	loop("Rubbish", "debris.wav")
	RunService.RenderStepped:Connect(function(delta: number)
		local camera = workspace.CurrentCamera :: Camera?
		local here = if camera ~= nil then camera.CFrame.Position else Vector3.zero
		local wind = state:GetAttribute("Wind")
		local speed = if typeof(wind) == "Vector3" then wind.Magnitude else 0
		local roar, rubbish = 0, 0
		for index = 1, 3 do
			local foot = state:GetAttribute(`Foot{index}`)
			if typeof(foot) == "Vector3" then
				local core = number(state, `Core{index}`)
				local off = math.max(0, Vector3.new(foot.X - here.X, 0, foot.Z - here.Z).Magnitude - core)
				local power = math.clamp(number(state, `Force{index}`) / 90, 0, 1.2)
				roar = math.max(roar, power * math.exp(-off / 330))
				rubbish = math.max(rubbish, power * math.exp(-off / 90))
			end
		end
		loops.Wind.Wanted = math.clamp((speed - 1.5) / 36, 0, 1) ^ 0.75 * 0.75
		loops.Wind.Pitch = 0.8 + math.clamp(speed / 90, 0, 0.55)
		loops.Rain.Wanted = math.clamp(number(state, "Rain") / 90, 0, 1) ^ 0.5 * 0.6
		loops.Hail.Wanted = math.clamp(number(state, "Hail"), 0, 1) ^ 0.6 * 0.6
		loops.Roar.Wanted = roar * 0.85
		loops.Roar.Pitch = 0.9 + roar * 0.2
		loops.Rubbish.Wanted = rubbish * 0.6
		local quiet = state:GetAttribute("Pause") == true or state:GetAttribute("Sound") == false
		for _, each in loops do
			local wanted = if quiet then 0 else each.Wanted
			local sound = each.Sound
			sound.Volume += (wanted - sound.Volume) * math.min(1, delta * FOLLOW)
			sound.PlaybackSpeed += (each.Pitch - sound.PlaybackSpeed) * math.min(1, delta * FOLLOW)
			local playing = sound.Volume > 0.004
			if sound.Playing ~= playing then
				sound.Playing = playing
			end
		end
	end)
end

return Sounds
