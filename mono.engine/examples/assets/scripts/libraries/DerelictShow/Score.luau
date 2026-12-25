--!strict
-- What the film sounds like, from the few recordings the examples have. There is no air
-- outside, so nothing there makes a sound of its own: one hears the suit, and the hull
-- through one's boots.
--
-- The storm's low roar, slowed, is the hum of a station. Its wind, let through in the time
-- of slow breaths, is somebody breathing in a helmet. Its debris, slowed, is metal that
-- creaks.
--
-- None of them begins with a blow: even the thunder takes seconds to swell. So all of them
-- run on without end, and a blow is the roar, slowed further, let through at once and dying
-- away. A click is a twentieth of a second of the debris, sped up. Both land on their tick.
local SoundService = game:GetService("SoundService")

type Hit = { At: number, Volume: number }
-- How loud each bed is in a shot, 0 to 1, and when something thuds or clicks.
type Mix = { Hum: number, Air: number, Creak: number, Breath: number, Thuds: { Hit }?, Clicks: { Hit }? }

local OUTSIDE: Mix = { Hum = 0.1, Air = 0, Creak = 0, Breath = 0.55 }
local MIXES: { [number]: Mix } = {
	[1] = { Hum = 0.3, Air = 0, Creak = 0, Breath = 0, Thuds = { { At = 0.6, Volume = 0.5 } } },
	[2] = OUTSIDE,
	[3] = OUTSIDE,
	[4] = { Hum = 0.45, Air = 0.12, Creak = 0.05, Breath = 0.4 },
	-- The screen's LOCK goes to 1. Nothing touches the tug before the cut, so nothing thuds.
	[5] = { Hum = 0.6, Air = 0.12, Creak = 0.2, Breath = 0.45, Clicks = { { At = 2.25, Volume = 0.35 } } },
	[6] = { Hum = 0.3, Air = 0.2, Creak = 0.3, Breath = 0.5 },
	-- The push off the locker.
	[7] = { Hum = 0.3, Air = 0.2, Creak = 0.4, Breath = 0.6, Thuds = { { At = 0.6, Volume = 0.5 } } },
	-- The module comes free.
	[8] = { Hum = 0.65, Air = 0.15, Creak = 0.3, Breath = 0.35, Thuds = { { At = 1.9, Volume = 0.35 } } },
	[9] = { Hum = 0.4, Air = 0.25, Creak = 0.35, Breath = 0.65, Thuds = { { At = 5, Volume = 0.4 } } },
	-- The crate gives way to the palm.
	[10] = { Hum = 0.2, Air = 0, Creak = 0.15, Breath = 0.6, Thuds = { { At = 1.2, Volume = 0.4 } } },
	[11] = { Hum = 0.2, Air = 0, Creak = 0.15, Breath = 0.6 },
	-- The chip sits in its slot, and is let go.
	[12] = { Hum = 0.35, Air = 0.1, Creak = 0.08, Breath = 0.3, Clicks = { { At = 2.65, Volume = 0.5 }, { At = 4, Volume = 0.2 } } },
	-- The key of the wrist unit.
	[13] = { Hum = 0.35, Air = 0.1, Creak = 0.08, Breath = 0.35, Clicks = { { At = 2.5, Volume = 0.45 } } },
	[14] = { Hum = 0.4, Air = 0, Creak = 0, Breath = 0, Thuds = { { At = 3.2, Volume = 0.6 } } },
}
-- Seconds from one breath to the next.
local BREATH = 3.4

local Score = {}

local beds: { [string]: Sound } = {}

local function sound(name: string, file: string, speed: number): Sound
	local made = Instance.new("Sound")
	made.Name = "Derelict" .. name
	made.SoundId = "audio/" .. file
	made.PlaybackSpeed = speed
	made.Looped = true
	made.Volume = 0
	made.Parent = SoundService
	return made
end

function Score.Build()
	beds.Hum = sound("Hum", "tornado-circulation.wav", 0.7)
	beds.Air = sound("Air", "tornado-wind.wav", 0.5)
	beds.Creak = sound("Creak", "tornado-debris.wav", 0.35)
	beds.Breath = sound("Breath", "tornado-wind.wav", 1.25)
	beds.Thud = sound("Thud", "tornado-circulation.wav", 0.35)
	beds.Click = sound("Click", "tornado-debris.wav", 3)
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

-- How far the hits of a shot let a bed through: at once, and then for about `lasts` seconds.
local function struck(hits: { Hit }?, seconds: number, lasts: number): number
	local loud = 0
	for _, hit in hits or {} do
		local since = seconds - hit.At
		if since >= 0 and since < lasts * 5 then
			loud += hit.Volume * math.exp(-since / lasts)
		end
	end
	return loud
end

-- @param open 0 to 1, how far the picture is out of black.
function Score.Step(shot: number, seconds: number, open: number)
	local mix = MIXES[shot] or OUTSIDE
	-- The beds are recorded about 30 dB down, so these reach well over 1.
	beds.Hum.Volume = mix.Hum * open * 1.6
	beds.Air.Volume = mix.Air * open * 4
	beds.Creak.Volume = mix.Creak * open * 2
	beds.Breath.Volume = mix.Breath * open * breathing(seconds) * 5
	beds.Thud.Volume = struck(mix.Thuds, seconds, 0.2) * open * 3
	beds.Click.Volume = struck(mix.Clicks, seconds, 0.012) * open * 8
end

return Score
