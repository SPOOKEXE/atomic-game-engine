--!strict
-- How Tuft swims before this camera. The critter's own strokes are even on both sides, which from behind or from the
-- front looks like a doll: these have one side ahead of the other all the time.
--
-- They are clips like the critter's, on the same sheet of numbers, and join its list under names of their own.

local Clips = require(script.Parent.Parent.TuftCritter.Clips)

local Strokes = {}

local TAU = 2 * math.pi

local function smooth(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- Legs that kick in turn. `long` is seconds a round, `far` how far a foot goes to the front and the back, `rest` where
-- both hang behind the body, `split` how much further to the front the right one stays, so that they are never level,
-- and `bent` how much a knee draws the foot up as it comes forward.
local function kick(sheet: Clips.Sheet, seconds: number, long: number, far: number, rest: number, split: number, bent: number)
	for index, side in { "L", "R" } do
		local own = if side == "R" then 1 else -1
		local at = TAU * seconds / long + (index - 1) * math.pi
		sheet["z" .. side] = rest + own * split + far * math.sin(at)
		sheet["y" .. side] = -0.035 + bent * (0.5 + 0.5 * math.cos(at - 0.5))
		sheet["x" .. side] = own * (0.055 + 0.02 * math.sin(at + 1))
		sheet["toe" .. side] = 34 - 26 * math.cos(at)
	end
end

-- On the way: the body level, one arm reaches while the other pulls, and the chest rolls with them.
local function Stroke(seconds: number, sheet: Clips.Sheet)
	local long = 1.5
	local turn = TAU * seconds / long
	sheet.swims, sheet.floats, sheet.wind = 1, 1, 0.45
	sheet.lean = 58 + 4 * math.sin(2 * turn)
	sheet.up = 0.12 + 0.02 * math.sin(2 * turn - 0.8)
	sheet.fore = -0.08
	sheet.nod = -34 + 4 * math.sin(2 * turn)
	sheet.roll = 9 * math.sin(turn)
	sheet.twist = 10 * math.sin(turn + 0.4)
	sheet.tilt = 7 * math.sin(turn)
	for index, side in { "L", "R" } do
		local at = (seconds / long + (index - 1) * 0.5) % 1
		-- Out to the side and back for two thirds of a round, then forward again close to the body.
		local pull = smooth(0.05, 0.5, at) * (1 - smooth(0.62, 1, at))
		sheet["swing" .. side] = 104 - 92 * pull
		sheet["raise" .. side] = 48 + 34 * math.sin(math.pi * math.clamp(pull, 0, 1)) + 18 * pull
		sheet["flex" .. side] = 8 + 14 * pull
		sheet["wrist" .. side] = -14 + 30 * pull
	end
	kick(sheet, seconds, 0.75, 0.095, -0.02, 0.055, 0.075)
	sheet.tailWag = 14 * math.sin(turn)
end

-- In one place: leaning, the legs trail behind and tread slowly, the arms hold the balance, never both alike.
local function Hang(seconds: number, sheet: Clips.Sheet)
	local slow = TAU * seconds / 3.1
	sheet.swims, sheet.floats = 1, 1
	sheet.lean = 13 + 4 * math.sin(slow)
	sheet.up = 0.03 * math.sin(slow - 0.6)
	sheet.roll = 4 * math.sin(slow * 0.5)
	sheet.bend = -5
	sheet.nod = -6
	sheet.tilt = 5 * math.sin(slow * 0.5 + 0.8)
	sheet.raiseL, sheet.swingL, sheet.flexL = 40 + 13 * math.sin(slow), 26 + 14 * math.cos(slow), 38 + 10 * math.sin(slow - 0.9)
	sheet.raiseR, sheet.swingR, sheet.flexR = 12 + 13 * math.sin(slow + 2.2), 46 + 16 * math.cos(slow + 2.2), 52 + 12 * math.sin(slow + 1.3)
	kick(sheet, seconds, 1.9, 0.065, -0.03, 0.05, 0.06)
	sheet.tailWag = 10 * math.sin(slow)
end

-- The same with the right hand up beside the head, waving at whoever it looks at.
local function Greet(seconds: number, sheet: Clips.Sheet)
	Hang(seconds, sheet)
	local up = smooth(0, 0.45, seconds)
	local shake = math.sin(TAU * seconds / 0.7)
	local function toward(name: string, value: number)
		sheet[name] = (sheet[name] or 0) + (value - (sheet[name] or 0)) * up
	end
	toward("raiseR", 84 + 5 * shake)
	toward("swingR", 10)
	toward("flexR", 10)
	toward("wagR", 37 + 22 * shake)
	toward("wristWagR", 18 * math.sin(TAU * seconds / 0.7 - 0.8))
	toward("palmR", 85)
	-- The other arm goes down out of the way.
	toward("raiseL", 4)
	toward("swingL", 30)
	toward("tilt", -6)
	toward("cock", 9)
end

local clips: { [string]: Clips.Clip } = {
	SeaStroke = { Length = 1.5, Loops = true, Speed = 0, Rises = 0, Draw = Stroke },
	SeaHang = { Length = 6.2, Loops = true, Speed = 0, Rises = 0, Draw = Hang },
	SeaGreet = { Length = 6.2, Loops = false, Speed = 0, Rises = 0, Draw = Greet },
}

-- Puts them on the critter's list.
function Strokes.Join()
	for name, clip in clips do
		Clips.All[name] = clip
	end
end

return Strokes
