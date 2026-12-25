--!strict
-- What Tuft can do. Every clip is a function of its own seconds and nothing else.
--
-- A clip fills a sheet of named numbers, in degrees and metres, that `Rigging` turns into joints.
-- Numbers blend and difference where frames would not: `Lag` reads the same clip a moment ago to
-- let ears, tail and belly come after the body, so they need no state and a cut can land anywhere.
--
-- The path carries Tuft over the ground. The hops of `HopStone`, `Bounce` and `Cheer` are in the
-- clip, whose feet stand still on the spot between hops when the path runs at the clip's speed.

local Clips = {}

export type Clip = {
	-- Seconds of one round, or until a clip that plays once has settled.
	Length: number,
	Loops: boolean,
	-- Metres a second at which the feet do not slide. Play a path of another speed with the clip's
	-- seconds scaled by path speed over this.
	Speed: number,
	-- How high the clip lifts the feet by itself. Everything else is the path's.
	Rises: number,
	-- Seconds at which the feet leave the ground, and touch it. The path should agree.
	Leaves: number?,
	Lands: number?,
	Draw: (seconds: number, sheet: Sheet) -> (),
}

-- Names: `up`, `fore`, `side` move the hips. `lean`, `spin`, `roll` turn them: forward, left,
-- towards Tuft's right, and `barrel` turns the whole body about its own length, to the left. `bend`, `twist`, `tilt` turn the chest and `nod`, `turn`, `cock` the head the same way.
-- Arms: `swing` forward, `raise` out to the side from where they hang, 40 degrees out already, `flex` the elbow, `fold` inward, `wrist`.
-- `palm` turns the hand to the front, `wag` and `wristWag` bend forearm and hand sideways, `shrug` moves the shoulder
-- ahead, in metres, and `long` is the share by which an arm lengthens to reach. `laugh` opens the mouth.
-- `grip` puts a hand on the ground instead, at `gripX` from the middle line, `gripY` up and `gripZ` ahead, and `peak`
-- over the brow. Both go from 0, the arm's angles, to 1.
-- Feet: `x`, `y`, `z` from where they rest, forward being `z`, and `toe` down.
export type Sheet = { [string]: number }

local TAU = 2 * math.pi

