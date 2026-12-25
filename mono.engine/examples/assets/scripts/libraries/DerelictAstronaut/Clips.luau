--!strict
-- What the astronaut does in each shot, as body poses worked out from the seconds of a clip.
--
-- All places are in the clip's own space: the hips stand at the origin when the clip is at rest,
-- -Z is ahead, +X is right, and the floor is 0.97 below. `init.luau` lists every clip for the people
-- who build sets. Every clip has breath and a small wander under it, so nobody ever stands still,
-- and what hangs on the body (head, free arm, legs without weight) follows it late.

local Gear = require(script.Parent.Gear)
local Motion = require(script.Parent.Motion)
local Rig = require(script.Parent.Rig)

-- Where a thing is. For a thing that moves by itself: where it is at a second of the clip.
export type Place = CFrame | (seconds: number) -> CFrame
export type Places = { [string]: Place }
export type Shown = {
	Body: Rig.Body,
	-- Where the thing for the right hand is while the hand has not got it.
	Lies: CFrame?,
	-- The torch is out, and how bright it is.
	Torch: number?,
	-- The right hand holds its thing between fingertips and not in the fist: the frame of the thing's
	-- middle as seen from between them.
	Pinch: CFrame?,
	-- How bright the lamps on the helmet and the pack are.
	Lamps: number?,
	-- The page on the wrist unit: 0 the suit, 1 the call.
	Page: number?,
}
-- What the visor mirrors when no light is traced, as `PaintedRoom` in `Suit.luau` draws it. Ways are
-- in the frame of the hips. A passage stands upright in the world whatever the hips do.
export type Room = {
	Kind: "Passage" | "Day" | "Night" | "Bay",
	-- Away from the planet, for the two outside.
	Up: Vector3?,
	-- Back along the passage, toward the hull, or away from the wall of the bay.
	Back: Vector3,
	-- The way to a thing before the glass, and half its height at a distance of 1. In a passage the
	-- thing in the right hand is there by itself.
	Near: { Way: Vector3, Half: number }?,
}
-- A place by its name, at the second of the pose or at another one.
export type At = (name: string, seconds: number?) -> CFrame
export type Clip = {
	Places: Places,
	Room: Room?,
	-- A lens comes within a hand's breadth of the left sleeve: the figure with the fine one is shown.
	Close: boolean?,
	Act: (time: number, at: At) -> Shown,
}

local Clips = {}

function Clips.Where(place: Place, seconds: number): CFrame
	return if type(place) == "function" then place(seconds) else place
end

-- The numbers of `PaintedRoom` in the shader: the kind of room, its axes in the world, and the way to
-- the thing before the glass with half its height at a distance of 1, or 0 for none.
export type Mirrored = { Kind: number, X: Vector3, Z: Vector3, Way: Vector3, Half: number }
local KINDS = { Passage = 1, Day = 2, Night = 3, Bay = 4 }
-- What a visor mirrors with the hips at `frame`. `head` and `thing`, which the right hand holds, are
-- in the frame of the hips.
function Clips.Mirrored(room: Room?, frame: CFrame, head: CFrame, thing: CFrame?): Mirrored
	if not room then
		return { Kind = 0, X = Vector3.xAxis, Z = Vector3.zAxis, Way = -Vector3.zAxis, Half = 0 }
	end
	local up = if room.Up then frame:VectorToWorldSpace(room.Up).Unit else Vector3.yAxis
	local back = frame:VectorToWorldSpace(room.Back)
	back = (back - up * back:Dot(up)).Unit
	local way, half = -Vector3.zAxis, 0
	if room.Near then
		way, half = room.Near.Way.Unit, room.Near.Half
	elseif thing then
		local off = thing.Position - head:PointToWorldSpace(Vector3.new(0, 0.08, -0.1))
		way, half = off.Unit, 0.07 / math.max(off.Magnitude, 0.12)
	end
	return { Kind = KINDS[room.Kind], X = up:Cross(back), Z = back, Way = frame:VectorToWorldSpace(way), Half = half }
end

local FLOOR = -0.97
-- Standing at ease the hips ride a little over the frame, so the knees are not bent all the time.
local TALL = 0.022
local ANKLE = 0.115
Clips.FLOOR = FLOOR

local v = Vector3.new
local rad = math.rad

-- A hand's turn from where its fingers point and where its back looks.
local function Hand(at: Vector3, fingers: Vector3, back: Vector3): CFrame
	return CFrame.lookAt(at, at + fingers, back)
end

-- The wrist of a hand whose fist holds a bar at `place`.
local function OnBar(place: CFrame): CFrame
	return place * CFrame.new(-Rig.GRIP)
end

-- The wrist of a hand with something at `place` between thumb and fingers.
local function OnPinch(place: CFrame, side: Rig.Side): CFrame
	local pinch = if side == "Right" then Rig.PINCHED else Rig.Mirrored(Rig.PINCHED)
	return place * pinch:Inverse()
end

-- The wrist of a hand that leans on `place` with its heel and its fingertips.
local ARCH = rad(13)
local function OnHeel(place: CFrame): CFrame
	return place * Rig.Braced(ARCH):Inverse()
end

-- The wrist of a hand laid flat at `place`.
local function OnPalm(place: CFrame): CFrame
	return place * Rig.PALM:Inverse()
end

-- --- hands -------------------------------------------------------------------------

local LOOSE: Rig.Fingers = { { 0.12, 0.3, 0.25, 0.1 }, { 0.32, 0.45, 0.28 }, { 0.42, 0.5, 0.3 }, { 0.5, 0.55, 0.32 }, { 0.55, 0.6, 0.35 } }
local OPEN: Rig.Fingers = { { -0.15, 0.1, 0.1, 0.25 }, { 0.05, 0.14, 0.08 }, { 0.06, 0.16, 0.1 }, { 0.09, 0.18, 0.1 }, { 0.13, 0.2, 0.12 } }
local POINT: Rig.Fingers = { { 0.45, 0.6, 0.5, -0.5 }, { 0.12, 0.12, 0.08 }, { 1.15, 1.3, 0.7 }, { 1.25, 1.35, 0.75 }, { 1.3, 1.35, 0.75 } }
-- Flat on a thing at `Rig.PALM`, every pad on it.
local PRESS = Rig.Pressed()
local BRACE = Rig.Arched(ARCH)
local RAIL = Rig.Closed(0.022)
-- A rail that runs along the body lies aslant in the palm.
local ASLANT = rad(-35)
local BESIDE = Rig.Closed(0.022, ASLANT)
-- Flat over an edge: the fingers a little arched, the thumb down before it.
local EDGE: Rig.Fingers = { { 1.2, 0.35, 0.2, -0.32 } }
for number = 2, 5 do
	local flat_ = PRESS[number]
	EDGE[number] = { flat_[1] - 0.15, flat_[2] + 0.06, flat_[3] - 0.08 }
end
local STICK = Rig.Closed(0.019)
local CORD = Rig.Closed(0.012)
local TORCH = Rig.Closed(0.02)
local THIN = Rig.Sheet()
local CHIP = Rig.Pinched(0.036)

type FingerStep = { At: number, To: Rig.Fingers, Over: number? }
local function Fingers(time: number, steps: { FingerStep }): Rig.Fingers
	local bends = steps[1].To
	for index = 2, #steps do
		local step = steps[index]
		bends = Rig.Between(bends, step.To, Motion.Come((time - step.At) / (step.Over or 0.5)))
	end
	return bends
end

-- Fingers never quite keep still: each one bends a little on its own time.
local function Alive(bends: Rig.Fingers, time: number, seed: number, much: number): Rig.Fingers
	local moved: Rig.Fingers = {}
	for number = 1, 5 do
		local add = Motion.Wander(time, seed + number * 3.3, 0.16) * much
		moved[number] = { bends[number][1] + add, bends[number][2] + add * 1.2, bends[number][3] + add * 0.6, bends[number][4] }
	end
	return moved
end

-- --- body --------------------------------------------------------------------------

-- Hips, back and chest with breath and wander put on top.
type Trunk = { Hips: CFrame, Spine: Vector3, Chest: CFrame, Breath: number }
local function Trunk(time: number, hips: CFrame, spine: Vector3, sway: number): Trunk
	local breath = Motion.Breath(time)
	local wander = Motion.Wander3(time, 3, 0.11) * sway
	local moved = hips * CFrame.new(wander * 0.008) * CFrame.Angles(wander.Z * 0.012, wander.Y * 0.016, wander.X * 0.012)
	local bent = spine + v(0.022 * breath - 0.011 + wander.Y * 0.01, wander.X * 0.014, wander.Z * 0.01)
	local _, chest = Rig.Back(moved, bent)
	return { Hips = moved, Spine = bent, Chest = chest, Breath = breath }
end

-- The turn of the helmet that looks at a point. The ring stops it, so the eyes do the rest.
local function LookAt(chest: CFrame, point: Vector3): Vector3
	local way = chest:PointToObjectSpace(point) - v(0, 0.375, -0.012)
	local yaw = math.atan2(-way.X, -way.Z)
	local pitch = math.atan2(way.Y, math.sqrt(way.X * way.X + way.Z * way.Z))
	return v(math.clamp(pitch, -0.62, 0.6), math.clamp(yaw, -0.95, 0.95), 0)
