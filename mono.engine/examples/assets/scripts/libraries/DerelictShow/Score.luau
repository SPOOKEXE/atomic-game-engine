--!strict
-- What the film sounds like, from the few recordings the examples have. There is no air
-- outside, so nothing there makes a sound of its own: one hears the suit, and the hull
-- through one's boots.
--
-- The storm's low roar, slowed, is the hum of a station. Its wind, let through in the time
-- of slow breaths, is somebody breathing in a helmet. Its debris, slowed, is metal that
-- creaks, and its thunder, slowed, is something heavy that settles far off.
local SoundService = game:GetService("SoundService")

-- How loud each bed is in a shot, 0 to 1, and when something thuds.
type Mix = { Hum: number, Air: number, Creak: number, Breath: number, Thuds: { { At: number, Volume: number } }? }

local OUTSIDE: Mix = { Hum = 0.1, Air = 0, Creak = 0, Breath = 0.55 }
local MIXES: { [number]: Mix } = {
	[1] = { Hum = 0.3, Air = 0, Creak = 0, Breath = 0, Thuds = { { At = 0.6, Volume = 0.5 } } },
	[2] = OUTSIDE,
	[3] = OUTSIDE,
	[4] = { Hum = 0.45, Air = 0.12, Creak = 0.05, Breath = 0.4 },
	[5] = { Hum = 0.6, Air = 0.12, Creak = 0.2, Breath = 0.45, Thuds = { { At = 4.2, Volume = 0.8 } } },
	[6] = { Hum = 0.3, Air = 0.2, Creak = 0.3, Breath = 0.5 },
	[7] = { Hum = 0.3, Air = 0.2, Creak = 0.4, Breath = 0.6, Thuds = { { At = 0.2, Volume = 0.5 } } },
	[8] = { Hum = 0.65, Air = 0.15, Creak = 0.3, Breath = 0.35, Thuds = { { At = 2.4, Volume = 0.35 } } },
	[9] = { Hum = 0.4, Air = 0.25, Creak = 0.35, Breath = 0.65, Thuds = { { At = 5, Volume = 0.4 } } },
	[10] = { Hum = 0.2, Air = 0, Creak = 0.15, Breath = 0.6, Thuds = { { At = 1.5, Volume = 0.5 } } },
	[11] = { Hum = 0.2, Air = 0, Creak = 0.15, Breath = 0.6 },
	[12] = { Hum = 0.35, Air = 0.1, Creak = 0.08, Breath = 0.3 },
	[13] = { Hum = 0.35, Air = 0.1, Creak = 0.08, Breath = 0.35 },
	[14] = { Hum = 0.4, Air = 0, Creak = 0, Breath = 0, Thuds = { { At = 3.2, Volume = 0.6 } } },
}
-- Seconds from one breath to the next.
local BREATH = 3.4

local Score = {}

local beds: { [string]: Sound } = {}
local thud: Sound? = nil
local lastShot, lastSeconds = 0, 0

local function sound(name: string, file: string, speed: number, looped: boolean): Sound
	local made = Instance.new("Sound")
	made.Name = "Derelict" .. name
	made.SoundId = "audio/" .. file
	made.PlaybackSpeed = speed
	made.Looped = looped
	made.Volume = 0
	made.Parent = SoundService
	return made
end

function Score.Build()
	beds.Hum = sound("Hum", "tornado-circulation.wav", 0.7, true)
	beds.Air = sound("Air", "tornado-wind.wav", 0.5, true)
	beds.Creak = sound("Creak", "tornado-debris.wav", 0.35, true)
	beds.Breath = sound("Breath", "tornado-wind.wav", 1.25, true)
	thud = sound("Thud", "tornado-thunder.wav", 0.45, false)
	for _, bed in beds do
		bed:Play()
	end
end

-- In and out, with a rest after: how open the breath is at a second of the film.
local function breathing(seconds: number): number
	local t = seconds % BREATH / BREATH
	if t < 0.35 then
		return math.sin(t / 0.35 * math.pi) * 0.7
	elseif t > 0.42 and t < 0.85 then
		return math.sin((t - 0.42) / 0.43 * math.pi)
	end
	return 0
end

-- @param open 0 to 1, how far the picture is out of black.
function Score.Step(shot: number, seconds: number, open: number)
	local mix = MIXES[shot] or OUTSIDE
	-- The beds are recorded about 30 dB down, so these reach well over 1.
	beds.Hum.Volume = mix.Hum * open * 1.6
	beds.Air.Volume = mix.Air * open * 4
	beds.Creak.Volume = mix.Creak * open * 2
	beds.Breath.Volume = mix.Breath * open * breathing(seconds) * 5
	-- A cut lands up to a tenth of a second into its shot. What lies further back in a shot that
	-- is entered late has been and is not heard.
	local since = if shot == lastShot and seconds >= lastSeconds then lastSeconds else seconds - 0.11
	local boom = thud
	for _, hit in mix.Thuds or {} do
		if boom ~= nil and hit.At > since and hit.At <= seconds then
			boom.Volume = hit.Volume * 2.5
			boom:Play()
		end
	end
	lastShot, lastSeconds = shot, seconds
end

return Score
