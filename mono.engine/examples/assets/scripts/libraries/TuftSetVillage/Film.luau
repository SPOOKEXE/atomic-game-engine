--!strict
-- The village's five shots: where the camera is and what Tuft does. Feet ask `Layout` for the height of what
-- they stand on.

local Catch = require(script.Parent.Catch)
local Glance = require(script.Parent.Glance)
local Layout = require(script.Parent.Layout)
local Clips = require(script.Parent.Parent.TuftCritter.Clips)
local Actor = require(script.Parent.Parent.TuftShow.Actor)
local Types = require(script.Parent.Parent.TuftShow.Types)

local Film = {}

local function V(x: number, y: number, z: number): Vector3
	return Vector3.new(x, y, z)
end

local function on(x: number, z: number): CFrame
	return Layout.On(x, z)
end

local function deck(x: number, z: number): CFrame
	return CFrame.new(x, Layout.BridgeTop(x), z)
end

-- Feet at a place, looking at another on the level.
local function facing(at: Vector3, toward: Vector3): CFrame
	return CFrame.lookAlong(at, (toward - at) * Vector3.new(1, 0, 1))
end

-- A place on an arc through the air, `rise` metres over the higher of its two ends.
local function flight(from: Vector3, to: Vector3, rise: number, t: number): Vector3
	local top = math.max(from.Y, to.Y) + rise
	local up, down = math.sqrt(top - from.Y), math.sqrt(top - to.Y)
	local fall = t * (up + down) - up
	local flat = from:Lerp(to, t)
	return Vector3.new(flat.X, top - fall * fall, flat.Z)
end

local function arc(from: Vector3, to: Vector3, rise: number): { CFrame }
	local frames = {}
	for step = 0, 8 do
		frames[step + 1] = CFrame.new(flight(from, to, rise, step / 8))
	end
	return frames
end

local near, far = Layout.BoulderNear, Layout.BoulderFar
local nearTop = Layout.On(near.At.X, near.At.Y, near.Top).Position
local farTop = Layout.On(far.At.X, far.At.Y, far.Top).Position
-- The leap: from where, when, how long and how high; where the acorn hangs is where the hands then are.
local leap = nearTop + (farTop - nearTop) * V(0.16, 0, 0.16)
local LEAP_AT, LEAP_FOR, LEAP_RISE = 0.99, 0.86, 0.85
-- The clip of the catch starts here, with the crouch.
Film.CATCHES = 0.85
Film.CAUGHT = Film.CATCHES + Catch.CLOSED
local AWAY = farTop - nearTop
local caughtFrom = flight(leap, farTop, LEAP_RISE, (Film.CAUGHT - LEAP_AT) / LEAP_FOR)
Film.Acorn = facing(caughtFrom, caughtFrom + AWAY):PointToWorldSpace(Catch.Between(Catch.CLOSED))
-- The turn to us begins in the air: how much of the way to `ASIDE` is done when Tuft lands.
local TURNS_AT, LANDS_TURNED, ASIDE = 1.5, 0.75, V(3, 0, -1)
local function turned(share: number): CFrame
	return facing(Vector3.zero, AWAY).Rotation:Lerp(facing(Vector3.zero, ASIDE).Rotation, share)