end

local function HeadLife(time: number): Vector3
	return v(Motion.Wander(time, 41, 0.13) * 0.02, Motion.Wander(time, 47, 0.1) * 0.03, Motion.Wander(time, 53, 0.09) * 0.02)
end

local ELBOW = { Left = v(-0.75, -1, 0.35), Right = v(0.75, -1, 0.35) }
local KNEE = { Left = v(-0.12, 0, -1), Right = v(0.12, 0, -1) }

local function Foot(x: number, y: number, z: number, pitch: number?, out: number?): CFrame
	return CFrame.new(x, y, z) * CFrame.Angles(0, out or 0, 0) * CFrame.Angles(pitch or 0, 0, 0)
end

-- Both boots flat on the floor, a little apart.
local function Planted(left: Vector3?, right: Vector3?): (Rig.Leg, Rig.Leg)
	local l, r = left or v(-0.125, 0, 0.02), right or v(0.13, 0, -0.03)
	return {
		Foot = Foot(l.X, FLOOR + ANKLE + l.Y, l.Z, 0, rad(10)),
		Pole = KNEE.Left,
	}, {
		Foot = Foot(r.X, FLOOR + ANKLE + r.Y, r.Z, 0, rad(-12)),
		Pole = KNEE.Right,
	}
end

-- Legs without weight: they hang behind what the hips did a moment ago. `back` bends the knees.
local function Trailing(time: number, hips: CFrame, back: number, spread: number): (Rig.Leg, Rig.Leg)
	local function One(sign: number, seed: number): Rig.Leg
		local drift = Motion.Wander3(time - 0.5, seed, 0.1)
		local bend = back + 0.09 * drift.X
		local foot = hips
			* CFrame.new(sign * (0.1 + spread + 0.02 * drift.Y), -0.77 + 0.17 * bend, 0.02 + 0.3 * bend + 0.05 * drift.Z)
			* CFrame.Angles(rad(-34) - 0.5 * bend + 0.09 * drift.Y, sign * rad(-7), 0)
		return { Foot = foot, Pole = hips:VectorToWorldSpace(v(sign * 0.22, 0.1, -1)) }
	end
	local left, right = One(-1, 61), One(1, 73)
	right.Foot *= CFrame.new(0, 0.05, 0.07)
	return left, right
end

local function ArmOf(hand: CFrame, side: Rig.Side, fingers: Rig.Fingers, pole: Vector3?): Rig.Arm
	return { Hand = hand, Pole = pole or ELBOW[side], Fingers = fingers }
end

-- An arm with nothing to do, given from the chest: bent before the body when `weight` is 0, as
-- suits hold arms when nothing pulls on them, and hanging at 1.
local function Idle(time: number, chest: CFrame, side: Rig.Side, weight: number): Rig.Arm
	local sign = if side == "Right" then 1 else -1
	local seed = if side == "Right" then 5 else 17
	local late = Motion.Wander3(time - 0.35, seed, 0.12)
	local float = Hand(v(sign * 0.31, -0.16, -0.33) + late * 0.022, v(-sign * 0.38, 0.1, -1), v(sign * 0.75, 0.75, -0.1))
	local hang = Hand(v(sign * 0.33, -0.375, -0.09) + late * 0.008, v(-sign * 0.05, -1, -0.24), v(sign * 1, 0, -0.18))
	return {
		Hand = chest * float:Lerp(hang, weight),
		Pole = chest:VectorToWorldSpace(v(sign * 0.7, -0.7 + 0.5 * weight, 0.4 + 0.6 * weight)),
		Fingers = Alive(LOOSE, time, seed, 0.06),
	}
end

local function Compose(trunk: Trunk, head: Vector3, left: Rig.Arm, right: Rig.Arm, leftLeg: Rig.Leg, rightLeg: Rig.Leg): Rig.Body
	return {
		Hips = trunk.Hips,
		Spine = trunk.Spine,
		Head = head,
		Shrug = 0.006 * trunk.Breath,
		Left = left,
		Right = right,
		LeftLeg = leftLeg,
		RightLeg = rightLeg,
	}
end

-- --- standing and adrift --------------------------------------------------------------

local all: { [string]: Clip } = {}
Clips.All = all

all.Stand = {
	Places = {},
	Act = function(time: number): Shown
		local shift = Motion.Wander(time, 7, 0.07)
		local trunk = Trunk(time, CFrame.new(0.018 * shift, TALL, 0) * CFrame.Angles(0, 0, -0.02 * shift), v(-0.03, 0.04 * shift, 0.02 * shift), 1)
		local left, right = Planted()
		local look = HeadLife(time) + v(-0.04, 0.12 * Motion.Wander(time, 9, 0.08), 0)
		return { Body = Compose(trunk, look, Idle(time, trunk.Chest, "Left", 0.9), Idle(time, trunk.Chest, "Right", 0.95), left, right) }
	end,
}

all.Float = {
	Places = {},
	Act = function(time: number): Shown
		local drift = Motion.Wander3(time, 13, 0.06)
		local hips = CFrame.new(drift * 0.03) * CFrame.Angles(rad(-9) + 0.12 * drift.X, 0.14 * drift.Y, rad(5) + 0.12 * drift.Z)
		local trunk = Trunk(time, hips, v(-0.12, 0.05, 0.03), 1.6)
		local left, right = Trailing(time, trunk.Hips, 0.85, 0.05)
		return { Body = Compose(trunk, v(0.05, 0.14 * drift.X, 0.03) + HeadLife(time), Idle(time, trunk.Chest, "Left", 0), Idle(time, trunk.Chest, "Right", 0), left, right) }
	end,
}

-- One hand on the tether, now and then a slow pull that the body answers late.
all.Tether = {
	Places = {
		Line = CFrame.fromMatrix(v(0.13, 0.2, -0.45), v(-0.55, -0.32, -0.77).Unit, v(0.86, -0.32, -0.4).Unit),
	},
	Room = { Kind = "Day", Up = v(0, 1, 0), Back = v(0, 0, -1) },
	Act = function(time: number, at: At): Shown
		local pull = Motion.Number(time, { { At = 0, To = 0 }, { At = 1.1, To = 1, Over = 1.3 }, { At = 2.5, To = 0.25, Over = 2.2 } })
		local swing = Motion.Number(time, { { At = 0, To = 0 }, { At = 1.7, To = 1, Over = 1.9, Past = 0.12 }, { At = 3.3, To = 0.4, Over = 2.4 } })
		local drift = Motion.Wander3(time, 29, 0.07)
		local hips = CFrame.new(drift * 0.03 + v(0.015, 0.02, -0.07) * swing)
			* CFrame.Angles(rad(-14) + 0.17 * swing + 0.04 * drift.X, 0.12 * swing + 0.06 * drift.Y, rad(8) - 0.12 * swing)
		local trunk = Trunk(time, hips, v(-0.08 + 0.1 * pull, -0.12 * pull, 0.05), 1.4)
		local line = at("Line")
		local grip = line * CFrame.new(-0.05 * pull, 0, 0)
		local look = Motion.Vector(time, {
			{ At = 0, To = v(-0.12, -0.18, 0) },
			{ At = 0.5, To = v(0.2, 0.42, 0.05), Over = 1.5 },
			{ At = 2.9, To = v(-0.05, -0.38, -0.04), Over = 1.7 },
		})
		local left, right = Trailing(time - 0.25 * swing, trunk.Hips, 0.8 + 0.35 * swing, 0.04)
		return {
			Body = Compose(
				trunk,
				look + HeadLife(time),
				Idle(time, trunk.Chest, "Left", 0.12 * swing),
				ArmOf(OnBar(grip), "Right", RAIL, trunk.Chest:VectorToWorldSpace(v(0.8, -0.9, 0.2))),
				left,
				right
			),
		}
	end,
}

-- --- shots 1 and 14: out on a safety line ----------------------------------------------

-- The left fist by the hip, closed on the line that comes from the belt and goes away behind.
local function OnLine(time: number, chest: CFrame): Rig.Arm
	local slack = Motion.Wander3(time - 0.4, 67, 0.1)
	local place = CFrame.new(v(-0.44, -0.36, -0.13) + slack * 0.018) * CFrame.fromMatrix(Vector3.zero, v(-0.1, 0.6, -0.8), v(-1, -0.1, 0.05))
	return ArmOf(chest * OnBar(place), "Left", CORD, chest:VectorToWorldSpace(v(-0.8, -0.5, 0.6)))
end

