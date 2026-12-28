--!strict
-- What Tuft does in the wood and nowhere else. The clips are written as the critter's are, on the same sheet of numbers,
-- and join its list under names of their own.

local Clips = require(script.Parent.Parent.TuftCritter.Clips)
local Rig = require(script.Parent.Parent.TuftCritter.Rig)
local Rigging = require(script.Parent.Parent.TuftCritter.Rigging)
local Kit = require(script.Parent.Kit)

local Acts = {}

local Smooth, Mix = Kit.Smooth, Kit.Mix

local function copy(from: Clips.Sheet, to: Clips.Sheet)
	for name, value in from do
		to[name] = value
	end
end

-- The way over the river: hops from stone to stone as the critter's `HopStone` makes them, and then a high one in which
-- Tuft turns round, lands, and has to catch its balance. Play it at speed 1 along a path with the pace `Acts.Cross` says.
local HOP, HOP_GROUND = Clips.All.HopStone.Length, Clips.All.HopStone.Leaves :: number
local HOP_LONG = Clips.All.HopStone.Speed * HOP
local RATE = 0.95
local HOPS = 3
local AIR, HIGH = 0.54, 0.36
Acts.Cross = {
	-- Hops before the high one, and how far one goes.
	Hops = HOPS,
	Long = HOP_LONG,
	-- When the feet leave for the high hop, how long it is in the air, and how far to the left it turns, in degrees.
	Leaves = (HOPS * HOP + HOP_GROUND) / RATE,
	Air = AIR,
	Turn = 150,
	-- The part of the last hop's length that the path has done while Tuft still stands and crouches.
	Ahead = HOP_GROUND / HOP,
}
local cross = Acts.Cross

local function hopping(seconds: number, sheet: Clips.Sheet)
	Clips.All.HopStone.Draw(seconds * RATE, sheet)
	-- The body winds up to the right before it goes round to the left.
	local wind = Kit.Smooth(cross.Leaves - 0.2, cross.Leaves - 0.05, seconds)
	sheet.twist = (sheet.twist or 0) - 24 * wind
	sheet.squash = (sheet.squash or 0) + 0.05 * math.sin(math.pi * wind)
end

-- In the air, `t` from 0 to 1.
local function turning(t: number, sheet: Clips.Sheet)
	local arc = 4 * HIGH * t * (1 - t)
	local tuck = math.sin(math.pi * Smooth(0.02, 0.98, t))
	-- The path is ahead of the body when it leaves the stone, and that is made up on the way. It lies in the stones'
	-- line, which turns to Tuft's right as Tuft turns to the left.
	local behind = -cross.Ahead * HOP_LONG * (1 - t)
	local angle = math.rad(cross.Turn) * t
	sheet.fore, sheet.side = behind * math.cos(angle), behind * math.sin(angle)
	sheet.up = arc
	sheet.squash = -0.07 * (1 - t)
	sheet.lean = 4 - 8 * Smooth(0.5, 1, t)
	sheet.twist = 26 * math.sin(math.pi * math.min(t * 1.25, 1)) - 8 * t
	sheet.roll = -9 * tuck
	sheet.nod = 6 * tuck
	for _, foot in { "L", "R" } do
		local own = if foot == "R" then 1 else -1
		sheet["x" .. foot] = sheet.side + 0.02 * own * tuck
		sheet["z" .. foot] = sheet.fore + own * 0.07 * tuck
		sheet["y" .. foot] = arc + tuck * (0.06 + 0.04 * own)
		sheet["toe" .. foot] = 30 * tuck - 12 * Smooth(0.75, 1, t)
		sheet["raise" .. foot] = 26 + 58 * Smooth(0, 0.45, t) + 9 * math.sin(t * 9 + own) * tuck
		sheet["swing" .. foot] = 14 - 10 * t
		sheet["flex" .. foot] = 26 - 16 * t
	end
	sheet.wind = 0.6 * tuck
	sheet.laugh = Smooth(0.5, 0.9, t)
end

