--!strict
-- How Tuft catches the acorn in shot 3. The critter's own clip takes the arms down at once, behind a big head; here
-- they reach round the horns, close on the acorn, hold it up over the top of the leap and bring it down before the
-- face while Tuft turns. At the end it is the critter's clip again, number for number.
--
-- It takes the place of the critter's clip under the same name, by which `Actor` knows that Tuft is in the air.

local Clips = require(script.Parent.Parent.TuftCritter.Clips)
local Rig = require(script.Parent.Parent.TuftCritter.Rig)
local Rigging = require(script.Parent.Parent.TuftCritter.Rigging)
local Layout = require(script.Parent.Layout)

local Smooth = Layout.Smooth

local Catch = {}

-- Seconds of the clip: when the paws close on the acorn, and when both arms are the critter's own again.
Catch.CLOSED = 0.49
Catch.HUGGED = 1.36

local function mix(from: number, to: number, share: number): number
	return from + (to - from) * share
end

type Arms = { [string]: number }

-- Worked out from the rig: a palm on each side of the acorn, 1.09 m up over the horns, far enough back that
-- the paws are seen from behind; the same with the paws apart; and 0.62 m up, clear of the nose. The arms are short and
-- the head is big, so for this moment they more than double.
local SHUT: Arms = { swing = 150, raise = 25.7, flex = 10.7, fold = 60, wag = -32.1, long = 1.35, shrug = 0.045, palm = -60, wrist = -40.5, wristWag = 15.5 }
local WIDE: Arms = { swing = 147, raise = 0.8, flex = 35.2, fold = 60, wag = -56, long = 1.34, shrug = 0.0125, palm = -60, wrist = -31.5, wristWag = 28.1 }
local FRONT: Arms = { swing = 105, raise = 42.4, flex = 24.2, fold = 40.2, wag = -52.7, long = 0.73, shrug = 0.045, palm = -52, wrist = -32.3, wristWag = 15.7 }

local own = Clips.All.CatchAcorn.Draw

local function draw(seconds: number, sheet: Clips.Sheet)
	own(seconds, sheet)
	if seconds >= Catch.HUGGED then
		return
	end
	-- The body stays stretched for as long as the arms are up; the legs come down for the landing at 1 second.
	local up: Clips.Sheet = {}
	own(math.min(seconds, Catch.CLOSED), up)
	local down, legs = Smooth(0.76, 1.08, seconds), Smooth(0.74, 0.97, seconds)
	for _, name in { "squash", "lean", "bend", "nod", "laugh" } do
		sheet[name] = mix(up[name], sheet[name], down)
	end
	for _, name in { "yL", "yR", "zL", "zR", "toeL", "toeR" } do
		sheet[name] = up[name] * (1 - legs)
	end
	-- The landing goes through the knees.
	sheet.squash += 0.13 * Smooth(0.98, 1.05, seconds) * (1 - Smooth(1.07, 1.3, seconds))

	local reach, close = Smooth(0.1, 0.36, seconds), Smooth(0.38, Catch.CLOSED, seconds)
	local before, hug = Smooth(0.8, 1.06, seconds), Smooth(1, Catch.HUGGED, seconds)
	for name, held in SHUT do
		local arms = mix(mix(WIDE[name], held, close), FRONT[name], before)
		for _, side in { "L", "R" } do
			local key = name .. side
			local start, stop = up[key] or 0, sheet[key] or 0
			sheet[key] = mix(if seconds < Catch.CLOSED then mix(start, arms, reach) else arms, stop, hug)
		end
	end
end

function Catch.Join()
	Clips.All.CatchAcorn.Draw = draw
end

local FACE = { Smile = 0, Open = 0, Lids = 0, Cheeks = 0, Brows = 0, BrowTilt = 0 }
local GAZE = { Turn = 0, Nod = 0, Weight = 0 }
local STILL = { Near = 0, Far = 0, Older = 0 }
-- The middle of a palm in the space of the hand.
local PALM = Vector3.new(0.02, -0.034, -0.002)
local STEP = 1 / 60

local between: { Vector3 } = {}

local function middle(seconds: number): Vector3
	local sheet: Clips.Sheet = {}
	draw(seconds, sheet)
	local squash = sheet.squash or 0
	local frames = Rigging.Draw(sheet, STILL, FACE, GAZE, seconds, {})
	local palm = frames[Rig.Slots.HandR + 1]:PointToWorldSpace(PALM)
	return Vector3.new(0, palm.Y * (1 - squash), palm.Z * (1 + 0.5 * squash))
end

-- The middle between the paws, from Tuft's feet, so many seconds into the clip. Worked out once for every sixtieth.
function Catch.Between(seconds: number): Vector3
	if #between == 0 then
		for index = 0, math.ceil((Catch.HUGGED - Catch.CLOSED) / STEP) do
			between[index + 1] = middle(Catch.CLOSED + index * STEP)
		end
	end
	local at = math.clamp((seconds - Catch.CLOSED) / STEP, 0, #between - 1)
	local index = math.min(math.floor(at), #between - 2)
	return between[index + 1]:Lerp(between[index + 2], at - index)
end

return Catch