-- Seen from behind at ten metres, so every gesture is wide and slow. The hand shades the visor while
-- the head goes along the torn ring, then the arm goes out and points at it.
all.Scout = {
	Places = {},
	Room = { Kind = "Day", Up = v(0.33, 0.89, 0.31), Back = v(0.4, 0, -0.9) },
	Act = function(time: number): Shown
		local drift = Motion.Wander3(time, 19, 0.06)
		local reach = Motion.Number(time, { { At = 0, To = 0 }, { At = 2.6, To = 1, Over = 1.7 } })
		local hips = CFrame.new(drift * 0.03) * CFrame.Angles(rad(-10) - rad(5) * reach + 0.05 * drift.X, rad(7) * reach + 0.06 * drift.Y, rad(4) - rad(7) * reach)
		local trunk = Trunk(time, hips, v(0.06 - 0.12 * reach, 0.16 * reach, 0.04 - 0.1 * reach), 1.5)
		local rest = Idle(time, trunk.Chest, "Right", 0)
		local shade = trunk.Chest * Hand(v(0.215, 0.475, -0.255), v(-1, 0.22, -0.12), v(0.12, 0.9, -0.42))
		local ring = trunk.Chest * Hand(v(0.43, 0.25, -0.47), v(0.42, 0.18, -0.9), v(0.2, 1, 0.3))
		local right = Motion.Frame(time, {
			{ At = 0, To = rest.Hand },
			{ At = 0.1, To = shade, Over = 1.35, Bow = v(0.09, 0, -0.05) },
			{ At = 2.55, To = ring, Over = 1.5, Bow = v(0.07, 0.03, 0) },
		})
		local pole = trunk.Chest:VectorToWorldSpace(Motion.Vector(time, {
			{ At = 0, To = v(0.7, -0.7, 0.4) },
			{ At = 0.1, To = v(1, -0.35, 0.05), Over = 1.2 },
			{ At = 2.55, To = v(0.8, -0.7, 0.2), Over = 1.4 },
		}))
		local look = Motion.Vector(time, {
			{ At = 0, To = v(-0.2, 0.1, 0.02) },
			{ At = 0.3, To = v(0.12, -0.12, 0.03), Over = 1.3 },
			{ At = 1.5, To = v(0.05, 0.42, -0.02), Over = 1.6 },
			{ At = 3.2, To = v(0.08, 0.3, 0), Over = 1.4 },
		})
		local fingers = Fingers(time, { { At = 0, To = LOOSE }, { At = 0.4, To = Rig.Between(PRESS, LOOSE, 0.2), Over = 0.9 }, { At = 2.8, To = POINT, Over = 0.9 } })
		local left, rightLeg = Trailing(time - 0.2 * reach, trunk.Hips, 0.72 + 0.25 * reach, 0.05)
		return { Body = Compose(trunk, look + HeadLife(time), OnLine(time, trunk.Chest), ArmOf(right, "Right", Alive(fingers, time, 9, 0.04), pole), left, rightLeg), Lamps = 1 }
	end,
}

-- Dark against the sunrise. Two slow waves, over before the title comes up at 4.2 s, and then only
-- the drift, with the arm half up as if the light were warm.
all.Signal = {
	Places = {},
	Room = { Kind = "Night", Up = v(-0.3, 0.95, -0.1), Back = v(-0.2, 0, 1) },
	Act = function(time: number): Shown
		local drift = Motion.Wander3(time, 37, 0.05)
		local up = Motion.Number(time, { { At = 0, To = 0 }, { At = 0.1, To = 1, Over = 1.3 }, { At = 3.3, To = 0.42, Over = 2.2 } })
		local waves = Motion.Number(time, { { At = 0, To = 0 }, { At = 0.8, To = 1, Over = 0.8 }, { At = 3.0, To = 0, Over = 0.9 } })
		-- The body gives way to the arm a little later and much less.
		local swing = math.sin((time - 1.15) * 2 * math.pi / 1.3) * waves
		local after = math.sin((time - 1.4) * 2 * math.pi / 1.3) * waves
		local hips = CFrame.new(drift * 0.03) * CFrame.Angles(rad(-8) + 0.05 * drift.X, 0.07 * drift.Y - 0.05 * up, rad(-3) * up - 0.02 * after + 0.04 * drift.Z)
		local trunk = Trunk(time, hips, v(0.04, -0.05 * up, -0.07 * up - 0.02 * after), 1.5)
		local rest = Idle(time, trunk.Chest, "Right", 0)
		local high = trunk.Chest * Hand(v(0.42 + 0.115 * swing, 0.6 - 0.03 * math.abs(swing), -0.1), v(0.25 + 0.5 * swing, 1, -0.1), v(-0.1, 0.05, 1))
		local half = trunk.Chest * Hand(v(0.6, 0.34, -0.18), v(0.4, 0.9, -0.3), v(0.1, 0.3, 1))
		local right = Motion.Frame(time, {
			{ At = 0, To = rest.Hand },
			{ At = 0.1, To = high, Over = 1.3, Bow = v(0.12, 0, -0.06) },
			{ At = 3.3, To = half, Over = 2.2, Bow = v(0.04, 0, 0) },
		})
		local pole = trunk.Chest:VectorToWorldSpace(v(0.8 + 0.2 * up, -0.7 + 0.1 * up, 0.35))
		local look = Motion.Vector(time, {
			{ At = 0, To = v(-0.1, -0.1, 0) },
			{ At = 0.2, To = v(0.16, -0.16, -0.06), Over = 1.4 },
			{ At = 3.6, To = v(0.04, -0.06, 0.03), Over = 2.4 },
		})
		local fingers = Fingers(time, { { At = 0, To = LOOSE }, { At = 0.4, To = OPEN, Over = 0.8 }, { At = 3.5, To = Rig.Between(OPEN, LOOSE, 0.7), Over = 1.6 } })
		local left, rightLeg = Trailing(time - 0.1 * after, trunk.Hips, 0.6, 0.06)
		return { Body = Compose(trunk, look + HeadLife(time), OnLine(time, trunk.Chest), ArmOf(right, "Right", Alive(fingers, time, 9, 0.05), pole), left, rightLeg), Lamps = 1 }
	end,
}

-- --- shot 3: the rail -------------------------------------------------------------------

all.GripRail = {
	Places = { Rail = CFrame.new(0.4, 0.1, -0.44) },
	Room = { Kind = "Day", Up = v(0, 1, 0), Back = v(0, 0, -1) },
	Act = function(time: number, at: At): Shown
		local rail = at("Rail")
		-- The knuckles stand up over the rail, with the arm below and behind them, so that the grip shows.
		local held = OnBar(rail * CFrame.Angles(rad(14), 0, 0))
		local reach = Motion.Number(time, { { At = 0, To = 0 }, { At = 0.1, To = 1, Over = 0.95 } })
		local lean = Motion.Number(time, { { At = 0, To = 0 }, { At = 0.55, To = 1, Over = 1.3, Past = 0.1 }, { At = 2.0, To = -0.55, Over = 2.1 } })
		local trunk = Trunk(
			time,
			CFrame.new(0.02 * lean, TALL * 0.2 - 0.014 * math.abs(lean), -0.05 * lean) * CFrame.Angles(rad(-3) * lean, rad(-3), 0),
			v(-0.05 - 0.13 * lean, -0.08 * reach + 0.1, 0.02 * lean),
			1
		)
		-- The eyes find the rail first, then climb to the wreck, and the back follows them.
		local look = Motion.Vector(time, {
			{ At = 0, To = v(-0.3, -0.24, 0) },
			{ At = 1.35, To = v(0.1, 0.1, 0.02), Over = 1.3 },
			{ At = 2.2, To = v(0.42, 0.2, 0.05), Over = 1.9, Past = 0.03 },
			{ At = 3.9, To = v(0.46, 0.06, 0.03), Over = 1.6 },
		})
		local right = Motion.Frame(time, {
			{ At = 0, To = held * CFrame.new(0.02, 0.06, 0.09) * CFrame.Angles(rad(18), 0, 0) },
			{ At = 0.1, To = held, Over = 0.95, Bow = v(0, 0.035, 0) },
		})
		local fingers = Fingers(time, { { At = 0, To = OPEN }, { At = 0.62, To = RAIL, Over = 0.55 } })
		-- The free hand hangs, then lifts a little as the head goes up.
		local loose = Motion.Number(time, { { At = 0, To = 0.95 }, { At = 2.5, To = 0.62, Over = 2.2 } })
		local left, rightLeg = Planted(v(-0.13, 0, 0.09), v(0.13, 0, -0.1))
		return { Body = Compose(trunk, look + HeadLife(time), Idle(time, trunk.Chest, "Left", loose), ArmOf(right, "Right", fingers, trunk.Chest:VectorToWorldSpace(v(0.35, -1, 0.1))), left, rightLeg) }
	end,
}

-- --- shots 4 and 5: the cockpit -----------------------------------------------------------

-- One pilot's correction: tipped from second `At` on, let go `Held` seconds later.
type Nudge = { At: number, Held: number, Ahead: number, Across: number }
local function Nudges(seed: number): { Nudge }
	local random = Random.new(seed)
	local nudges: { Nudge } = {}
	local start = 0.2
	for _ = 1, 14 do
		local ahead, across = random:NextNumber(-0.1, 0.1), random:NextNumber(-0.11, 0.11)
		local held = random:NextNumber(0.25, 0.6)
		table.insert(nudges, { At = start, Held = held, Ahead = ahead, Across = across })
		start += held + random:NextNumber(0.15, 0.6)
	end
	return nudges
end
local CALM = { Much = 1, Left = Nudges(19), Right = Nudges(5) }
local BUSY = { Much = 1.35, Left = Nudges(26), Right = Nudges(12) }