-- On the stone: down into the knees, one foot up, over to one side and the other, and still, arms out.
local function balancing(seconds: number, sheet: Clips.Sheet)
	local deep = Smooth(0, 0.07, seconds) * math.exp(-seconds * 8) * 1.7
	local sway = math.sin(seconds * 12.5) * math.exp(-seconds * 3.6)
	sheet.up = -0.06 * deep
	sheet.squash = 0.2 * deep - 0.04 * math.sin(seconds * 13) * math.exp(-seconds * 5)
	sheet.lean = 14 * deep
	sheet.bend = 6 * deep - 3
	sheet.side = 0.035 * sway
	sheet.roll = 19 * sway
	sheet.tilt = -9 * sway
	sheet.twist = 6 * sway
	sheet.cock = -8 * sway + 7 * Smooth(0.25, 0.5, seconds)
	-- The left foot comes off the stone while the body hangs over the right one.
	local lifted = math.sin(math.pi * math.clamp((seconds - 0.03) / 0.27, 0, 1))
	sheet.yL, sheet.xL, sheet.toeL = 0.085 * lifted, -0.06 * lifted, 16 * lifted
	local flap = 8 * math.sin(seconds * 21) * math.exp(-seconds * 5)
	-- Level and a little longer than they are, so that the hands stand clear of the coat.
	sheet.raiseL, sheet.raiseR = 52 + 30 * sway + flap, 52 - 30 * sway - flap
	sheet.longL, sheet.longR = 0.2, 0.2
	sheet.swingL, sheet.swingR = 6, 6
	sheet.flexL, sheet.flexR = 10, 10
	sheet.tailWag = 14 * math.sin(seconds * 17)
	sheet.rush = -3 * (1 - Smooth(0, 0.05, seconds)) + 4 * math.sin(seconds * 14) * math.exp(-seconds * 6)
	sheet.laugh = 1
end

local function Cross(seconds: number, sheet: Clips.Sheet)
	local air = seconds - cross.Leaves
	if air < 0 then
		hopping(seconds, sheet)
		return
	end
	local now: Clips.Sheet, before: Clips.Sheet = {}, {}
	if air < AIR then
		turning(air / AIR, now)
		hopping(cross.Leaves - 1e-4, before)
		-- The place is the turning's own from the start.
		for _, name in { "fore", "side", "zL", "zR", "xL", "xR" } do
			before[name] = now[name]
		end
		copy(Clips.Blend(before, now, Smooth(0, 0.16, air)), sheet)
	else
		balancing(air - AIR, now)
		turning(1, before)
		copy(Clips.Blend(before, now, Smooth(0, 0.09, air - AIR)), sheet)
	end
end

-- In the stream: down with both hands, water flung up over the head, then the coat is shaken dry, and out of the shake
-- Tuft steps round and laughs. The path has to turn it by `Turn` degrees to the left from `Turns` to `Turned`. The
-- seconds at which the water leaves the hands and the coat are for whoever draws it.
Acts.Scoop = {
	Long = 2.3,
	Throws = 0.5, Thrown = 0.66,
	-- The last swing of the shake goes to the right and is the wind-up of the turn, which goes to the left: a shake that ran
	-- on into the turn would stop it half way.
	Shakes = 0.78, Shaken = 1.1,
	Turns = 1.04, Turned = 1.5, Turn = 150,
	-- Radians a second that the body turns to and fro.
	Rate = 2 * math.pi * 6,
}
local scoop = Acts.Scoop

