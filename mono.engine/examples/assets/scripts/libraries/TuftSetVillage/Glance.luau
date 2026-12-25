--!strict
-- The run of shot 1 with one look back at us over the right shoulder: the way bends to the right there with the camera
-- on its left, so that side shows most of the face, and the lamps of the stall are on it. The feet are the critter's own
-- run, so nothing of the step changes; the chest turns and the head goes on from there, for the neck alone does not come
-- round far enough.

local Clips = require(script.Parent.Parent.TuftCritter.Clips)
local Layout = require(script.Parent.Layout)

local Glance = {}

Glance.CLIP = "VillageGlance"
-- Seconds of the shot: when the head starts to turn and is round, and when it goes back and looks ahead again.
local TURNS, ROUND, BACK, AHEAD = 2.3, 2.62, 3.25, 3.6

local run = Clips.All.Run

local function draw(seconds: number, sheet: Clips.Sheet)
	run.Draw(seconds, sheet)
	-- The clip's clock is the run's, a little slower than the shot's.
	local now = seconds / Glance.Rate
	local round = Layout.Smooth(TURNS, ROUND, now) * (1 - Layout.Smooth(BACK, AHEAD, now))
	if round <= 0 then
		return
	end
	local function toward(name: string, value: number)
		sheet[name] = (sheet[name] or 0) * (1 - round) + value * round
	end
	toward("twist", -46)
	toward("turn", -72)
	toward("nod", -8)
	toward("cock", -7)
	sheet.laugh = 0.7 * round
end

-- Seconds of the run in a second of the shot.
Glance.Rate = 1

function Glance.Join(rate: number)
	Glance.Rate = rate
	Clips.All[Glance.CLIP] = { Length = run.Length, Loops = true, Speed = run.Speed, Rises = run.Rises, Draw = draw }
end

return Glance