-- How far a stick is tipped at a moment: small corrections, each put on and taken off. X is ahead
-- and back, Z is left and right. A cockpit turns its own sticks by the same.
function Clips.Stick(clip: string, side: Rig.Side, time: number): CFrame
	local hand = if clip == "FlyLean" then BUSY else CALM
	local x, z = 0, 0
	for _, nudge in if side == "Right" then hand.Right else hand.Left do
		-- The rest of them are still to come.
		if time <= nudge.At then
			break
		end
		local on = Motion.Come((time - nudge.At) / 0.38) - Motion.Come((time - nudge.At - nudge.Held) / 0.55)
		x += nudge.Ahead * on
		z += nudge.Across * on
	end
	return CFrame.Angles(x * hand.Much, 0, z * hand.Much)
end

-- Seated in a chair whose seat is under the hips, both fists on sticks.
local function Flying(name: string, lean: (number) -> number, looks: { Motion.Step<Vector3> }): (number, At) -> Shown
	return function(time: number, at: At): Shown
		local ahead = lean(time)
		local trunk = Trunk(time, CFrame.new(0, 0, -0.02 * ahead) * CFrame.Angles(rad(7) - rad(13) * ahead, 0, 0), v(0.05 - 0.3 * ahead, 0.02 * Motion.Wander(time, 5, 0.09), 0), 0.7)
		local function Fist(side: Rig.Side): Rig.Arm
			local place = at(side .. "Stick")
			-- A stick turns about its foot, 0.12 below the fist.
			local foot = CFrame.new(place.Position - Vector3.yAxis * 0.12)
			local tipped = foot * Clips.Stick(name, side, time) * foot:Inverse() * place
			local sign = if side == "Right" then 1 else -1
			return ArmOf(OnBar(tipped), side, Alive(STICK, time, 3 * sign, 0.02), v(sign * 0.7, -1, 0.5))
		end
		local function Leg(sign: number): Rig.Leg
			return { Foot = Foot(sign * 0.15, -0.4, -0.5, rad(-6), sign * rad(-6)), Pole = v(sign * 0.12, 1, -0.4) }
		end
		return { Body = Compose(trunk, Motion.Vector(time, looks) + HeadLife(time), Fist("Left"), Fist("Right"), Leg(-1), Leg(1)) }
	end
end

-- The fist on an upright stick: thumb up, the back of the hand outward.
local function StickPlace(sign: number): CFrame
	local back = v(sign, 0.22, 0.05).Unit
	return Hand(v(sign * 0.37, 0.25, -0.53), v(-sign * 0.16, 0.05, -1), back)
end
local STICKS = { LeftStick = StickPlace(-1), RightStick = StickPlace(1) }

all.Fly = {
	Places = STICKS,
	Act = Flying("Fly", function()
		return 0
	end, {
		{ At = 0, To = v(0.02, 0.1, 0) },
		{ At = 0.7, To = v(-0.32, -0.1, 0), Over = 0.75 },
		{ At = 1.8, To = v(0.08, 0.3, 0.02), Over = 1.1 },
		{ At = 3.5, To = v(0.05, -0.12, -0.02), Over = 1.2 },
	}),
}

all.FlyLean = {
	Places = STICKS,
	Act = Flying("FlyLean", function(time)
		return Motion.Number(time, { { At = 0, To = 0.1 }, { At = 0.5, To = 1, Over = 2.1, Past = 0.04 }, { At = 3.8, To = 0.84, Over = 1.5 } })
	end, {
		{ At = 0, To = v(0.02, 0, 0) },
		{ At = 0.7, To = v(0.3, 0.06, 0), Over = 1.7 },
		{ At = 2.5, To = v(0.26, -0.24, -0.04), Over = 0.9 },
		{ At = 3.5, To = v(0.28, 0.05, 0), Over = 1.0 },
	}),
}

-- --- shots 6 and 7: the passage -------------------------------------------------------------

-- The photo hangs in the air, is taken at 1.95 s, brought before the visor and turned over.
all.CatchPhoto = {
	Places = { Photo = CFrame.new(0.1, 0.47, -0.62) * CFrame.Angles(rad(-8), rad(14), rad(10)) },
	Room = { Kind = "Passage", Back = v(-0.9, 0, -0.43) },
	Act = function(time: number, at: At): Shown
		local TAKEN = 1.95
		local stretch = Motion.Number(time, { { At = 0, To = 0.1 }, { At = 0.2, To = 1, Over = 1.2 }, { At = 2.25, To = 0.12, Over = 1.6 } })
		local drift = Motion.Wander3(time, 37, 0.07)
		-- It glides up to the picture, so that the arm stays bent and the forearm comes from below.
		local glide = Motion.Number(time, { { At = 0, To = 0 }, { At = 0.15, To = 1, Over = 1.7 }, { At = 2.4, To = 0.6, Over = 1.8 } })
		local hips = CFrame.new(drift * 0.02 + v(0.01, 0.01, -0.03) * stretch + v(-0.02, -0.1, -0.22) * glide)
			* CFrame.Angles(rad(-11) - 0.12 * stretch, rad(4) + 0.05 * drift.Y, rad(-7) + 0.07 * stretch)
		local trunk = Trunk(time, hips, v(-0.06 - 0.16 * stretch, 0.2 * stretch, 0.03), 1.3)
		-- The photo turns slowly until fingers close on it.
		local free = at("Photo")
		local spin = math.min(time, TAKEN) - TAKEN
		local waiting = free * CFrame.new(0, 0.012 * spin, 0.008 * spin) * CFrame.Angles(0.05 * spin, 0.14 * spin, 0.06 * spin)
		-- Taken from below by its lower right corner, the forearm under the hand and the palm turned to
		-- the film: the thumb reaches over the drawing's lower edge, and the fingers are bent behind it. The
		-- set's sheet is bowed: the last numbers are where its face is at the thumb and how it leans there.
		local corner = CFrame.new(0.063, -0.034, -0.0037) * CFrame.Angles(-0.055, -0.076, 0) * CFrame.Angles(0, math.pi, 0) * CFrame.Angles(0, 0, rad(16))
		local function OnSheet(place: CFrame): CFrame
			return place * corner * Rig.SHEET:Inverse()
		end
		local taking = OnSheet(waiting)
		-- Read off to the right and turned to the left, between the eyes in the helmet and the lens before
		-- the left shoulder, so that both see the drawing. Then it is turned over, and the lens has the
		-- back.
		local front = OnSheet(trunk.Chest * CFrame.new(0.25, 0.37, -0.3) * CFrame.Angles(0, rad(69), 0) * CFrame.Angles(rad(4), 0, 0) * CFrame.Angles(0, 0, rad(7)))
		local over = OnSheet(trunk.Chest * CFrame.new(0.08, 0.35, -0.37) * CFrame.Angles(rad(-20), rad(165), rad(-21)))
		local rest = Idle(time, trunk.Chest, "Right", 0.1)
		local right = Motion.Frame(time, {
			{ At = 0, To = rest.Hand },
			{ At = 0.3, To = taking * CFrame.new(0, 0.05, 0.075) * CFrame.Angles(rad(-14), 0, 0), Over = 1.25, Bow = v(0.05, -0.03, 0) },
			{ At = 1.3, To = taking, Over = 0.7 },
			{ At = 2.0, To = front, Over = 1.0, Bow = v(0.03, -0.02, 0) },
			{ At = 3.25, To = over, Over = 1.25, Bow = v(0.05, 0.02, 0.02) },
		})
		local fingers = Fingers(time, { { At = 0, To = LOOSE }, { At = 0.5, To = Rig.Between(THIN, OPEN, 0.55), Over = 0.9 }, { At = 1.62, To = THIN, Over = 0.4 } })
		local look = Motion.Vector(time, {
			{ At = 0, To = v(0.02, 0.06, 0) },
			{ At = 0.1, To = v(0.05, -0.14, -0.04), Over = 0.9 },
			{ At = 2.1, To = v(-0.16, -0.32, 0.05), Over = 1.0 },
			{ At = 3.5, To = v(-0.2, -0.12, -0.06), Over = 1.2 },
		})
		local leftLeg, rightLeg = Trailing(time, trunk.Hips, 0.75 - 0.3 * stretch, 0.05)
		return {
			Body = Compose(trunk, look + HeadLife(time), Idle(time, trunk.Chest, "Left", 0), ArmOf(right, "Right", fingers, v(0.35, -1, 0)), leftLeg, rightLeg),
			Lies = if time < TAKEN then waiting else nil,
			Pinch = Rig.PINCHED:Inverse() * Rig.SHEET * corner:Inverse(),
		}
	end,
}