local function Smooth(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

local function Mix(a: number, b: number, t: number): number
	return a + (b - a) * t
end

-- A swing that dies away after `from`: 0, up to one, over and settled.
local function Ring(seconds: number, from: number, rate: number, fade: number): number
	local since = seconds - from
	return if since <= 0 then 0 else math.sin(since * rate) * math.exp(-since * fade)
end

local function Both(sheet: Sheet, name: string, value: number)
	sheet[name .. "L"] = value
	sheet[name .. "R"] = value
end

local function Add(sheet: Sheet, name: string, value: number)
	sheet[name] = (sheet[name] or 0) + value
end

-- A gait of two feet. `ground` is the share of a round each foot stands for, and `lift` how high it goes in
-- between. With `throw` the feet are thrown out before and behind, as in a run: 1 keeps their speed.
local function Gait(sheet: Sheet, round: number, reach: number, ground: number, lift: number, throw: number?)
	for index, side in { "L", "R" } do
		local at = (round + (index - 1) * 0.5) % 1
		if at < ground then
			local t = at / ground
			sheet["z" .. side] = Mix(reach / 2, -reach / 2, t)
			sheet["y" .. side] = 0
			sheet["toe" .. side] = Mix(-16, 0, Smooth(0, 0.25, t)) + 34 * Smooth(0.7, 1, t)
		else
			local t = (at - ground) / (1 - ground)
			if throw == nil then
				sheet["z" .. side] = Mix(-reach / 2, reach / 2, Smooth(0.02, 0.92, t))
				sheet["y" .. side] = lift * math.sin(math.pi * t) * (1.25 - 0.5 * t)
				sheet["toe" .. side] = Mix(34, -16, Smooth(0.1, 0.8, t)) + 30 * math.sin(math.pi * t) * (1 - t)
			else
				-- A runner's foot leaves as fast as the ground does, so it flies on behind before it comes
				-- forward, and reaches out ahead before it lands. The heel is highest behind.
				local along = t * t * (3 - 2 * t)
				local carried = -throw * reach * (1 - ground) / ground * (t * (1 - t) * (1 - 2 * t))
				sheet["z" .. side] = Mix(-reach / 2, reach / 2, along) + carried
				sheet["y" .. side] = lift * math.sin(math.pi * t ^ 0.72) * (1.2 - 0.55 * t)
				sheet["toe" .. side] = Mix(34, -16, Smooth(0.25, 0.8, t)) + 38 * math.sin(math.pi * math.min(t * 1.5, 1))
			end
		end
	end
end

-- A scamper: body thrown forward, both feet off the ground twice a round, head held still. `armsAt` is
-- where the arms are held, in degrees forward, and `armSwing` how far they pump about it.
-- `bounce` and `hop` are how far the body goes up and down on the ground and in the air, `lift` the feet.
local function Runner(length: number, speed: number, ground: number, bounce: number, hop: number, lift: number, lean: number, armsAt: number, armSwing: number)
	return function(seconds: number, sheet: Sheet)
		local round = (seconds / length) % 1
		Gait(sheet, round, speed * length * ground, ground, lift, 1.15)
		-- Between one foot's push and the other's landing.
		local flight = math.max((round % 0.5 - ground) / (0.5 - ground), 0)
		local air = 4 * hop * flight * (1 - flight)
		sheet.yL += air
		sheet.yR += air
		-- Lowest just after each foot lands, and in the air between.
		local beat = 2 * TAU * (round - ground * 0.42)
		local step = TAU * (round - ground * 0.5)
		sheet.up = -bounce * math.cos(beat) + bounce * 0.35 + air * 0.6
		sheet.squash = 0.036 * math.cos(beat - 0.35)
		sheet.fore = 0.012 * math.sin(beat)
		sheet.side = -0.014 * math.cos(step)
		sheet.lean = lean + 3 * math.sin(beat + 0.4)
		sheet.roll = -5.5 * math.cos(step)
		sheet.spin = -9 * math.cos(step + 0.35)
		sheet.twist = 17 * math.cos(step + 0.1)
		sheet.tilt = 3.5 * math.cos(step - 0.3)
		sheet.bend = 5 + 3 * math.sin(beat + 0.9)
		-- The head undoes what the body does, so the eyes stay on the way ahead.
		sheet.nod = -lean * 0.8 - 5 - 3 * math.sin(beat + 0.6)
		sheet.turn = 9 * math.cos(step + 0.35) - 17 * math.cos(step + 0.1)
		sheet.cock = 2.5 * math.cos(step - 0.3)
		for index, side in { "L", "R" } do
			-- Each arm goes with the other foot.
			local swing = math.cos(step + (index - 1) * math.pi + math.pi - 0.2)
			sheet["swing" .. side] = armsAt + armSwing * swing
			sheet["raise" .. side] = 16 + 10 * math.abs(swing)
			sheet["flex" .. side] = armSwing * (0.95 + 0.5 * math.cos(step + (index - 1) * math.pi + math.pi - 0.75))
			sheet["fold" .. side] = 14 * math.max(swing, 0)
			sheet["wrist" .. side] = -14 * math.cos(step + (index - 1) * math.pi + math.pi - 1.3)
		end
		-- The tail comes a little after the hips and rests at each end of its swing. Its root goes 25 degrees to the
		-- side, its middle 42 and its tip 56, each later than the one before, so all of it stays behind the hips.
		local function Swung(late: number): number
			local swing = math.cos(step + 0.35 - late)
			return swing * (1.5 - 0.5 * swing * swing)
		end
		local root, middle, tip = 25 * Swung(0.5), 42 * Swung(0.95), 56 * Swung(1.4)
		sheet.tailWag = root
		sheet.tailFar = middle - 1.8 * root
		sheet.tailTip = tip - middle - 0.7 * root
		sheet.wind = speed / 2.7
	end
end

-- Hops on the spot of the path: still for `ground` seconds, then over to the next.
local function Hopper(length: number, speed: number, ground: number, height: number, deep: number, arms: number)
	return function(seconds: number, sheet: Sheet)
		local round = math.floor(seconds / length)
		local at = seconds - round * length
		local side = if round % 2 == 0 then 1 else -1
		local air = math.clamp((at - ground) / (length - ground), 0, 1)
		local flying = at > ground
		-- Where the body is, less where an even walk along the path would have it.
		sheet.fore = speed * length * air - speed * at
		local arc = 4 * height * air * (1 - air)
		local landing = if flying then 0 else math.exp(-at * 9) * math.cos(at * 13)
		local crouch = if flying then 0 else math.sin(math.pi * math.clamp(at / ground, 0, 1)) ^ 1.2
		local push = Smooth(ground - 0.05, ground, at) * (1 - Smooth(ground, ground + 0.16, at))
		sheet.up = arc - deep * crouch - 0.012 * landing
		sheet.squash = deep * 1.7 * crouch - 0.085 * push - 0.05 * Smooth(0.82, 1, air) + 0.02 * landing
		local tuck = math.sin(math.pi * Smooth(0.05, 0.95, air))
		sheet.lean = 6 + 15 * crouch + 9 * push - 12 * Smooth(0.6, 1, air)
		sheet.bend = 10 * crouch - 6 * push + 6 * tuck
		sheet.nod = -8 * crouch + 9 * tuck + 8 * Smooth(0.6, 1, air)
		sheet.roll = 5 * side * tuck
		sheet.cock = -6 * side * tuck
		sheet.spin = 7 * side * tuck
		for _, foot in { "L", "R" } do
			local own = if foot == "R" then side else -side
			sheet["y" .. foot] = arc + tuck * (0.05 + 0.028 * own)
			sheet["z" .. foot] = sheet.fore + tuck * (0.045 * own) + 0.05 * Smooth(0.7, 1, air) - 0.05 * Smooth(0.02, 0.2, air) * (1 - Smooth(0.2, 0.7, air))
			sheet["toe" .. foot] = 42 * Smooth(0, 0.12, air) * (1 - Smooth(0.35, 0.8, air)) - 14 * Smooth(0.7, 0.95, air)
			sheet["swing" .. foot] = Mix(-38, 24, Smooth(ground - 0.1, ground + 0.08, at)) * (if flying then 1 - 0.7 * Smooth(0.5, 1, air) else 1)
			sheet["raise" .. foot] = 16 + 20 * crouch + arms * tuck + 14 * own * tuck
			sheet["flex" .. foot] = 40 - 14 * tuck + 22 * crouch
		end
		if not flying then
			Both(sheet, "z", sheet.fore)
		end
		sheet.wind = 0.4 * tuck
	end
end

local function Breathe(seconds: number, sheet: Sheet)
	local breath = math.sin(TAU * seconds / 3.2)
	Add(sheet, "squash", -0.012 * breath)
	Add(sheet, "bend", -1.5 * breath)
	Add(sheet, "raiseL", 1.8 * breath)
	Add(sheet, "raiseR", 1.8 * breath)
end

local function Stand(seconds: number, sheet: Sheet)
	Both(sheet, "swing", 5)
	Both(sheet, "raise", 6)
	Both(sheet, "flex", 18)
	Breathe(seconds, sheet)
end

local function Idle(seconds: number, sheet: Sheet)
	Stand(seconds, sheet)
	-- Weight goes from foot to foot over two breaths, and the head finds things to look at.
	local shift = math.sin(TAU * seconds / 6.4)
	sheet.side = 0.018 * shift
	sheet.roll = -3 * shift
	sheet.tilt = 3.5 * shift
	sheet.cock = 4 * math.sin(TAU * (seconds / 6.4 - 0.12))
	local gaze = seconds % 6.4
	sheet.turn = 20 * (Smooth(1.0, 1.35, gaze) - Smooth(2.7, 3.05, gaze)) - 16 * (Smooth(4.1, 4.4, gaze) - Smooth(5.5, 5.85, gaze))
	sheet.nod = -5 * (Smooth(1.0, 1.4, gaze) - Smooth(2.7, 3.1, gaze)) + 3 * math.sin(TAU * seconds / 3.2 - 0.5)
	-- An ear flicks now and then.
	sheet.earR = 16 * Ring(seconds % 3.2, 2.1, 26, 7)
	sheet.earL = 12 * Ring(seconds % 6.4, 5.3, 26, 7)
	sheet.tailWag = 9 * math.sin(TAU * seconds / 1.6)
	sheet.swingL += 2 * shift
	sheet.swingR -= 2 * shift
end

local function Jump(seconds: number, sheet: Sheet)
	local crouch = Smooth(0, 0.12, seconds) * (1 - Smooth(0.15, 0.22, seconds))
	local push = Smooth(0.15, 0.22, seconds) * (1 - Smooth(0.26, 0.5, seconds))
	local tuck = Smooth(0.28, 0.5, seconds)
	sheet.up = -0.055 * crouch
	sheet.squash = 0.17 * crouch - 0.13 * push
	sheet.lean = 20 * crouch + 8 * push + 4 * tuck
	sheet.bend = 10 * crouch - 9 * push + 5 * tuck
	sheet.nod = -4 * crouch - 14 * push + 2 * tuck
	Both(sheet, "swing", Mix(Mix(5, -58, crouch), 40, Smooth(0.15, 0.27, seconds)))
	Both(sheet, "raise", 10 + 16 * crouch + 62 * Smooth(0.16, 0.34, seconds) - 8 * tuck + 5 * math.sin(seconds * 9) * tuck)
	Both(sheet, "flex", 22 + 26 * crouch + 6 * tuck)
	for _, foot in { "L", "R" } do
		local own = if foot == "R" then 1 else -1
		sheet["y" .. foot] = tuck * (0.055 + 0.03 * own)
		sheet["z" .. foot] = -0.03 * push + tuck * 0.05 * own
		sheet["toe" .. foot] = 45 * push + 14 * tuck
	end
	sheet.rush = 2.6 * push + 1.6 * tuck * (1 - Smooth(0.5, 0.9, seconds))
	sheet.wind = 0.6 * Smooth(0.2, 0.4, seconds)
end

-- The same leap with the arms thrown wide, for who sees Tuft from behind: there arms held ahead are stubs.
local function LeapWide(seconds: number, sheet: Sheet)
	Jump(seconds, sheet)
	local wide = Smooth(0.16, 0.31, seconds)
	for _, side in { "L", "R" } do
		local own = if side == "R" then 1 else -1
		sheet["swing" .. side] = Mix(sheet["swing" .. side], 2, wide)
		sheet["raise" .. side] = Mix(sheet["raise" .. side], 66 + 5 * math.sin(seconds * 9 + own), wide)
		sheet["flex" .. side] = Mix(sheet["flex" .. side], 5, wide)
		sheet["long" .. side] = 0.18 * wide
	end
end

local function Fall(seconds: number, sheet: Sheet)
	local flap = math.sin(TAU * seconds / 0.4)
	sheet.squash = -0.045
	sheet.lean = -4 + 2 * math.sin(TAU * seconds / 0.8)
	sheet.nod = 12
	sheet.roll = 3 * math.sin(TAU * seconds / 0.8)
	sheet.raiseL = 86 + 11 * flap
	sheet.raiseR = 86 - 11 * math.sin(TAU * seconds / 0.4 + 0.9)
	Both(sheet, "swing", 8)
	Both(sheet, "flex", 16)
	for _, foot in { "L", "R" } do
		local own = if foot == "R" then 1 else -1
		sheet["y" .. foot] = 0.03 + 0.018 * own * flap
		sheet["z" .. foot] = 0.035 * own * math.sin(TAU * seconds / 0.4 + 0.5) + 0.02
		sheet["toe" .. foot] = 10
	end
	sheet.rush = -3
end

local function Land(seconds: number, sheet: Sheet)
	Stand(seconds, sheet)
	local hit = math.exp(-seconds * 7.5)
	local deep = Smooth(0, 0.07, seconds) * hit * 1.7
	local over = Ring(seconds, 0.2, 12, 6)
	sheet.up = -0.075 * deep + 0.012 * over
	Add(sheet, "squash", 0.25 * deep - 0.07 * over)
	sheet.lean = 20 * deep - 3 * over
	sheet.bend = (sheet.bend or 0) + 9 * deep
	sheet.nod = 15 * Ring(seconds, 0.03, 13, 6)
	local arms = 1 - Smooth(0, 0.16, seconds)
	Both(sheet, "raise", 6 + 76 * arms + 26 * deep)
	Both(sheet, "swing", 5 - 26 * deep)
	sheet.xL, sheet.xR = -0.014 * deep, 0.014 * deep
	sheet.rush = -3 * (1 - Smooth(0, 0.05, seconds)) + 5 * Ring(seconds, 0.05, 14, 5)
end

local function Climb(seconds: number, sheet: Sheet)
	local round = TAU * seconds / 0.9
	sheet.lean = 9
	sheet.nod = -17
	sheet.fore = 0.03
	sheet.roll = 7 * math.sin(round)
	sheet.twist = 11 * math.sin(round)
	sheet.up = 0.014 * math.sin(2 * round)
	sheet.squash = 0.035 * math.sin(2 * round + 0.6)
	for index, side in { "L", "R" } do
		local reach = math.sin(round + (index - 1) * math.pi)
		sheet["swing" .. side] = 118 + 38 * reach
		sheet["raise" .. side] = 6
		sheet["flex" .. side] = 34 - 26 * reach
		sheet["y" .. side] = 0.045 - 0.055 * reach
		sheet["z" .. side] = 0.075
		sheet["toe" .. side] = -18
	end
	sheet.tailWag = 14 * math.sin(round)
end

local function Wade(seconds: number, sheet: Sheet)
	local length = 0.86
	local round = (seconds / length) % 1
	Gait(sheet, round, 1.15 * length * 0.52, 0.52, 0.12)
	local step = TAU * (round - 0.26)
	sheet.up = 0.012 * math.cos(2 * step + math.pi)
	sheet.squash = 0.03 * math.cos(2 * step)
	sheet.lean = 9
	sheet.nod = -9
	sheet.side = -0.02 * math.cos(step)
	sheet.roll = -9 * math.cos(step)
	sheet.twist = 14 * math.cos(step)
	sheet.tilt = 5 * math.cos(step)
	sheet.cock = 4 * math.cos(step - 0.5)
	for index, side in { "L", "R" } do
		local swing = math.cos(step + (index - 1) * math.pi + math.pi)
		sheet["raise" .. side] = 52 + 9 * swing
		sheet["swing" .. side] = 8 + 20 * swing
		sheet["flex" .. side] = 34 + 8 * swing
	end
end

local function Swim(seconds: number, sheet: Sheet)
	local at = (seconds / 1.2) % 1
	-- Reach, pull and glide: the kick comes with the reach.
	local pull = Smooth(0.08, 0.42, at) * (1 - Smooth(0.52, 0.82, at))
	local kick = Smooth(0.5, 0.72, at) * (1 - Smooth(0.78, 0.98, at))
	sheet.swims = 1
	sheet.lean = 72 - 9 * pull + 5 * kick
	sheet.up = 0.14 + 0.02 * math.sin(TAU * at)
	sheet.fore = -0.12
	sheet.squash = 0.04 * pull - 0.07 * kick
	sheet.nod = -46 + 10 * pull
	sheet.roll = 3 * math.sin(TAU * seconds / 2.4)
	Both(sheet, "swing", 152 - 88 * pull)
	Both(sheet, "raise", 6 + 62 * math.sin(math.pi * math.clamp(pull, 0, 1)) + 14 * pull)
	Both(sheet, "flex", 12 + 44 * pull)
	for _, foot in { "L", "R" } do
		local own = if foot == "R" then 1 else -1
		local draw = Smooth(0.3, 0.6, at) * (1 - Smooth(0.62, 0.76, at))
		sheet["y" .. foot] = 0.075 * draw
		sheet["x" .. foot] = own * (0.03 * draw + 0.05 * kick)
		sheet["z" .. foot] = -0.03 + 0.02 * own * math.sin(TAU * at)
		sheet["toe" .. foot] = 58 - 50 * draw
	end
	sheet.wind = 0.6
	sheet.floats = 1
end

local function SwimIdle(seconds: number, sheet: Sheet)
	local slow = TAU * seconds / 2.4
	sheet.swims = 1
	sheet.lean = 9 + 4 * math.sin(slow)
	sheet.up = 0.028 * math.sin(slow - 0.6)
	sheet.roll = 5 * math.sin(slow / 2)
	sheet.nod = -5
	sheet.cock = -5 * math.sin(slow / 2 - 0.5)
	for index, side in { "L", "R" } do
		local wave = slow + (index - 1) * 0.5
		sheet["raise" .. side] = 46 + 17 * math.sin(wave)
		sheet["swing" .. side] = 17 + 12 * math.cos(wave)
		sheet["flex" .. side] = 34 + 14 * math.sin(wave - 0.9)
		sheet["wrist" .. side] = 18 * math.sin(wave - 1.4)
		local kick = slow * 2 + (index - 1) * math.pi
		sheet["z" .. side] = 0.055 * math.sin(kick)
		sheet["y" .. side] = 0.022 + 0.02 * math.cos(kick)
		sheet["toe" .. side] = 34 - 14 * math.sin(kick)
	end
	sheet.floats = 1
end

-- Over the edge and head first into the air. Then the arms go out to the sides and Tuft falls free: everything loose
-- flutters, the legs kick in turn, and the body rolls slowly one way and back. At 2.2 seconds a look to the right.
local function Dive(seconds: number, sheet: Sheet)
	local over = Smooth(0.05, 0.55, seconds)
	local free = Smooth(0.45, 0.85, seconds)
	local aside = Smooth(2, 2.2, seconds) * (1 - Smooth(2.62, 2.85, seconds))
	local sway = math.sin(TAU * (seconds - 0.6) / 2.3) * free
	sheet.swims = over
	sheet.squash = 0.12 * Smooth(0, 0.08, seconds) * (1 - Smooth(0.08, 0.18, seconds)) - 0.09 * over
	-- About the middle of the body, which stays where a standing Tuft has it.
	sheet.lean = 128 * over
	sheet.up = 0.24 * over
	sheet.fore = -0.1 * over
	sheet.bend = 12 * over * (1 - Smooth(0.5, 1, seconds))
	-- Head and chest share the look, about half each. A head that goes further alone looks twisted off from above.
	sheet.nod = -26 * over
	sheet.turn = -36 * aside - 10 * sway * (1 - aside)
	sheet.roll = 4 * math.sin(TAU * seconds / 1.1) * over
	sheet.barrel = 23 * sway
	sheet.twist = 9 * math.sin(TAU * (seconds - 0.75) / 2.3) * free * (1 - aside) - 34 * aside
	for index, side in { "L", "R" } do
		local own = if side == "R" then 1 else -1
		local flap = math.sin(TAU * seconds / 0.36 + (index - 1) * 1.1)
		-- Two beats that never meet again, or it looks like wings.
		local shake = 0.7 * flap + 0.5 * math.sin(TAU * seconds / 0.23 + own)
		local kick = TAU * seconds / 0.52 + (index - 1) * math.pi
		sheet["swing" .. side] = Mix(Mix(-30, 118, over) + 3 * flap * over, -4 + 14 * math.sin(TAU * seconds / 0.47 + own), free)
		-- The arm on the side that goes down reaches out for the balance.
		sheet["raise" .. side] = Mix(Mix(20, 46, over) + 6 * flap * over, 74 + 17 * shake - 10 * own * sway, free)
		sheet["flex" .. side] = 14 + 10 * shake * free
		sheet["wrist" .. side] = -16 * math.sin(TAU * seconds / 0.36 + (index - 1) * 1.1 - 1) * free
		sheet["z" .. side] = Mix(-0.035 * over + 0.016 * flap * over, -0.02 + 0.062 * math.sin(kick), free)
		sheet["y" .. side] = 0.01 * over + 0.012 * (0.5 + 0.5 * math.cos(kick)) * free
		sheet["toe" .. side] = 58 * over - 20 * math.cos(kick) * free
		sheet["ear" .. side] = 15 * math.sin(TAU * seconds / (0.21 + 0.02 * own)) * free
	end
	-- The arm on that side reaches out to what Tuft looks at, clear of the head: before the face the hand looks like a snout.
	sheet.raiseR = Mix(sheet.raiseR, 40, aside)
	sheet.swingR = Mix(sheet.swingR, -30, aside)
	sheet.flexR = Mix(sheet.flexR, 4, aside)
	sheet.tailWag = 18 * math.sin(TAU * seconds / 0.7) * free
	-- The wind of the fall blows it up towards the feet, off the pack.
	sheet.tailDrop = 105 * Smooth(0.1, 0.4, seconds)
	sheet.rush = -3 * over
	sheet.wind = 0.8 * over
end

local function Glide(seconds: number, sheet: Sheet)
	local slow = TAU * seconds / 3
	sheet.up = 0.005 * math.sin(2 * slow)
	sheet.lean = 7 + 2 * math.sin(slow)
	sheet.roll = 3.5 * math.sin(slow - 0.4)
	sheet.nod = -2 + 2 * math.sin(slow - 1)
	sheet.cock = -4 * math.sin(slow - 0.9)
	sheet.turn = 9 * math.sin(slow / 2)
	-- Both hands up on the ropes.
	Both(sheet, "swing", 12)
	Both(sheet, "raise", 74)
	Both(sheet, "flex", 8)
	sheet.xL, sheet.xR = -0.012, 0.012
	-- Folded under Tuft inside the basket: higher its tip lies on the rim, straight down it comes through the floor.
	sheet.tailDrop = 152
	sheet.wind = 0.9
end

local function Sit(seconds: number, sheet: Sheet)
	Breathe(seconds, sheet)
	local down = Smooth(0.12, 0.62, seconds)
	local plop = math.exp(-math.max(seconds - 0.6, 0) * 8) * Smooth(0.52, 0.64, seconds)
	sheet.up = -0.118 * down
	Add(sheet, "squash", 0.03 * down + 0.13 * plop)
	sheet.lean = 24 * Smooth(0, 0.25, seconds) * (1 - Smooth(0.35, 0.7, seconds)) - 5 * down
	Add(sheet, "bend", 5 * down)
	sheet.nod = -5 * down + 7 * Ring(seconds, 0.6, 11, 6)
	local later = Smooth(0.9, 1.6, seconds)
	sheet.turn = 11 * math.sin(TAU * seconds / 7) * later
	sheet.cock = 5 * math.sin(TAU * seconds / 9 + 1) * later
	for _, foot in { "L", "R" } do
		local own = if foot == "R" then 1 else -1
		sheet["z" .. foot] = 0.175 * down
		sheet["y" .. foot] = 0.024 * down
		sheet["x" .. foot] = own * 0.045 * down
		sheet["toe" .. foot] = -62 * down + 5 * math.sin(TAU * seconds / 2.2 + own) * later
		sheet["swing" .. foot] = Mix(5, 20, down) - 30 * Smooth(0.1, 0.35, seconds) * (1 - Smooth(0.45, 0.8, seconds))
		sheet["raise" .. foot] = (sheet["raise" .. foot] or 0) + 10 + 24 * Smooth(0.1, 0.35, seconds) * (1 - Smooth(0.6, 0.9, seconds))
		sheet["flex" .. foot] = 28
	end
	-- Wind on the ears.
	sheet.earL = 7 * math.sin(TAU * seconds / 1.9) + 4 * math.sin(TAU * seconds / 0.83)
	sheet.earR = 7 * math.sin(TAU * seconds / 1.9 + 0.7) + 4 * math.sin(TAU * seconds / 0.71)
	sheet.wind = 0.25 * later
	sheet.tailWag = 8 * math.sin(TAU * seconds / 2.6) * later
end

-- The right hand up and waving, `period` seconds from side to side and back, its palm to the front.
local function WaveHand(sheet: Sheet, seconds: number, weight: number, period: number)
	local shake = math.sin(TAU * seconds / period)
	sheet.raiseR = Mix(sheet.raiseR or 0, 62 + 11 * math.sin(TAU * seconds / period - 0.4), weight)
	sheet.palmR = 85 * weight
	sheet.swingR = Mix(sheet.swingR or 0, 12, weight)
	sheet.flexR = Mix(sheet.flexR or 0, 8, weight)
	sheet.wagR = (50 * shake + 10) * weight
	sheet.wristWagR = 24 * math.sin(TAU * seconds / period - 0.8) * weight
	Add(sheet, "cock", 9 * weight)
	Add(sheet, "tilt", -5 * weight)
	Add(sheet, "roll", -2.5 * weight + 1.5 * math.sin(TAU * seconds / (2 * period)) * weight)
end

local function Wave(seconds: number, sheet: Sheet)
	Stand(seconds, sheet)
	WaveHand(sheet, seconds, Smooth(0, 0.22, seconds), 0.42)
	sheet.tailWag = 13 * math.sin(TAU * seconds / 0.6)
end

-- Afloat, with a slow wave: water holds the arm back.
local function SwimWave(seconds: number, sheet: Sheet)
	SwimIdle(seconds, sheet)
	WaveHand(sheet, seconds, Smooth(0, 0.5, seconds), 0.8)
end

local cheerHop = Hopper(0.62, 0, 0.24, 0.13, 0.05, 30)
local function Cheer(seconds: number, sheet: Sheet)
	cheerHop(seconds, sheet)
	for index, side in { "L", "R" } do
		local shake = math.sin(TAU * seconds / 0.31 + (index - 1) * 1.2)
		sheet["raise" .. side] = 84 + 12 * shake
		sheet["swing" .. side] = 14
		sheet["flex" .. side] = 24 + 13 * shake
	end
	sheet.nod = (sheet.nod or 0) - 11
	sheet.laugh = 1
	sheet.tailWag = 15 * math.sin(TAU * seconds / 0.31)
end

local function CatchAcorn(seconds: number, sheet: Sheet)
	local reach = Smooth(0.12, 0.4, seconds)
	local hug = Smooth(0.5, 0.78, seconds)
	local crouch = Smooth(0, 0.1, seconds) * (1 - Smooth(0.12, 0.2, seconds))
	sheet.squash = 0.14 * crouch - 0.11 * reach * (1 - hug) + 0.05 * Ring(seconds, 0.6, 13, 5)
	sheet.lean = 14 * crouch - 11 * reach * (1 - hug) + 4 * hug
	sheet.bend = -9 * reach * (1 - hug) + 5 * hug
	sheet.nod = -25 * reach * (1 - hug) + 13 * hug * (1 - Smooth(1.15, 1.45, seconds))
	-- At the end a palm lies on each side of the acorn, 0.12 m from its middle, with the fingers round its
	-- front. The angles were worked out for an acorn of 0.1 m at 0.365 m up and 0.335 m ahead of the feet.
	Both(sheet, "swing", Mix(Mix(-24, 158, reach), 62, hug))
	Both(sheet, "raise", Mix(Mix(12, 8, reach), -60, hug))
	Both(sheet, "flex", Mix(16, 23, hug))
	Both(sheet, "fold", Mix(12 * reach, 26, hug))
	Both(sheet, "wag", -72 * hug)
	Both(sheet, "long", 0.3 * hug)
	Both(sheet, "shrug", 0.045 * hug)
	Both(sheet, "palm", -41 * hug)
	Both(sheet, "wrist", -33 * hug)
	Both(sheet, "wristWag", 50 * hug)
	sheet.laugh = 0.6 * reach + 0.4 * hug
	for _, foot in { "L", "R" } do
		local own = if foot == "R" then 1 else -1
		local air = reach * (1 - hug)
		sheet["y" .. foot] = air * (0.045 + 0.035 * own)
		sheet["z" .. foot] = air * 0.05 * own
		sheet["toe" .. foot] = 40 * air
	end
	sheet.rush = 2.4 * reach * (1 - Smooth(0.4, 0.6, seconds)) - 2 * Smooth(0.5, 0.6, seconds) * (1 - Smooth(0.7, 0.8, seconds))
	sheet.tailWag = 13 * math.sin(TAU * seconds / 0.5) * hug
	if hug > 0 then
		sheet.cock = 6 * hug * math.sin(TAU * seconds / 1.8)
	end
end

local run = Runner(0.44, 2.7, 0.29, 0.019, 0.045, 0.12, 17, 4, 60)
-- The arms stream behind.
local sprint = Runner(0.36, 4, 0.21, 0.021, 0.06, 0.13, 25, -58, 17)
local function ArmsOut(seconds: number, sheet: Sheet)
	run(seconds, sheet)
	local bank = math.sin(TAU * seconds / 1.76)
	for index, side in { "L", "R" } do
		local own = if index == 1 then -1 else 1
		sheet["raise" .. side] = 62 - 17 * own * bank + 5 * math.sin(TAU * seconds / 0.44 - 0.8)
		sheet["swing" .. side] = 0
		sheet["flex" .. side] = 6
		sheet["fold" .. side] = 0
		sheet["wrist" .. side] = 0
	end
	sheet.twist = (sheet.twist or 0) * 0.35
	sheet.roll = (sheet.roll or 0) * 0.5 + 9 * bank
	sheet.cock = -7 * bank
end

-- The run with both arms held low and a little back, as wings that glide: they stay clear of the face from the
-- side too, where the arms of `ArmsOut` cross it.
local function WingsLow(seconds: number, sheet: Sheet)
	ArmsOut(seconds, sheet)
	local bank = math.sin(TAU * seconds / 1.76)
	for index, side in { "L", "R" } do
		local own = if index == 1 then -1 else 1
		sheet["raise" .. side] = 24 - 8 * own * bank + 4 * math.sin(TAU * seconds / 0.44 - 0.8)
		sheet["swing" .. side] = -24
		sheet["long" .. side] = 0.08
	end
end

-- The run with both arms out level as wings, for a camera beside the face: the arm on the side that goes down drops
-- less than the other rises, and both stay a little behind the shoulders, so no hand comes up before the mouth.
local function WingsWide(seconds: number, sheet: Sheet)
	ArmsOut(seconds, sheet)
	local slow = TAU * seconds / 1.76
	sheet.lean = (sheet.lean or 0) + 6
	sheet.nod = (sheet.nod or 0) - 6
	sheet.roll = (sheet.roll or 0) * 0.6
	for index, side in { "L", "R" } do
		local own = if index == 1 then -1 else 1
		sheet["raise" .. side] = 43 - 6 * own * math.sin(slow) + 2 * math.sin(2 * slow + own)
		sheet["swing" .. side] = -14 + 3 * math.cos(slow + own)
		sheet["flex" .. side] = 3
		sheet["wrist" .. side] = -7 * math.cos(slow - 0.6) * own
		sheet["long" .. side] = 0.14
	end
end

-- Up a trunk on all fours, in bounds: the left hand takes hold and the right one right after it, both pull the body
-- low and on past them, the feet land together, push, and throw it out long. It is drawn for level ground, so the path
-- has to be tipped as the trunk is. The hands take hold a little down its sides, for a trunk is round, and come forward
-- high and wide of the body: whoever looks from behind sees nothing else of the arms.
local SCRAMBLE, SCRAMBLE_SPEED = 0.567, 4.3
-- What holds goes back with the ground from `ahead`, for the share `held` of a round. Then it flies forward again.
local function Bounding(round: number, starts: number, held: number, ahead: number, carry: number): (number, number)
	local stride = SCRAMBLE * SCRAMBLE_SPEED
	local at = (round - starts) % 1
	if at < held then
		return ahead - stride * at, 0
	end
	local t = (at - held) / (1 - held)
	local along = t * t * (3 - 2 * t)
	-- It leaves and comes as fast as the ground goes, or nearly.
	local carried = -carry * stride * (1 - held) * (t * (1 - t) * (1 - 2 * t))
	return Mix(ahead - stride * held, ahead, along) + carried, math.sin(math.pi * t)
end
local function Scramble(seconds: number, sheet: Sheet)
	local round = (seconds / SCRAMBLE) % 1
	local pull, push = TAU * (round - 0.14), TAU * (round - 0.52)
	sheet.fore = 0.05 * math.sin(pull)
	sheet.up = -0.02 - 0.035 * math.cos(2 * pull) - 0.015 * math.cos(pull)
	sheet.squash = 0.05 * math.cos(2 * pull - 0.4)
	sheet.lean = 57 + 9 * math.cos(pull)
	-- The back is round while the feet come up under it and stretched when they have pushed.
	sheet.bend = 1 + 13 * math.cos(push + 0.9)
	sheet.nod = 12 - sheet.lean - sheet.bend
	sheet.roll = -9 * math.cos(TAU * (round - 0.08))
	sheet.twist = 12 * math.cos(TAU * (round - 0.04))
	for index, side in { "L", "R" } do
		local late = 0.13 * (index - 1)
		local hand, high = Bounding(round, late, 0.17, 0.4, 0.45)
		sheet["grip" .. side] = 1
		sheet["gripX" .. side] = 0.19 + 0.2 * high
		sheet["gripY" .. side] = -0.01 + 0.3 * high
		sheet["gripZ" .. side] = hand
		sheet["long" .. side] = 0.3
		local foot, lifted = Bounding(round, 0.45 + 0.04 * (index - 1), 0.13, 0.17, 0.7)
		sheet["x" .. side] = (if index == 1 then 1 else -1) * 0.02
		sheet["y" .. side] = 0.11 * lifted
		sheet["z" .. side] = foot
		sheet["toe" .. side] = 30 + 28 * math.cos(TAU * (round - 0.68))
	end
	-- Lean as the body is, the tail would stand straight up on it.
	sheet.tailDrop = 42
	sheet.tailWag = 12 * math.sin(pull)
	sheet.wind = 1.2
end

-- One stroke with arms and legs on the way through the air. It begins as `LeapWide` is in the middle of its flight and
-- ends as `Fall` begins.
local AIR_STROKE, STROKE_FROM = 0.6, 0.53
local function AirStroke(seconds: number, sheet: Sheet)
	local down = Smooth(0.1, 0.3, seconds)
	local up = Smooth(0.36, 0.58, seconds)
	local stroke: Sheet = {}
	local kick = math.sin(TAU * (seconds - 0.04) / 0.56)
	stroke.up = 0.05 * Smooth(0.14, 0.34, seconds) * (1 - up)
	stroke.squash = -0.06 * down * (1 - up)
	stroke.lean = 4 + 12 * down * (1 - up)
	stroke.bend = 5 - 13 * down * (1 - up)
	stroke.nod = -10 * down * (1 - up)
	for index, side in { "L", "R" } do
		local own = if index == 1 then -1 else 1
		-- Up for the swing, down along the flanks, and up again with the elbows first.
		stroke["raise" .. side] = Mix(Mix(80 + 4 * own, -14, down), 88, up)
		stroke["swing" .. side] = Mix(Mix(6, -22, down), 8, up)
		stroke["flex" .. side] = Mix(4, 16, up) + 34 * math.sin(math.pi * up)
		stroke["wrist" .. side] = -20 * down * (1 - up)
		stroke["long" .. side] = 0.18 * (1 - up)
		stroke["z" .. side] = 0.02 + 0.17 * own * kick
		stroke["y" .. side] = 0.04 + 0.06 * math.max(-own * kick, 0)
		stroke["x" .. side] = own * 0.03 * math.abs(kick)
		stroke["toe" .. side] = 20 - 26 * own * kick
	end
	stroke.rush = 3 * down * (1 - up) - 3 * up
	stroke.wind = 0.6 * (1 - up)
	local before: Sheet, after: Sheet = {}, {}
	LeapWide(STROKE_FROM + seconds, before)
	Fall(math.max(seconds - AIR_STROKE, 0), after)
	local mixed = Clips.Blend(Clips.Blend(before, stroke, Smooth(0, 0.12, seconds)), after, Smooth(0.46, AIR_STROKE, seconds))
	for name, value in mixed do
		sheet[name] = value
	end
end

-- Out of a run to a stand with the right paw over the eyes, against a low sun. At the end the paw is down again.
local function ShadeEyes(seconds: number, sheet: Sheet)
	Stand(seconds, sheet)
	local stop = Smooth(0, 0.07, seconds) * (1 - Smooth(0.12, 0.34, seconds))
	local up = Smooth(0.06, 0.27, seconds) * (1 - Smooth(0.68, 0.85, seconds))
	Add(sheet, "squash", 0.09 * stop - 0.02 * up)
	sheet.up = -0.025 * stop
	sheet.lean = -7 * stop - 3 * up
	Add(sheet, "bend", -8 * stop - 5 * up)
	-- The head goes back from the light and down behind the paw.
	sheet.nod = 4 * stop + 15 * up + 1.5 * math.sin(TAU * seconds / 0.5) * up
	sheet.cock = 7 * up
	sheet.tilt = -5 * up
	sheet.twist = -6 * up
	sheet.zL, sheet.zR = 0.055, -0.035
	sheet.toeL = -14 * stop
	sheet.peakR = up
	sheet.longR = 1.45 * up
	-- Out to the side first, or the paw would come up through the cheek.
	sheet.raiseR = Mix(6, 70, math.sin(math.pi * math.clamp(up, 0, 1)))
	sheet.raiseL = 20 + 12 * stop + 3 * math.sin(TAU * seconds / 0.5) * up
	sheet.swingL = -12 * stop - 4 * up
	sheet.flexL = 22
	sheet.rush = 1.6 * stop
	sheet.wind = 0.25 * up
	sheet.tailWag = 12 * math.sin(TAU * seconds / 0.6)
end

Clips.All = {
	Idle = { Length = 6.4, Loops = true, Speed = 0, Rises = 0, Draw = Idle },
	Run = { Length = 0.44, Loops = true, Speed = 2.7, Rises = 0.03, Draw = run },
	Sprint = { Length = 0.36, Loops = true, Speed = 4, Rises = 0.04, Draw = sprint },
	Jump = { Length = 0.9, Loops = false, Speed = 0, Rises = 0, Leaves = 0.2, Draw = Jump },
	LeapWide = { Length = 0.9, Loops = false, Speed = 0, Rises = 0, Leaves = 0.2, Draw = LeapWide },
	Fall = { Length = 0.8, Loops = true, Speed = 0, Rises = 0, Draw = Fall },
	Land = { Length = 0.8, Loops = false, Speed = 0, Rises = 0, Lands = 0, Draw = Land },
	Bounce = { Length = 0.82, Loops = true, Speed = 1.5, Rises = 0.5, Leaves = 0.26, Lands = 0.82, Draw = Hopper(0.82, 1.5, 0.26, 0.5, 0.085, 58) },
	Climb = { Length = 0.9, Loops = true, Speed = 0.45, Rises = 0, Draw = Climb },
	HopStone = { Length = 0.62, Loops = true, Speed = 1.6, Rises = 0.24, Leaves = 0.2, Lands = 0.62, Draw = Hopper(0.62, 1.6, 0.2, 0.24, 0.055, 34) },
	Wade = { Length = 0.86, Loops = true, Speed = 1.15, Rises = 0, Draw = Wade },
	Swim = { Length = 1.2, Loops = true, Speed = 1.2, Rises = 0, Draw = Swim },
	SwimIdle = { Length = 4.8, Loops = true, Speed = 0, Rises = 0, Draw = SwimIdle },
	SwimWave = { Length = 4.8, Loops = true, Speed = 0, Rises = 0, Draw = SwimWave },
	Dive = { Length = 1.1, Loops = false, Speed = 0, Rises = 0, Leaves = 0.1, Draw = Dive },
	Glide = { Length = 6, Loops = true, Speed = 0, Rises = 0, Draw = Glide },
	Sit = { Length = 1.6, Loops = false, Speed = 0, Rises = 0, Draw = Sit },
	Wave = { Length = 1.68, Loops = true, Speed = 0, Rises = 0, Draw = Wave },
	Cheer = { Length = 0.62, Loops = true, Speed = 0, Rises = 0.13, Leaves = 0.24, Lands = 0.62, Draw = Cheer },
	CatchAcorn = { Length = 1.6, Loops = false, Speed = 0, Rises = 0, Leaves = 0.14, Draw = CatchAcorn },
	ArmsOut = { Length = 1.76, Loops = true, Speed = 2.7, Rises = 0.03, Draw = ArmsOut },
	WingsLow = { Length = 1.76, Loops = true, Speed = 2.7, Rises = 0.03, Draw = WingsLow },
	WingsWide = { Length = 1.76, Loops = true, Speed = 2.7, Rises = 0.03, Draw = WingsWide },
	Scramble = { Length = SCRAMBLE, Loops = true, Speed = SCRAMBLE_SPEED, Rises = 0.05, Draw = Scramble },
	AirStroke = { Length = AIR_STROKE, Loops = false, Speed = 0, Rises = 0.05, Draw = AirStroke },
	ShadeEyes = { Length = 0.85, Loops = false, Speed = 0, Rises = 0, Draw = ShadeEyes },
} :: { [string]: Clip }

function Clips.Sheet(name: string, seconds: number): Sheet
	local clip = Clips.All[name]
	if clip == nil then
		error(`Tuft has no clip named {name}`, 2)
	end
	local sheet: Sheet = {}
	-- A moment before the start is the end of the round before, or a clip not begun.
	clip.Draw(if seconds >= 0 then seconds elseif clip.Loops then seconds % clip.Length else 0, sheet)
	return sheet
end

function Clips.Blend(from: Sheet, to: Sheet, weight: number): Sheet
	local sheet: Sheet = {}
	for name, value in from do
		sheet[name] = value * (1 - weight)
	end
	for name, value in to do
		sheet[name] = (sheet[name] or 0) + value * weight
	end
	return sheet
end

return Clips