local function Scoop(seconds: number, sheet: Clips.Sheet)
	local down = Smooth(0.06, 0.38, seconds) * (1 - Smooth(0.46, 0.62, seconds))
	local fling = Smooth(0.46, 0.64, seconds)
	local lower = Smooth(0.68, 0.85, seconds)
	local up = fling * (1 - lower)
	sheet.up = -0.065 * down + 0.012 * up
	sheet.squash = 0.1 * down - 0.09 * up
	sheet.lean = 6 + 26 * down - 14 * up
	sheet.bend = 18 * down - 10 * up
	sheet.nod = -4 + 6 * down - 22 * up
	local shaking = Smooth(scoop.Shakes - 0.04, scoop.Shakes + 0.06, seconds) * (1 - Smooth(scoop.Shaken - 0.03, scoop.Shaken + 0.06, seconds))
	local turn = (seconds - scoop.Shakes) * scoop.Rate
	-- The head leads, body and ears come after it.
	sheet.turn = 20 * math.sin(turn + 0.5) * shaking
	sheet.cock = 13 * math.sin(turn) * shaking
	sheet.twist = 24 * math.sin(turn - 0.5) * shaking
	sheet.roll = 6 * math.sin(turn - 0.9) * shaking
	sheet.spin = 9 * math.sin(turn - 1) * shaking
	sheet.squash += 0.05 * shaking
	sheet.lean += 7 * shaking
	for index, side in { "L", "R" } do
		local own = if index == 2 then 1 else -1
		sheet["swing" .. side] = Mix(Mix(8, 38, down), 166, up) + 26 * own * math.sin(turn - 1.3) * shaking
		sheet["raise" .. side] = Mix(Mix(44, 14, down), 12, up) + (18 + 14 * math.sin(turn - 1.6)) * shaking
		sheet["flex" .. side] = Mix(Mix(30, 24, down), 8, up)
		sheet["fold" .. side] = 20 * down
		sheet["wrist" .. side] = 30 * down - 20 * up
		sheet["ear" .. side] = 38 * math.sin(turn - 1.9) * own * shaking
	end
	sheet.xL, sheet.xR = -0.02, 0.02
	sheet.tailWag = 30 * math.sin(turn - 2.2) * shaking
	sheet.rush = 2.4 * fling * (1 - Smooth(0.62, 0.8, seconds))
	-- Round in two steps, the left foot first, chest and arms ahead of the feet.
	local round = math.clamp((seconds - scoop.Turns) / (scoop.Turned - scoop.Turns), 0, 1)
	local going = math.sin(math.pi * round)
	sheet.yL = 0.11 * math.sin(math.pi * math.clamp(round * 2, 0, 1))
	sheet.yR = 0.11 * math.sin(math.pi * math.clamp(round * 2 - 1, 0, 1))
	sheet.twist += 30 * going * (1 - round)
	-- The head comes round to us with the body and not after it.
	sheet.turn += 29 * Smooth(0.25, 1, round)
	sheet.roll -= 7 * going
	sheet.up += 0.02 * going
	-- The laugh shakes the belly, and the paws beat the air. It comes in two peals and ends with the head on one side.
	local merry = Smooth(scoop.Turned - 0.12, scoop.Turned + 0.08, seconds)
	local since = seconds - scoop.Turned
	local peal = merry * (0.45 + 0.55 * math.cos(math.pi * since / 0.42) ^ 2)
	local ha = math.sin(2 * math.pi * 5 * since)
	sheet.up += 0.013 * ha * peal
	sheet.squash += -0.035 * ha * peal
	sheet.lean -= 9 * merry
	sheet.bend += (-5 + 3 * ha) * peal
	sheet.nod += (-3 + 4 * math.sin(2 * math.pi * 5 * since - 0.8)) * peal
	sheet.cock += 9 * Smooth(0.1, 0.45, since) * merry
	sheet.roll += 4 * math.sin(2 * math.pi * 1.2 * since) * merry
	for index, side in { "L", "R" } do
		local own = if index == 2 then 1 else -1
		sheet["raise" .. side] += (14 + 12 * math.sin(2 * math.pi * 2.5 * since + 0.6 * own)) * merry
		sheet["ear" .. side] += 7 * math.sin(2 * math.pi * 5 * since - 1.4) * peal
	end
	sheet.tailWag += 16 * math.sin(2 * math.pi * 2.5 * since) * merry
	sheet.laugh = math.max(0.9 * up, merry * (0.72 + 0.28 * ha * peal))
end

-- A leap out of the run and back into it, off the right foot and onto the left. It leaves the run at one moment of its
-- round and comes back to its beginning, so the footfalls after it are where they would have been without it.
local RUN = Clips.All.Run
Acts.Leap = {
	-- Where in the round of the run the right foot leaves the ground, and the metres one round goes.
	Leaves = 0.79,
	Round = RUN.Speed * RUN.Length,
	-- Seconds in the air at speed 1.
	Long = 0.43,
}
local leap = Acts.Leap