-- Folds up against the lockers on the left, pushes off with hand and boot, glides out long.
all.PushOff = {
	Places = { Wall = CFrame.fromMatrix(v(-0.4, 0.12, 0.05), v(0, 0.42, 0.9).Unit, v(1, 0, 0)) },
	Room = { Kind = "Passage", Back = v(0, 0, 1) },
	Act = function(time: number, at: At): Shown
		local gather = Motion.Number(time, { { At = 0, To = 0.55 }, { At = 0, To = 1, Over = 0.55 }, { At = 0.62, To = 0, Over = 0.7 } })
		local go = Motion.Number(time, { { At = 0, To = 0 }, { At = 0.6, To = 1, Over = 1.15, Past = 0.06 } })
		local function Legs(late: number): number
			return Motion.Number(time - late, { { At = 0, To = 0 }, { At = 0.7, To = 1, Over = 1.25 } })
		end
		-- The body keeps off the wall while the arm is folded, or helmet and elbow would be in it.
		local off = Motion.Number(time, { { At = 0, To = 0.06 }, { At = 1.7, To = 0, Over = 1.4 } })
		local hips = CFrame.new(off - 0.07 * gather, -0.06 * gather, 0.05 * gather)
			* CFrame.Angles(rad(-16) - rad(42) * go, rad(8) * gather - rad(5) * go, rad(4) * gather - rad(8) * go)
		local trunk = Trunk(time, hips, v(-0.22 * gather + 0.16 * go, 0.22 * gather - 0.05 * go, 0.1 * gather), 1.2)
		local wall = OnPalm(at("Wall"))
		-- The left hand leaves the wall just before the arm is at its full length, which would jerk it.
		-- Then it trails, close to the body past the lockers and the frame of the door, and opens out
		-- again behind them.
		local close = trunk.Chest * Hand(v(-0.335, -0.31, -0.02), v(-0.15, -1, -0.3), v(-0.85, 0.3, 0.5))
		local trail = trunk.Chest * Hand(v(-0.42, -0.3, 0.0), v(-0.35, -1, -0.35), v(-0.85, 0.3, 0.5))
		local left = Motion.Frame(time, {
			{ At = 0, To = wall },
			{ At = 0.84, To = close, Over = 1.0, Bow = v(0.12, 0, 0) },
			{ At = 1.85, To = trail, Over = 1.1 },
		})
		-- The right one leads, long and out to the side: straight ahead, the arm would hide the glove
		-- from whoever looks after them.
		local tucked = trunk.Chest * Hand(v(0.25, -0.1, -0.29), v(-0.3, 0.25, -1), v(0.7, 0.75, 0))
		local ahead = trunk.Chest * Hand(v(0.6, 0.42, -0.12), v(0.75, 0.62, 0.1), v(0, -0.5, 0.86))
		local right = Motion.Frame(time, { { At = 0, To = tucked }, { At = 0.45, To = ahead, Over = 1.2, Bow = v(0.05, -0.03, 0) } })
		-- Knees drawn up, then the legs run out behind, one after the other.
		local function Leg(sign: number, late: number): Rig.Leg
			local drift = Motion.Wander3(time, 80 + sign * 5, 0.12) * 0.02
			local drawn = CFrame.new(sign * 0.13, -0.46, 0.09) * CFrame.Angles(rad(-20), 0, 0)
			-- One leg runs out long, the other stays bent and to the side.
			local long = if sign < 0
				then CFrame.new(-0.13, -0.825, 0.07) * CFrame.Angles(rad(-46), rad(6), 0)
				else CFrame.new(0.2, -0.63, 0.35) * CFrame.Angles(rad(-72), rad(-14), 0)
			return {
				Foot = trunk.Hips * (drawn:Lerp(long, Legs(late)) + drift),
				Pole = trunk.Hips:VectorToWorldSpace(v(sign * 0.25, 0.25, -1)),
			}
		end
		local look = Motion.Vector(time, {
			{ At = 0, To = v(-0.08, 0.35, 0) },
			{ At = 0.15, To = v(0.2, -0.05, 0), Over = 0.7 },
			{ At = 0.8, To = v(0.56, 0.04, 0.03), Over = 1.1 },
		})
		return {
			Body = Compose(
				trunk,
				look + HeadLife(time),
				ArmOf(left, "Left", Fingers(time, { { At = 0, To = PRESS }, { At = 0.87, To = LOOSE, Over = 0.8 } }), trunk.Chest:VectorToWorldSpace(v(0.1, -0.5, 1))),
				ArmOf(right, "Right", Alive(Fingers(time, { { At = 0, To = LOOSE }, { At = 0.6, To = OPEN, Over = 0.9 } }), time, 9, 0.05), trunk.Chest:VectorToWorldSpace(v(1, -0.6, 0.2))),
				Leg(-1, 0),
				Leg(1, 0.22)
			),
		}
	end,
}

-- --- shot 8: the module ---------------------------------------------------------------------

-- How far the handle has come out, in metres: it sticks, gives, stops short, then runs.
function Clips.Pulled(time: number): number
	return Motion.Number(time, {
		{ At = 0, To = 0 },
		{ At = 1.75, To = 0.018, Over = 0.3 },
		{ At = 2.35, To = 0.13, Over = 1.0 },
		{ At = 3.4, To = 0.34, Over = 1.5, Past = 0.03 },
	})
end

all.PullModule = {
	Places = {
		Handle = CFrame.new(0.1, 0.3, -0.56),
		Brace = CFrame.fromMatrix(v(-0.29, 0.47, -0.59), v(0.98, -0.2, 0).Unit, v(0, 0, 1)),
	},
	Room = { Kind = "Bay", Back = v(0, 0, 1) },
	Act = function(time: number, at: At): Shown
		local out = Clips.Pulled(time)
		local strain = Motion.Number(time, { { At = 0, To = 0 }, { At = 1.25, To = 1, Over = 0.6 }, { At = 2.5, To = 0.6, Over = 0.7 }, { At = 3.4, To = 0.9, Over = 0.6 }, { At = 4.7, To = 0.1, Over = 1.2 } })
		local away = out * 0.4
		-- A last look into the open bay.
		local peer = Motion.Number(time, { { At = 0, To = 0 }, { At = 5.0, To = 0.7, Over = 1.3 } })
		-- The rear foot steps back once, when the box begins to run, and the hips come down with it.
		local step = math.clamp((time - 3.25) / 0.75, 0, 1)
		local glide = step * step * (3 - 2 * step)
		local lifted = 0.055 * math.sin(math.pi * step)
		local trunk = Trunk(
			time,
			CFrame.new(-0.02 * strain + 0.05 * peer, TALL * 0.5 - 0.045 * strain - 0.03 * glide, away * 0.7) * CFrame.Angles(rad(4) * strain, rad(-7) * strain, rad(-2) * strain),
			v(-0.1 + 0.07 * strain - 0.12 * peer, 0.1 - 0.2 * strain, 0.05 * strain - 0.06 * peer),
			0.9
		)
		local shake = Motion.Wander3(time, 71, 2.2) * 0.0022 * strain
		local handle = at("Handle")
		-- The way out of the wall is the handle's own +Z.
		-- From above, with the knuckles up and the fingers round the far side: whoever looks over the
		-- shoulder sees a closed fist on the bar.
		local grip = OnBar(handle * CFrame.new(0, 0, out) * CFrame.Angles(rad(24), 0, 0)) + shake
		local right = Motion.Frame(time, {
			{ At = 0, To = Idle(time, trunk.Chest, "Right", 0.55).Hand },
			{ At = 0.05, To = grip * CFrame.new(0, 0.03, 0.09), Over = 0.85, Bow = v(0.05, 0.02, 0.03) },
			{ At = 0.7, To = grip, Over = 0.5 },
		})
		-- The left hand holds against the wall until the box has come loose. Then it takes the upper
		-- edge of the front, which is 0.17 over the middle and 0.087 behind the handle, with the palm on
		-- the edge and the fingers on the lid behind it, and both hands draw.
		local brace = OnPalm(at("Brace"))
		local edge = OnPalm(handle * CFrame.new(-0.235, 0.157, out - 0.055) * CFrame.Angles(0, rad(-8), 0) * CFrame.Angles(rad(-3), 0, 0)) + shake
		local left = Motion.Frame(time, {
			{ At = 0, To = Idle(time, trunk.Chest, "Left", 0.8).Hand },
			{ At = 0.35, To = brace * CFrame.new(0, 0.035, 0.02), Over = 0.95, Bow = v(-0.04, 0.02, 0.03) },
			{ At = 1.05, To = brace, Over = 0.4 },
			{ At = 2.0, To = edge, Over = 0.95, Bow = v(0, 0.08, 0.13) },
		})
		-- The elbow sinks as the box comes near. Out at the side, the folded arm would point along it and
		-- the sleeve would turn over.
		local elbow = Motion.Vector(time, { { At = 0, To = v(-1, -0.25, 0.6) }, { At = 2.1, To = v(-0.55, -1, 0.1), Over = 1.6 } })
		local bay = handle.Position + v(-0.02, 0.06, 0.05)
		local eyes = LookAt(trunk.Chest, bay)
		local look = Motion.Vector(time, {
			{ At = 0, To = v(0, 0.1, 0) },
			{ At = 0.0, To = eyes, Over = 0.7 },
			{ At = 1.8, To = eyes + v(-0.1, 0.12, 0.08), Over = 0.8 },
			{ At = 4.6, To = eyes + v(0.02, 0, -0.07), Over = 1.1 },
		})
		local leftLeg, rightLeg = Planted(v(-0.15, 0, -0.14), v(0.15, lifted, 0.06 + 0.15 * glide))
		return {
			Body = Compose(
				trunk,
				look + HeadLife(time),
				ArmOf(left, "Left", Fingers(time, { { At = 0, To = LOOSE }, { At = 0.5, To = PRESS, Over = 0.7 }, { At = 2.05, To = LOOSE, Over = 0.4 }, { At = 2.4, To = EDGE, Over = 0.5 } }), elbow),
				ArmOf(right, "Right", Fingers(time, { { At = 0, To = LOOSE }, { At = 0.15, To = OPEN, Over = 0.5 }, { At = 0.95, To = RAIL, Over = 0.4 } }), v(0.75, -1, 0.35)),
				leftLeg,
				rightLeg
			),
		}
	end,
}

