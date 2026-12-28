--!strict
-- How Tuft rides the glider down the canyon. The critter's own `Glide` hangs quietly on the ropes; this one steers, and
-- its moments are those of shot 11: the bends of the way, the logs overhead and the open sea behind them.
--
-- It is a clip like the critter's, on the same sheet of numbers, and joins its list under a name of its own.

local Clips = require(script.Parent.Parent.TuftCritter.Clips)

local Moves = {}

local TAU = 2 * math.pi

-- How much faster than the shot the clip runs: the wing takes its sway from the clip's seconds.
Moves.TEMPO = 1.3

local function smooth(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- Seconds of the shot, and how far Tuft leans out to the right by then. Each lean comes a little before the glider
-- banks: it is Tuft who turns it.
local LEANS = { { 0, 0.15 }, { 0.75, 1 }, { 1.75, -1 }, { 2.55, 0.1 }, { 3.3, -0.35 }, { 4.6, 1 }, { 5.2, 1 } }

local function leanAt(seconds: number): number
	for index = 1, #LEANS - 1 do
		local from, to = LEANS[index], LEANS[index + 1]
		if seconds <= to[1] then
			return from[2] + (to[2] - from[2]) * smooth(from[1], to[1], seconds)
		end
	end
	return LEANS[#LEANS][2]
end

local function Steer(clock: number, sheet: Clips.Sheet)
	local seconds = clock / Moves.TEMPO
	local lean = leanAt(seconds)
	-- The logs go by over the wing, and Tuft makes itself small. Then up on the toes, for there is the sea.
	local duck = smooth(2.1, 2.4, seconds) * (1 - smooth(2.75, 3.05, seconds))
	local tall = smooth(2.9, 3.2, seconds) * (1 - smooth(4.2, 4.6, seconds))
	-- A look at the stacks on the right with the whole upper body, so that the face is seen from behind.
	local aside = smooth(3.3, 3.6, seconds) * (1 - smooth(4.2, 4.5, seconds))
	local shake = math.sin(TAU * seconds / 0.31)
	sheet.side = 0.02 * lean
	sheet.up = -0.04 * duck + 0.035 * tall + 0.007 * shake * (1 - duck)
	-- No wider in the duck, or the coat comes through the wicker.
	sheet.squash = -0.05 * tall
	sheet.lean = 9 + 7 * duck - 3 * tall
	sheet.roll = 14 * lean
	sheet.tilt = 7 * lean
	sheet.spin = -7 * lean - 24 * aside
	sheet.twist = -24 * aside
	sheet.bend = 24 * duck
	sheet.nod = -3 + 20 * duck - 5 * tall
	-- The head keeps level and looks where the way goes.
	sheet.cock = -13 * lean
	sheet.turn = -20 * lean * (1 - aside) - 66 * aside
	for _, side in { "L", "R" } do
		local own = if side == "R" then 1 else -1
		-- The hand on the side Tuft leans to is down on the rim, the other high on the rope.
		local rim = math.max(smooth(0.1, 0.7, own * lean), duck)
		sheet["raise" .. side] = (78 - 10 * own * lean) * (1 - rim) + 8 * rim
		sheet["swing" .. side] = 12 + 14 * rim
		sheet["flex" .. side] = 8 + 14 * rim
		sheet["ear" .. side] = 13 * math.sin(TAU * seconds / (0.24 + 0.025 * own)) - 9 * own * lean
		sheet["x" .. side] = 0.012 * own
	end
	-- Folded under Tuft inside the basket: higher its tip lies on the rim, straight down it comes through the floor.
	sheet.tailDrop = 152
	sheet.wind = 0.9
end

-- Puts it on the critter's list.
function Moves.Join()
	Clips.All.CanyonSteer = { Length = 5 * Moves.TEMPO, Loops = false, Speed = 0, Rises = 0, Draw = Steer }
end

return Moves