local function Leap(seconds: number, sheet: Clips.Sheet)
	local t = math.clamp(seconds / leap.Long, 0, 1)
	local arc = 4 * 0.34 * t * (1 - t)
	local wide = math.sin(math.pi * Smooth(0, 1, t))
	local now: Clips.Sheet, before: Clips.Sheet, after: Clips.Sheet = {}, {}, {}
	RUN.Draw(leap.Leaves * RUN.Length, before)
	RUN.Draw(0, after)
	now.up, now.yL, now.yR = arc, arc + 0.07 * wide, arc + 0.06 * wide
	now.zL, now.zR = 0.1 + 0.16 * wide, -0.12 - 0.16 * wide
	now.toeL, now.toeR = -10 * wide, 44 * wide
	now.squash = -0.06 * wide
	now.lean, now.bend, now.nod = 10 - 6 * wide, -5 * wide, -8 - 8 * wide
	-- Straight out to the sides and up, where they show from behind.
	now.raiseL, now.raiseR = 88, 88
	now.swingL, now.swingR = 4, 4
	now.flexL, now.flexR = 12, 12
	now.wind, now.laugh = 1, wide
	copy(Clips.Blend(Clips.Blend(before, now, Smooth(0, 0.3, t)), after, Smooth(0.72, 1, t)), sheet)
end

-- Where a hand is in a clip, from the feet, for what it throws.
function Acts.Hand(clip: string, seconds: number, side: string): Vector3
	local still: Rigging.Face = { Smile = 0, Open = 0, Lids = 0, Cheeks = 0, Brows = 0, BrowTilt = 0 }
	local frames = Rigging.Draw(Clips.Sheet(clip, seconds), Rigging.TrailOf(clip, seconds), still, { Turn = 0, Nod = 0, Weight = 0 }, seconds, {})
	return frames[Rig.Slots["Hand" .. side] + 1].Position
end

-- Four rounds of the run with a look back over the left shoulder. The legs run on as they do; hips and legs keep to
-- the path, the chest gives a little, the head most, and the eyes do the rest. It begins and ends as the run does at the beginning of a round, so a cue that
-- begins there goes on in step.
Acts.Glance = { Rounds = 4 }
local GLANCE_LONG = Acts.Glance.Rounds * RUN.Length

local function Glance(seconds: number, sheet: Clips.Sheet)
	RUN.Draw(seconds % RUN.Length, sheet)
	local look = Smooth(0.02, 0.32, seconds) * (1 - Smooth(GLANCE_LONG - 0.3, GLANCE_LONG, seconds))
	local beat = 2 * math.pi * seconds / RUN.Length
	local function toward(name: string, value: number)
		sheet[name] = Mix(sheet[name] or 0, value, look)
	end
	toward("twist", 30 + 4 * math.sin(beat))
	toward("turn", 76)
	toward("nod", -6)
	toward("cock", 7)
	-- The chest rises, or the shoulder would cover the mouth.
	toward("bend", -4)
	sheet.lean = (sheet.lean or 0) * (1 - 0.35 * look)
	-- The arm on that side hangs back and leaves the face free, the other keeps the beat.
	toward("raiseL", 8 + 6 * math.sin(2 * beat))
	toward("swingL", -34 + 8 * math.sin(beat))
	toward("flexL", 20)
	toward("foldL", 0)
	sheet.laugh = 0.85 * look
end

local clips: { [string]: Clips.Clip } = {
	WoodsGlance = { Length = GLANCE_LONG, Loops = true, Speed = RUN.Speed, Rises = RUN.Rises, Draw = Glance },
	WoodsLeap = { Length = leap.Long, Loops = false, Speed = 0, Rises = 0.34, Leaves = 0, Lands = leap.Long, Draw = Leap },
	WoodsScoop = { Length = scoop.Long, Loops = false, Speed = 0, Rises = 0, Draw = Scoop },
	WoodsCross = { Length = cross.Leaves + AIR + 1, Loops = false, Speed = 0, Rises = HIGH, Leaves = cross.Leaves, Lands = cross.Leaves + AIR, Draw = Cross },
}

-- Puts them on the critter's list.
function Acts.Join()
	for name, clip in clips do
		Clips.All[name] = clip
	end
end

return Acts