-- --- walking ----------------------------------------------------------------------------------

type Gait = { Pace: number, Cycle: number, Lift: number, Heavy: number, Wide: number }
-- Feet and hips of a walk whose ground runs back at `Pace`. A foot stands still on that ground
-- from heel to toe, so the frame must go ahead at the same pace. `Heavy` peels the heel, holds,
-- and drops the boot flat, as a magnet takes it.
local function Walk(time: number, gait: Gait): (CFrame, Rig.Leg, Rig.Leg, number)
	local STAND = 0.63
	local phase = time / gait.Cycle
	local half = gait.Pace * gait.Cycle * STAND / 2
	local function Leg(sign: number, offset: number): Rig.Leg
		local p = (phase + offset) % 1
		local z, y, pitch, toe
		if p < STAND then
			local s = p / STAND
			z = -half + 2 * half * s
			-- Heel first, flat, then the heel comes up over the toes.
			local land = math.clamp(1 - s / 0.14, 0, 1)
			local peel = math.clamp((s - 0.72) / 0.28, 0, 1)
			local rise = rad(24) * peel * peel
			pitch = rad(15) * land * land * (1 - 0.6 * gait.Heavy) - rise
			toe = rise
			y = 0.13 * math.sin(rise) * 1.05
		else
			local s = (p - STAND) / (1 - STAND)
			local ease = s * s * (3 - 2 * s)
			-- The magnet lets go late and takes hold early.
			ease += (s * s * s * (s * (6 * s - 15) + 10) - ease) * gait.Heavy
			z = half - 2 * half * ease
			local up = math.sin(math.pi * s ^ 0.82)
			y = 0.0572 * (1 - math.clamp(s / 0.4, 0, 1)) ^ 2 + gait.Lift * up
			pitch = -rad(24) * (1 - math.clamp(s / 0.55, 0, 1)) ^ 1.5 + rad(15) * (1 - 0.6 * gait.Heavy) * math.clamp((s - 0.5) / 0.5, 0, 1) ^ 2
			toe = rad(24) * (1 - math.clamp(s / 0.3, 0, 1)) ^ 2
		end
		return {
			Foot = Foot(sign * gait.Wide, FLOOR + ANKLE + y, z, pitch, sign * rad(-8)),
			Pole = v(sign * 0.15, 0.1, -1),
			Toe = toe,
		}
	end
	local turn = phase * 2 * math.pi
	-- Weight goes over the standing foot; the hips dip as both feet are down.
	local hips = CFrame.new(-0.028 * math.sin(turn + 0.35), -0.012 - 0.014 * math.cos(2 * turn + 0.25), 0.008 * math.sin(2 * turn))
		* CFrame.Angles(0, 0.075 * math.cos(turn), 0.03 * math.sin(turn + 0.3))
	return hips, Leg(-1, 0), Leg(1, 0.5), turn
end

local TORCH_GAIT = { Pace = 0.54, Cycle = 1.42, Lift = 0.05, Heavy = 0.25, Wide = 0.105 }
local RAIL_GAIT = { Pace = 0.72, Cycle = 1.3, Lift = 0.06, Heavy = 0.85, Wide = 0.115 }

-- Walks in, sweeps the light over a pod on the right, then settles it on the door ahead.
all.TorchWalk = {
	Places = { Pod = CFrame.new(1.5, 0.15, -2.4), Door = CFrame.new(0.1, 0.35, -7) },
	Act = function(time: number, at: At): Shown
		local walked, leftLeg, rightLeg, turn = Walk(time, TORCH_GAIT)
		local pod, door = at("Pod").Position, at("Door").Position
		-- The light runs along the pod and leaves it for the door.
		local aim = Motion.Vector(time, {
			{ At = 0, To = v(0.35, -0.75, -3) },
			{ At = 0.7, To = pod + v(0, 0.35, 0.5), Over = 1.3 },
			{ At = 1.9, To = pod + v(0, -0.3, -0.35), Over = 1.6 },
			{ At = 3.8, To = door, Over = 1.7, Past = 0.05 },
		})
		local toward = math.clamp(math.atan2(aim.X, math.max(-aim.Z, 0.4)), -0.9, 0.9)
		local late = Motion.Wander3(time, 91, 0.16)
		local trunk = Trunk(time, walked, v(-0.09, -0.28 * toward - 0.09 * math.cos(turn - 0.4), 0.02 * math.sin(turn)), 0.6)
		-- Held at the shoulder: the light looks out of the little finger's side of the fist.
		local fist = trunk.Chest:PointToWorldSpace(v(0.335, 0.215, -0.235)) + late * 0.006
		local way = (aim - fist).Unit
		local fingers = (v(-0.12, 1, -0.1) - way * way:Dot(v(-0.12, 1, -0.1))).Unit
		local bar = CFrame.fromMatrix(fist, way, (-fingers):Cross(way), -fingers)
		local right = OnBar(bar)
		local look = LookAt(trunk.Chest, trunk.Chest.Position + (aim - trunk.Chest.Position) * 0.8 + v(0, 0.1, 0))
		-- The free arm swings little: the suit is stiff.
		local swing = math.sin(turn - 0.5)
		local loose = Idle(time, trunk.Chest, "Left", 0.86)
		loose.Hand = CFrame.new(0, 0.012 * math.abs(swing), -0.06 * swing) * loose.Hand
		return {
			Body = Compose(
				trunk,
				look + HeadLife(time) + v(0.012 * math.cos(2 * turn), 0, 0),
				loose,
				ArmOf(right, "Right", TORCH, trunk.Chest:VectorToWorldSpace(v(0.8, -1, -0.05))),
				leftLeg,
				rightLeg
			),
			Torch = 1,
		}
	end,
}

-- Magnet boots along a rail on the right: the hand slides on, grips, and the body passes it.
all.RailWalk = {
	Places = { Rail = CFrame.new(0.37, 0.06, -0.2) * CFrame.Angles(0, rad(90), 0) },
	Room = { Kind = "Night", Up = v(-0.259, 0.966, 0), Back = v(-1, 0, 0) },
	Act = function(time: number, at: At): Shown
		-- The first step is under way: half way through the shot the weight is on the right leg alone.
		local walked, leftLeg, rightLeg, turn = Walk(time - 0.15, RAIL_GAIT)
		local toPlanet = Motion.Number(time, { { At = 0, To = 0 }, { At = 0.7, To = 1, Over = 1.5 }, { At = 3.6, To = 0.45, Over = 1.5 } })
		local trunk = Trunk(time, walked * CFrame.new(0.02, -0.014, 0), v(-0.1, -0.08 * math.cos(turn - 0.4) - 0.12 - 0.22 * toPlanet, -0.03 + 0.035 * math.sin(turn)), 0.6)
		local rail = at("Rail")
		local along = rail.RightVector
		if along.Z > 0 then
			along = -along
		end
		-- The hand runs along the rail behind the shoulder in a loose fist, a little ahead and back with
		-- every stride. The arm hangs back from a chest that is turned to the planet.
		local shoulder = trunk.Chest:PointToWorldSpace(v(0.2, 0.145, 0))
		local beside = rail.Position + along * (shoulder - rail.Position):Dot(along)
		local back = 0.25 - 0.05 * math.sin(turn - 0.6)
		local up = v(0.45, 1, 0.1)
		local held = OnBar(CFrame.fromMatrix(beside - along * back, -along, (up - along * up:Dot(along)).Unit))
		local loose = Idle(time, trunk.Chest, "Left", 0.45)
		loose.Hand = CFrame.new(0, 0.03 * math.sin(turn - 0.5), -0.1 * math.sin(turn - 0.5)) * loose.Hand
		local look = Motion.Vector(time, {
			{ At = 0, To = v(-0.26, 0.02, 0) },
			{ At = 0.6, To = v(-0.04, -0.72, 0.04), Over = 1.4 },
			{ At = 3.5, To = v(-0.08, -0.1, 0), Over = 1.4 },
		})
		return {
			Body = Compose(trunk, look + HeadLife(time) + v(0.015 * math.cos(2 * turn), 0, 0), loose, ArmOf(held, "Right", RAIL, v(0.7, 0.1, 1)), leftLeg, rightLeg),
		}
	end,
}

-- --- shot 10: the crate ---------------------------------------------------------------------------

-- How far the crate has been pushed on, in metres.
function Clips.Pushed(time: number): number
	return Motion.Number(time, { { At = 0, To = 0 }, { At = 1.2, To = 0.17, Over = 2.4 } }) + 0.02 * math.max(time - 3.4, 0)
end

-- Where a crate that hangs on its cable is after `time`, from its middle at rest, whose -Z is the
-- way it is pushed. It bobs and turns slowly, and goes on after the hand has let go of it.
function Clips.Crate(time: number): CFrame
	local on = Clips.Pushed(time) + 0.07 * math.max(time - 3.6, 0)
	local turn = 0.12 + 0.1 * math.max(time - 0.8, 0)
	return CFrame.new(0, 0.02 * math.sin(time * 1.1), -on)
		* CFrame.Angles(0, turn, 0)
		* CFrame.Angles(0.025 * math.sin(time * 0.7 + 1), 0, -0.02 * math.sin(time * 0.9))