end
local function leaping(): { CFrame }
	local frames = arc(leap, farTop, LEAP_RISE)
	for index, frame in frames do
		local seconds = LEAP_AT + LEAP_FOR * (index - 1) / (#frames - 1)
		frames[index] = frame * turned(LANDS_TURNED * Layout.Smooth(TURNS_AT, LEAP_AT + LEAP_FOR + 0.1, seconds))
	end
	return frames
end
-- When Tuft holds it up for us to see.
Film.SHOWN = 2.45

local caps: { Vector3 } = {}
for index, cap in Layout.Caps do
	caps[index] = Layout.On(Layout.CapTrunk.X, Layout.CapTrunk.Y).Position + cap.At
end

-- Seconds of one bounce, and until the feet leave the cap, as in the clip.
local BOUNCE, LEAVES = 0.82, 0.26
Film.BOUNCE, Film.LEAVES = BOUNCE, LEAVES
Film.DIP = 0.16
-- Seconds in which the last cap sinks under Tuft and comes back.
Film.SETTLES = 0.4

-- From one cap to the next, over what the clip itself hops: higher in the middle, so that the feet clear the rim, and
-- bowed outwards from the trunk, where the camera is. `turned` is the way Tuft looks at the end.
local HIGHER, OUTWARDS = 0.2, 0.14
local function hop(from: Vector3, to: Vector3, turned: Vector3): { CFrame }
	local start, stop = facing(from, to), facing(to, to + turned)
	local middle = Layout.On(Layout.CapTrunk.X, Layout.CapTrunk.Y).Position
	local out = (((from + to) * 0.5 - middle) * V(1, 0, 1)).Unit
	local frames = {}
	for step = 0, 8 do
		local t = step / 8
		local over = 4 * t * (1 - t)
		frames[step + 1] = CFrame.new(from:Lerp(to, t) + out * OUTWARDS * over + V(0, HIGHER * over, 0)) * start.Rotation:Lerp(stop.Rotation, Layout.Smooth(0.1, 0.9, t))
	end
	return frames
end

local function bounces(): { Types.Cue }
	local cues: { Types.Cue } = {}
	-- The camera is behind Tuft at the end: the last hop turns Tuft half round to it, and the head does the rest.
	local shown = V(-0.15, 0, -1)
	for index = 1, 3 do
		local from, to = caps[index], caps[index + 1]
		local at = (index - 1) * BOUNCE
		local stand = facing(from, to)
		-- The cap gives and throws Tuft up again.
		table.insert(cues, {
			At = at, Clip = "Bounce", Seconds = LEAVES, Speed = 1, Face = "Joy",
			Path = { stand, stand - V(0, Film.DIP, 0), stand + V(0, 0.01, 0) },
		})
		table.insert(cues, {
			At = at + LEAVES, Clip = "Bounce", Seconds = BOUNCE - LEAVES, Speed = 1, Face = "Joy",
			Path = hop(from, to, if index == 3 then shown else to - from),
		})
	end
	local last = facing(caps[4], caps[4] + shown)
	table.insert(cues, { At = 3 * BOUNCE, Clip = "Land", Seconds = Film.SETTLES, Path = { last, last - V(0, Film.DIP, 0), last }, Face = "Joy", LookAt = "Camera" })
	return cues
end

-- Along the rope bridge between two moments of shot 6.
local function rope(from: number, to: number): { CFrame }
	local run = Layout.RopeRun
	local frames = {}
	for step = 0, 10 do
		local t = run.From + (run.To - run.From) * (from + (to - from) * step / 10) / run.Seconds
		frames[step + 1] = CFrame.new(Layout.RopeAt(t) - Vector3.yAxis * run.Give)
	end
	return frames
end
local ropeStart = rope(0, 3)[1].Position
-- One round of the run there. Tuft runs three, a plank gives, two go with the arms out for the balance, and on: whole
-- rounds, so that the feet never change step.
local ROUND = Clips.All.Run.Length * Clips.All.Run.Speed * Layout.RopeRun.Seconds / ((Layout.RopeTo - Layout.RopeFrom).Magnitude * (Layout.RopeRun.To - Layout.RopeRun.From))
Film.GIVES = 3 * ROUND
local STEADY = 5 * ROUND
-- A cue goes on under the next one for as long as the two blend, or the feet stand still for that moment.
local UNDER = 0.16

local eye1 = on(0, 3).Position
local look3 = V(17.3, 0, 6.4)
-- Tuft's way in shot 1, and how fast the run has to go for it.
local bank = { on(-0.1, 3), on(-0.4, 0), on(0.3, -3.6), on(1.7, -7.4), on(2, -8.6) }
local bankPlaces = {}
for index, frame in bank do
	bankPlaces[index] = frame.Position
end
local bankPace = Spline.new(bankPlaces).Length / 4.5 / Clips.All.Run.Speed
Glance.Join(bankPace)

Film.Shots = {
	-- Along the bank behind Tuft, low, then up as the village opens.
	{
		Id = 1, Seconds = 4.5, Look = "VillageDusk", Follow = 1, Handheld = 1,
		Keys = {
			{ At = 0, Eye = eye1 + V(0.5, 1.35, 4), Aim = eye1 + V(-0.2, 0.95, -2), Fov = 50, Focus = 4 },
			{ At = 0.55, Eye = eye1 + V(-0.4, 1.2, 3.7), Aim = eye1 + V(0, 1, -2), Fov = 48, Focus = 3.8 },
			{ At = 1, Eye = eye1 + V(-0.8, 1.45, 3.5), Aim = eye1 + V(0.4, 1.1, -2), Fov = 50, Focus = 3.6 },
		},
		Cues = {
			{ At = 0, Clip = Glance.CLIP, Seconds = 4.5, Speed = bankPace, Face = "Joy", Path = bank },
		},
	},
	-- Low over the water, across Tuft's way: the leap onto the bridge from the side, and after Tuft to the far bank.
	{
		Id = 2, Seconds = 3, Look = "VillageDusk",
		Keys = {
			{ At = 0, Eye = V(-1, 0.95, -9.5), Aim = V(1.75, 1.3, -11.6), Fov = 50, Focus = 3.4 },
			{ At = 0.3, Eye = V(-0.95, 1.05, -9.7), Aim = V(0.8, 1.7, -13.2), Fov = 50, Focus = 4.2 },
			{ At = 0.62, Eye = V(-1.05, 1.35, -10), Aim = V(-0.7, 1.65, -14.1), Fov = 50, Focus = 4.3 },
			{ At = 1, Eye = V(-1.6, 1.6, -10.5), Aim = V(-3.1, 1.45, -14.5), Fov = 50, Focus = 4.6 },
		},
		Cues = {
			{ At = 0, Clip = "Jump", Seconds = 0.2, Speed = 1, Path = { on(2, -10.9), on(1.9, -11.2) } },
			{ At = 0.2, Clip = "Jump", Seconds = 0.65, Speed = 1, Path = arc(on(1.9, -11.2).Position, deck(0.7, -13.7).Position, 0.75) },
			-- Both feet stand here, so the way goes on with the run.
			{ At = 0.85, Clip = "Land", Seconds = 0.35, Path = { facing(deck(0.7, -13.7).Position, V(-0.5, 0, -16.2)) } },
			{ At = 1.2, Clip = "Run", Seconds = 1.8, EaseIn = 0.2, Path = { deck(0.7, -13.7), deck(0.2, -14.02), deck(-0.8, -14.25), deck(-2, -14.25), deck(-3, -14.3), on(-3.75, -14.8) } },
		},
	},
	-- The leap for the acorn, and the first sight of Tuft's face.
	{
		Id = 3, Seconds = 4.5, Look = "VillageLeap", Follow = 0.35, Wear = { "Backpack" },
		Keys = {
			{ At = 0, Eye = nearTop + V(1.5, 1.35, 4.4), Aim = nearTop + V(-0.4, 1.15, -1), Fov = 46, Focus = 4.6 },
			{ At = 0.32, Eye = nearTop + V(0.9, 0.9, 3.7), Aim = nearTop + V(-0.5, 1.7, -1.6), Fov = 46, Focus = 4.6 },
			{ At = 0.58, Eye = nearTop + V(0.5, 1.4, 1.7), Aim = nearTop + V(-0.75, 0.85, -2.4), Fov = 38, Focus = 3.7 },
			{ At = 1, Eye = nearTop + V(0.2, 1.4, 0.7), Aim = nearTop + V(-0.78, 0.88, -2.6), Fov = 33, Focus = 3 },
		},
		Cues = {
			{ At = 0, Clip = "Idle", Seconds = 0.45, Path = { CFrame.lookAlong(nearTop, (farTop - nearTop) * V(1, 0, 1)) }, Face = "Surprise", LookAt = Film.Acorn },
			{ At = 0.45, Clip = "Run", Seconds = 0.4, Path = { CFrame.new(nearTop), CFrame.new(nearTop + (farTop - nearTop) * V(0.12, 0, 0.12)) }, Face = "Focus", LookAt = Film.Acorn },
			{ At = Film.CATCHES, Clip = "CatchAcorn", Seconds = 0.14, Speed = 1, Path = { CFrame.new(nearTop + (farTop - nearTop) * V(0.12, 0, 0.12)), CFrame.new(nearTop + (farTop - nearTop) * V(0.16, 0, 0.16)) }, Face = "Focus" },
			{ At = LEAP_AT, Clip = "CatchAcorn", Seconds = LEAP_FOR, Speed = 1, Path = leaping(), Face = "Joy" },
			{
				At = 1.85, Clip = "CatchAcorn", Seconds = 0.6, Speed = 1, Face = "Joy", EaseIn = 0.15, EaseOut = 0.2,
				Path = {
					CFrame.new(farTop) * turned(LANDS_TURNED * Layout.Smooth(TURNS_AT, LEAP_AT + LEAP_FOR + 0.1, LEAP_AT + LEAP_FOR)),
					facing(farTop + V(-0.12, 0, -0.05), farTop + ASIDE),
					facing(farTop + V(-0.05, 0, 0.1), look3),
				},
			},
			-- Turned round, the acorn hugged to the chest, Tuft beams at us.
			{ At = Film.SHOWN, Clip = "CatchAcorn", Seconds = 4.5 - Film.SHOWN, Path = { facing(farTop + V(-0.05, 0, 0.1), look3) }, Face = "Joy", LookAt = "Camera" },
		},
	},
	-- Round the great trunk with Tuft, up from cap to cap.
	{
		Id = 4, Seconds = 3, Look = "VillageCaps", Follow = 0.7, Wear = { "Backpack" },
		Keys = {
			{ At = 0, Eye = caps[1] + V(-1, 1.75, 4), Aim = caps[1] + V(-0.1, 0.55, 0), Fov = 47, Focus = 4.2 },
			{ At = 0.5, Eye = caps[1] + V(-3.95, 1.75, 0.9), Aim = caps[1] + V(0.1, 0.6, -0.8), Fov = 46, Focus = 4.2 },
			{ At = 1, Eye = caps[1] + V(-3.5, 1.95, -3.4), Aim = caps[1] + V(0.7, 1.15, -1.3), Fov = 45, Focus = 4.2 },
		},
		Cues = bounces(),
	},
	-- High over the village, along the rope bridge to the nest in the tree.
	{
		Id = 6, Seconds = 3, Look = "VillageRope", Follow = 0.8, Wear = { "Backpack" },
		Keys = {
			{ At = 0, Eye = ropeStart + V(0.85, 1.85, 4), Aim = ropeStart + V(-0.05, 0.55, -1.6), Fov = 54, Focus = 4.2 },
			{ At = 1, Eye = ropeStart + V(0.35, 1.6, 3.7), Aim = ropeStart + V(-0.1, 0.75, -1.8), Fov = 50, Focus = 4 },
		},
		Cues = {
			{ At = 0, Clip = "Run", Seconds = Film.GIVES + UNDER, Path = rope(0, Film.GIVES + UNDER) },
			{ At = Film.GIVES, Clip = "ArmsOut", Seconds = STEADY + UNDER - Film.GIVES, Path = rope(Film.GIVES, STEADY + UNDER), Face = "Surprise" },
			{ At = STEADY, Clip = "Run", Seconds = 3 - STEADY, Path = rope(STEADY, 3) },
		},
	},
} :: { Types.Shot }

-- Tuft's feet in shot 3, for the acorn in Tuft's hands.
local score: any = nil
function Film.Feet(seconds: number): CFrame
	if score == nil then
		score = Actor.Read(Film.Shots[3], CFrame.identity)
	end
	return Actor.Feet(score, seconds) :: CFrame
end

return Film