end

-- The palm on the raised plate at the crate's end, from the crate's middle, fingers up and outward.
local ON_CRATE = CFrame.fromMatrix(v(0.085, -0.045, 0.613), v(1, 0, 0), v(0, 0, 1)) * CFrame.Angles(0, rad(-14), 0)

all.GuideCrate = {
	Places = {
		Rail = CFrame.new(-0.36, 0.1, -0.2) * CFrame.Angles(0, rad(-90), 0),
		Crate = function(seconds: number): CFrame
			return CFrame.new(0.12, 0.33, -1.1) * Clips.Crate(seconds)
		end,
	},
	Room = { Kind = "Night", Up = v(0, 0.966, 0.259), Back = v(-0.6, 0, 0.8), Near = { Way = v(0.1, -0.15, -1), Half = 0.55 } },
	Act = function(time: number, at: At): Shown
		local press = Motion.Number(time, { { At = 0, To = 0 }, { At = 0.45, To = 1, Over = 1.3 }, { At = 3.2, To = 0.1, Over = 1.3 } })
		-- The body leans the way the crate is pushed, and comes after it a little.
		local crate, rest = at("Crate"), at("Crate", 0)
		local way = rest.LookVector
		way = (way - v(0, way.Y, 0)).Unit
		local pushed = math.max((crate.Position - rest.Position):Dot(way), 0)
		local rail = at("Rail")
		local trunk = Trunk(
			time,
			CFrame.new(way * (0.12 * press + 0.05 * math.min(pushed / 0.17, 1)) + v(0, TALL * 0.2 - 0.055 * press, 0)) * CFrame.Angles(rad(-3) * press, rad(3), 0),
			v(-0.05 - 0.03 * press, 0.14 + 0.12 * press, 0.03 * press),
			1
		)
		-- The palm goes with the crate for as long as it pushes.
		local FREE = 3.35
		local palm = OnHeel(at("Crate", math.min(time, FREE)) * ON_CRATE)
		local right = Motion.Frame(time, {
			{ At = 0, To = palm * CFrame.new(0.02, 0.09, 0.06) * CFrame.Angles(rad(-28), 0, 0) },
			{ At = 0.15, To = palm, Over = 0.95 },
			-- Lets it go and stays open beside it, ready to catch.
			{ At = FREE, To = palm * CFrame.new(0, 0.13, 0.05) * CFrame.Angles(rad(-32), 0, 0), Over = 1.2 },
		})
		local eyes = LookAt(trunk.Chest, crate.Position - way * 0.25 + v(0.14, 0.12, 0))
		local look = Motion.Vector(time, {
			{ At = 0, To = eyes + v(-0.1, 0, 0) },
			{ At = 1.0, To = eyes, Over = 1.2 },
			{ At = 3.0, To = eyes + v(0.16, 0.05, 0.05), Over = 1.4 },
		})
		-- A hand's breadth nearer than the place says, the thumb ahead and the fingers down the far side,
		-- so that the forearm comes from above and behind and the wrist bends no more than a wrist can.
		local hold = OnBar(rail * CFrame.new(0.08, 0, 0) * CFrame.Angles(0, math.pi, 0) * CFrame.Angles(rad(-45), 0, 0) * CFrame.Angles(0, ASLANT, 0))
		-- The front foot takes the weight of the push.
		local leftLeg, rightLeg = Planted(v(-0.14, 0, -0.18), v(0.15, 0, 0.06))
		return {
			Body = Compose(
				trunk,
				look + HeadLife(time),
				ArmOf(hold, "Left", BESIDE, v(-0.6, -0.8, 0.6)),
				ArmOf(right, "Right", Fingers(time, { { At = 0, To = OPEN }, { At = 0.5, To = BRACE, Over = 0.6 }, { At = 3.4, To = OPEN, Over = 0.8 } }), v(0.5, -1, 0.1)),
				leftLeg,
				rightLeg
			),
		}
	end,
}

-- --- shot 11: the crate again ---------------------------------------------------------------------

-- Leans on the end of a hanging crate with both palms and long arms, one foot far behind, and goes
-- along with it in slow sidesteps with a small push in each. From the side the hands stand against the
-- crate's edge, so a lens there sees that they touch.
all.SteadyCrate = {
	Places = {
		-- The end with the hands on +Z.
		Crate = function(seconds: number): CFrame
			return CFrame.new(0.05 * seconds, 0.43 + 0.03 * math.sin(seconds * 0.6), -1.12) * CFrame.Angles(0, 0.03 * seconds, 0)
		end,
	},
	Room = { Kind = "Night", Up = v(0.036, 0.966, -0.256), Back = v(0.14, 0, -0.99), Near = { Way = v(0, -0.2, -1), Half = 0.6 } },
	Act = function(time: number, at: At): Shown
		-- How far the end of the crate has gone since the start, over the floor.
		local from = at("Crate", 0):PointToWorldSpace(v(0, 0, 0.6))
		local function Gone(seconds: number): Vector3
			local off = at("Crate", seconds):PointToWorldSpace(v(0, 0, 0.6)) - from
			return v(off.X, 0, off.Z)
		end
		local crate = at("Crate")
		local hold = Motion.Number(time, { { At = 0, To = 0.45 }, { At = 0.9, To = 1, Over = 1.3 }, { At = 3.4, To = 0.8, Over = 1.4 } })
		-- The boot that is on the way takes the weight off the other side.
		local STEPS: { [string]: { number } } = { Right = { 0.7, 2.7 }, Left = { 1.7, 3.8 } }
		local OVER = 0.75
		local lean = 0
		local function Leg(side: "Left" | "Right", stand: Vector3, out: number): Rig.Leg
			local place, lift = stand, 0
			for _, start in STEPS[side] do
				local share = math.clamp((time - start) / OVER, 0, 1)
				local eased = share * share * (3 - 2 * share)
				place = place:Lerp(stand + Gone(start + OVER + 0.5), eased)
				lift += math.sin(math.pi * share) ^ 2
			end
			lean += (if side == "Left" then 1 else -1) * lift
			return { Foot = Foot(place.X, FLOOR + ANKLE + 0.045 * lift, place.Z, rad(-7) * lift, rad(out)), Pole = KNEE[side] }
		end
		local leftLeg, rightLeg = Leg("Left", v(-0.2, 0, 0.42), 12), Leg("Right", v(0.08, 0, -0.04), -10)
		local along = Gone(time)
		-- The body turns with the end it leans on, or the far hand would come off.
		local faced = at("Crate", 0):VectorToObjectSpace(crate.LookVector)
		local yaw = math.atan2(-faced.X, -faced.Z)
		-- The push of a step comes from the foot that stands, up through the body into the arms.
		local push = 0.75 * hold + 0.4 * math.abs(lean)
		local trunk = Trunk(
			time,
			CFrame.new(along.X * 0.95 - 0.07 + 0.016 * lean, TALL * 0.2 - 0.05 - 0.012 * push, along.Z + 0.2 - 0.05 * push) * CFrame.Angles(0, yaw, 0) * CFrame.Angles(rad(-9) - rad(4) * push, rad(-2), rad(-1.2) * lean),
			v(-0.1 - 0.07 * push, -0.05, 0.02),
			0.6
		)
		local left = OnPalm(crate * CFrame.fromMatrix(v(-0.38, 0.01, 0.5975), v(1, 0, 0), v(0, 0, 1)) * CFrame.Angles(0, rad(4), 0))
		local flat_ = OnPalm(crate * CFrame.fromMatrix(v(0.095, -0.03, 0.613), v(1, 0, 0), v(0, 0, 1)) * CFrame.Angles(0, rad(-8), 0))
		local right = Motion.Frame(time, {
			{ At = 0, To = flat_ * CFrame.new(0.02, 0.07, 0.03) * CFrame.Angles(rad(-18), 0, 0) },
			{ At = 0.05, To = flat_, Over = 0.8 },
		})
		-- From the crate up its sling to what carries it, and back to the hands.
		local low, high = LookAt(trunk.Chest, crate:PointToWorldSpace(v(-0.2, 0.05, 0.3))), LookAt(trunk.Chest, crate:PointToWorldSpace(v(0, 1.0, 0)))
		local look = Motion.Vector(time, {
			{ At = 0, To = low },
			{ At = 1.7, To = high, Over = 1.1 },
			{ At = 3.6, To = low, Over = 1.2 },
		})
		return {
			Body = Compose(
				trunk,
				look + HeadLife(time),
				ArmOf(left, "Left", PRESS, v(-0.35, -1, 0.1)),
				ArmOf(right, "Right", Fingers(time, { { At = 0, To = OPEN }, { At = 0.15, To = PRESS, Over = 0.7 } }), v(0.4, -1, 0.1)),
				leftLeg,
				rightLeg
			),
		}
	end,
}

-- --- shots 12 and 13: the bench -------------------------------------------------------------------

-- The chip is in the fingers from the start, in its slot from the first of these seconds on, and let
-- go at the second.
local CHIP_IN, CHIP_FREE = 3.15, 4.0

all.FitChip = {
	Close = true,
	Places = {
		-- Where the chip ends up: X along its long side, Y up out of the slot, Z toward the thumb.
		Slot = CFrame.new(0.03, 0.17, -0.47) * CFrame.Angles(0, rad(28), 0),
		Steady = CFrame.fromMatrix(v(-0.17, 0.13, -0.45), v(0, -0.2, -0.98).Unit, v(-0.97, 0.2, -0.04).Unit),
	},
	Act = function(time: number, at: At): Shown
		local slot = at("Slot")
		local bow = Motion.Number(time, { { At = 0, To = 0.55 }, { At = 0.4, To = 1, Over = 1.5 }, { At = 4.4, To = 0.25, Over = 1.7 } })
		local trunk = Trunk(time, CFrame.new(0, TALL - 0.015 * bow, 0.08) * CFrame.Angles(rad(-5) * bow, 0, 0), v(-0.2 * bow - 0.03, 0.02, 0), 0.7)
		-- Finger and thumb have the long edges, so the hand can only lean about the line between them:
		-- it comes from above and the right.
		local between = slot * CFrame.Angles(0, 0, math.pi) * CFrame.Angles(0, 0, rad(-32))
		local into = OnPinch(between, "Right")
		local fine = Motion.Wander3(time, 97, 0.8) * 0.0016
		local above = into + v(0.012, 0.075, 0.02)
		local pressing = Motion.Number(time, { { At = 0, To = 0 }, { At = 2.55, To = 1, Over = 0.3 }, { At = CHIP_FREE - 0.1, To = 0, Over = 0.4 } })
		local right = Motion.Frame(time, {
			{ At = 0, To = into + v(0.17, 0.1, 0.09) },
			{ At = 0.1, To = above, Over = 1.25, Bow = v(0, 0.04, 0) },
			{ At = 1.45, To = into + v(0.002, 0.012, 0.003), Over = 0.85 },
			{ At = 2.2, To = into, Over = 0.45 },
			{ At = CHIP_FREE + 0.12, To = into + v(0.03, 0.07, 0.02), Over = 0.7 },
			{ At = 4.6, To = trunk.Chest * Hand(v(0.32, -0.16, -0.2), v(-0.35, -0.25, -1), v(0.5, 0.85, -0.1)), Over = 1.4, Bow = v(0.03, 0.05, 0) },
		}) + fine - v(0, 0.003 * pressing, 0)
		-- Turned on its palm towards the other hand, so that the wrist runs on from the forearm and the
		-- unit on it is on top.
		local steady = OnPalm(at("Steady") * CFrame.Angles(0, rad(-35), 0))
		local left = Motion.Frame(time, {
			{ At = 0, To = steady },
			{ At = 4.0, To = trunk.Chest * Hand(v(-0.22, -0.21, -0.36), v(0.2, -0.35, -1), v(-0.45, 0.9, -0.2)), Over = 1.6, Bow = v(-0.03, 0.03, 0) },
		})
		local eyes = LookAt(trunk.Chest, slot.Position)
		local look = Motion.Vector(time, {
			{ At = 0, To = eyes + v(0.03, -0.1, 0) },
			{ At = 0.5, To = eyes + v(-0.02, 0, 0.06), Over = 1.0 },
			{ At = 2.5, To = eyes + v(-0.05, 0.02, 0.02), Over = 0.4 },
			-- Straightens and looks the robot in the face as its lamps come on.
			{ At = 4.3, To = eyes + v(0.2, 0.05, -0.1), Over = 1.3 },
		})
		local leftLeg, rightLeg = Planted(v(-0.14, 0, -0.02), v(0.14, 0, 0.05))
		return {
			Body = Compose(
				trunk,
				look + HeadLife(time),
				ArmOf(left, "Left", Fingers(time, { { At = 0, To = Rig.Between(PRESS, LOOSE, 0.1) }, { At = 4.0, To = LOOSE, Over = 0.9 } }), v(-0.9, -0.4, -0.45)),
				ArmOf(right, "Right", Fingers(time, { { At = 0, To = CHIP }, { At = CHIP_FREE, To = Rig.Between(CHIP, OPEN, 0.5), Over = 0.35 }, { At = 4.7, To = LOOSE, Over = 1 } }), v(0.95, -0.55, 0.35)),
				leftLeg,
				rightLeg
			),
			Lies = if time >= CHIP_IN then slot else nil,
			Pinch = between:Inverse() * slot,
		}
	end,
}

-- The second at which the finger touches the wrist unit.
local TAP = 2.5

local wristSolved: Rig.Solved = { Frames = {}, Flex = {}, Missed = 0 }
all.ReadWrist = {
	Close = true,
	Places = {},
	Act = function(time: number): Shown
		local up = Motion.Number(time, { { At = 0, To = 0 }, { At = 0.1, To = 1, Over = 1.35, Past = 0.03 } })
		local trunk = Trunk(time, CFrame.new(0, TALL, 0), v(-0.05 - 0.06 * up, 0.06 * up, 0.02), 0.9)
		-- The forearm lies level and across, so that the ring and the glove show past the unit.
		local shown = trunk.Chest * Hand(v(0.12, 0.256, -0.446), v(1, 0.05, -0.05), v(0.2, -0.12, 0.97))
		local low = Idle(time, trunk.Chest, "Left", 0.85)
		local touch = Motion.Number(time, { { At = 0, To = 0 }, { At = TAP - 0.22, To = 1, Over = 0.24 }, { At = TAP + 0.12, To = 0, Over = 0.4 } })
		-- The arm gives a little under the tap.
		local left = ArmOf(
			Motion.Frame(time, {
				{ At = 0, To = low.Hand },
				-- By way of the back of the hand up: from the hip straight to the picture the hand would roll over
				-- backwards, which no wrist can.
				{ At = 0.1, To = trunk.Chest * Hand(v(-0.2, -0.08, -0.35), v(0.65, -0.45, -0.6), v(-0.1, 0.9, -0.4)), Over = 0.8 },
				{ At = 0.4, To = shown, Over = 1.1 },
			}) + v(0, -0.004, 0.003) * touch,
			"Left",
			Alive(Fingers(time, { { At = 0, To = LOOSE }, { At = 0.5, To = Rig.Between(LOOSE, OPEN, 0.3), Over = 1 } }), time, 57, 0.04),
			trunk.Chest:VectorToWorldSpace(v(-1, -0.28 + 0.65 * up, -0.1 * up))
		)
		local rest = Idle(time, trunk.Chest, "Right", 0.88)
		local leftLeg, rightLeg = Planted()
		local body = Compose(trunk, Vector3.zero, left, rest, leftLeg, rightLeg)
		-- Where the unit is follows from the arm, so that arm is worked out first.
		local solved = Rig.Solve(body, wristSolved)
		local unit = solved.Frames[Rig.Index.LeftForearmB] * Gear.GLASS
		local tip, round_ = Rig.Tip(2, POINT[2])
		local spot = solved.Frames[Rig.Index.LeftForearmB] * Gear.TX
		-- The finger comes to the key from below and the right, so that the glass stays in sight.
		local fingersWay = trunk.Chest:VectorToWorldSpace(v(-0.62, 0.42, -0.6)).Unit
		local tapping = Hand(Vector3.zero, fingersWay, trunk.Chest:VectorToWorldSpace(v(0.45, 0.75, 0.5)))
		local onGlass = tapping + (spot.Position + unit.UpVector * round_ * 0.95 - tapping:VectorToWorldSpace(tip))
		local hover = onGlass + unit.UpVector * 0.045 - fingersWay * 0.03
		-- After the tap it clears the page at once, off to the right.
		local aside = onGlass + trunk.Chest:VectorToWorldSpace(v(0.14, -0.2, 0.06))
		body.Right = ArmOf(
			Motion.Frame(time, {
				{ At = 0, To = rest.Hand },
				-- By way of the ribs, so that the hand turns over in one sense only. It waits there below
				-- the picture and comes into it with the finger out.
				{ At = 0.6, To = trunk.Chest * Hand(v(0.31, -0.12, -0.3), v(-0.35, -0.1, -0.9), v(0.55, 0.8, 0.1)), Over = 1.1 },
				{ At = 1.6, To = hover, Over = 0.68 },
				{ At = TAP - 0.22, To = onGlass, Over = 0.24 },
				{ At = TAP + 0.12, To = aside, Over = 0.6 },
				{ At = TAP + 0.5, To = rest.Hand, Over = 1.4, Bow = v(0.05, 0, -0.04) },
			}),
			"Right",
			Fingers(time, { { At = 0, To = LOOSE }, { At = 1.0, To = POINT, Over = 0.6 }, { At = TAP + 0.8, To = LOOSE, Over = 0.8 } }),
			trunk.Chest:VectorToWorldSpace(v(1, -0.75, 0.15))
		)
		local eyes = LookAt(trunk.Chest, unit.Position)
		body.Head = Motion.Vector(time, {
			{ At = 0, To = v(-0.02, -0.1, 0) },
			{ At = 0.25, To = eyes, Over = 1.1 },
			{ At = TAP + 0.3, To = eyes + v(0.05, -0.05, 0.05), Over = 0.9 },
		}) + HeadLife(time)
		return { Body = body, Page = if time >= TAP then 1 else 0 }
	end,
}

return Clips
