--!strict
-- The three views. Each is worked out in the drawn frame from where the car is drawn, so nothing lags behind it.

local Path = require(script.Parent.Parent.RallyTrack.Path)
local Posts = require(script.Parent.Posts)
local Types = require(script.Parent.Parent.RallyShared.Types)
local Sprung = require(script.Parent.Sprung)
local Vehicle = require(script.Parent.Vehicle)

local Cameras = {}
Cameras.__index = Cameras

Cameras.Views = { "Cockpit", "Chase", "Bonnet" }

-- The driver's own eyes, a hand's breadth ahead of where they are in his helmet, so that the whole rim is in the picture.
-- He looks over the wheel, a little to the middle of the car, where the road goes on.
local COCKPIT = CFrame.new(-0.385, 1.14, 0.135) * CFrame.Angles(0, math.rad(-1.7), 0) * CFrame.Angles(math.rad(-10.4), 0, 0)
-- In front of the windscreen's foot and of the outlets in the bonnet, which would lie across the picture's lower edge.
local BONNET = CFrame.lookAt(Vector3.new(0, 1.06, -1.2), Vector3.new(0, 0.87, -6.4))
-- Until the first `Step` it looks up from far above the clouds and sees next to nothing, so the card does not draw the
-- world that grows behind the loading picture. From below, the world would stand between it and the sun and be drawn
-- into the shadow maps.
local NOWHERE = CFrame.new(0, 6000, 0) * CFrame.Angles(math.rad(90), 0, 0)
local NOWHERE_FAR = 10
-- Metres: as far as anything stands.
Cameras.Far = 2500
-- Degrees, one for each view and still while it is shown: the client takes a new lens for a cut, and the upscaler then
-- forgets the pictures it builds a sharp one from. Speed is shown by where the camera stands instead.
local LENS: { [string]: number } = { Cockpit = 64, Chase = 50, Bonnet = 62 }
-- Metres. The depth of what lies far from the world's middle is the finer the further out the picture begins: letters a few
-- millimetres over the paint are torn at 0.1 and whole at 0.3. The driver's own arms come close to his eyes; the
-- nearest of the car is 0.26 m from the bonnet's, on the widest screens.
local NEAR: { [string]: number } = { Cockpit = 0.1, Chase = 0.4, Bonnet = 0.2 }

-- The chase camera hangs behind and well above the car and looks forward over its roof: metres over the road and behind the
-- car's middle, and radians down. So the horizon is at 37 of 100 of the picture's height and the tyres stand at 78.
local OVER, BEHIND, LOOKS_DOWN = 2.75, 8.3, math.rad(7)
local STRETCH = 0.4 -- metres further back at 55 metres a second
-- It swings after the way the car goes, calmly and without running past, so in a slide the car shows its side. In a bend it
-- is late by `2 * ARM_CALM / ARM` seconds of the turning. The nose counts for the rest of `TRAVEL`.
local ARM, ARM_CALM, TRAVEL = 4.4, 0.95, 0.85
-- Metres for each metre a second squared: what pushes the car moves it a little out of its place in the picture.
local TRAIL, TRAIL_MOST = 0.03, 0.28
local PULL, PULL_MOST = 0.035, 0.3
local PUSH_SWING, PUSH_CALM = 2.8, 0.8
-- Radians that it wanders by at speed, less than once a second, and that it shakes by. The road shakes it: by the metre
-- and not by the second, and more where the tar is worn.
local WANDER, SHAKE = 0.004, 0.0009
local METRE = 1.15
-- A blow kicks the picture down and to the side that was hit: radians a second for each metre a second lost. It swings
-- back a few times a second.
local KICK, KICK_ROLL, KICK_SWING, KICK_CALM = 0.3, 0.2, 2 * math.pi * 4.5, 0.32
local BOLTED, HUNG, SEATED = 1.8, 0.6, 0.8 -- times as much for a camera on the bonnet, behind the car and in a head
local NECK = 0.55 -- a neck takes the rest of what shakes the seat
-- And the chase camera, which nothing holds back, runs on by itself for a moment: metres a second for each one lost.
local RUN_ON = 0.2
-- It does not go up and down with the car at once, so a bump lifts the car in the picture.
local HEAVE_SWING, HEAVE_CALM, HEAVE_MOST = 5, 0.8, 0.08
-- Beside a board at the road the eye keeps this far from its edge, and starts so many seconds before.
local BOARD_ROOM, BOARD_AHEAD = 0.45, 1.1
-- In front of a trunk or a stone the arm is short, but as high as ever, and it looks down more to keep the car in sight: this
-- far from it, in at once and out again slowly.
local TRUNK_ROOM, SHORTEN, LENGTHEN = 0.55, 14, 1.8
local SHORT_DOWN = math.rad(26)

export type Cameras = typeof(setmetatable(
	{} :: {
		Camera: Camera,
		Heading: Vector3, -- the way the chase arm points, level
		Turning: number, -- radians a second it turns with, right is positive
		Trail: number, -- metres right of the car that the arm hangs on
		TrailSpeed: number,
		Pull: number, -- metres the arm is longer by
		PullSpeed: number,
		Jolt: number, -- 1 just after a blow, then fading
		Kick: Vector3, -- how a blow has turned the picture, in radians
		KickSpeed: Vector3,
		Clock: number,
		Heave: number, -- metres that the arm hangs over its place on the car
		HeaveSpeed: number,
		High: number, -- the car's height and climb in the last picture
		Climb: number,
		Dodge: number, -- metres the eye stands aside for a board, right is positive
		DodgeSpeed: number,
		Boards: { Posts.Post }, -- as they stand now
		Car: Vehicle.Vehicle, -- knows the trunks
		Free: number, -- the share of the arm that has no trunk in it
		Distance: number,
		Sway: Vector3,
		SwaySpeed: Vector3,
		Buzz: number,
		Resets: number,
		View: string,
	},
	Cameras
))

function Cameras.new(boards: { Posts.Post }, car: Vehicle.Vehicle): Cameras
	local camera = Instance.new("Camera")
	camera.Name = "RallyCamera"
	camera.CFrame = NOWHERE
	camera.FarPlaneZ = NOWHERE_FAR
	camera.CameraSubject = nil
	camera.Parent = workspace
	workspace.CurrentCamera = camera
	camera.CameraType = Enum.CameraType.Scriptable
	return setmetatable({
		Camera = camera,
		Heading = Vector3.new(0, 0, -1),
		Turning = 0,
		Trail = 0,
		TrailSpeed = 0,
		Pull = 0,
		PullSpeed = 0,
		Jolt = 0,
		Kick = Vector3.zero,
		KickSpeed = Vector3.zero,
		Clock = 0,
		Heave = 0,
		HeaveSpeed = 0,
		High = 0,
		Climb = 0,
		Dodge = 0,
		DodgeSpeed = 0,
		Boards = boards,
		Car = car,
		Free = 1,
		Distance = BEHIND,
		Sway = Vector3.zero,
		SwaySpeed = Vector3.zero,
		Buzz = 0,
		Resets = -1,
		View = "",
	}, Cameras)
end

-- A mount that is almost stiff: it gives a little to what the car feels and swings back once. X is to the right, Y up,
-- Z back, all in metres a second squared.
local function Give(self: Cameras, felt: Vector3, seconds: number)
	local steps = math.clamp(math.ceil(seconds * 240), 1, 12)
	local step = seconds / steps
	for _ = 1, steps do
		self.SwaySpeed += (-felt - self.Sway * 420 - self.SwaySpeed * 26) * step
		self.Sway += self.SwaySpeed * step
	end
end

-- What a blow has left in the picture.
local function Swing(self: Cameras, seconds: number)
	local steps = math.clamp(math.ceil(seconds * 240), 1, 24)
	local step = seconds / steps
	for _ = 1, steps do
		self.KickSpeed -= (self.Kick * KICK_SWING * KICK_SWING + self.KickSpeed * 2 * KICK_CALM * KICK_SWING) * step
		self.Kick += self.KickSpeed * step
	end
end

-- Moves a number to its goal as a weight on a spring: `swing` in radians a second, `calm` 1 where it does not run past.
local function Spring(at: number, speed: number, goal: number, swing: number, calm: number, seconds: number): (number, number)
	local steps = math.clamp(math.ceil(seconds * 240), 1, 24)
	local step = seconds / steps
	for _ = 1, steps do
		speed += ((goal - at) * swing * swing - speed * 2 * calm * swing) * step
		at += speed * step
	end
	return at, speed
end

-- How rough the ground under the wheels is at this speed, 0 to 1.
local function Rough(state: Types.CarState): number
	local rough = 0
	for _, wheel in state.Wheels do
		if wheel.Grounded then
			rough += if wheel.Surface == "Asphalt" then 0.25 elseif wheel.Surface == "Gravel" then 0.7 else 1
		end
	end
	return rough / 4 * math.clamp(math.abs(state.Speed) / 45, 0, 1)
end

local function RightOf(way: Vector3): Vector3
	return Vector3.new(-way.Z, 0, way.X)
end

-- How far aside the eye must stand for the boards it is about to pass. The car's own track is clear of them, so the eye
-- only ever moves towards it.
local function Aside(self: Cameras, car: Vector3, travel: Vector3, speed: number, eye: Vector3): number
	local right = RightOf(travel)
	local out = (eye - car):Dot(right)
	local side = math.sign(out)
	local most = math.abs(out)
	for _, board in self.Boards do
		if board.Down then
			continue
		end
		local from = board.At - car
		local along = from:Dot(travel)
		if along < speed * BOARD_AHEAD and along > -self.Distance - 1 then
			local across = from:Dot(right) * side
			if across > 0 then
				most = math.min(most, math.max(across - board.Half - BOARD_ROOM, 0))
			end
		end
	end
	return (most - math.abs(out)) * side
end

local function Chase(self: Cameras, frame: CFrame, state: Types.CarState, felt: Vector3, seconds: number, fresh: boolean): CFrame
	local ahead = frame.LookVector * Vector3.new(1, 0, 1)
	ahead = if ahead.Magnitude > 0.1 then ahead.Unit else self.Heading
	-- Nearer to where the car goes than to where its nose points, so a slide shows its side and its front wheel.
	local way, travel = ahead, ahead
	local flat = state.Velocity * Vector3.new(1, 0, 1)
	if state.Speed > 3 and flat.Magnitude > 3 then
		travel = flat.Unit
		way = (ahead + (travel - ahead) * TRAVEL * math.clamp((flat.Magnitude - 3) / 6, 0, 1)).Unit
	end
	local fast = math.clamp(flat.Magnitude / 55, 0, 1)
	local reach = BEHIND + STRETCH * fast
	local pushed = frame:VectorToWorldSpace(felt)
	local climb = if fresh or seconds <= 0 then 0 else (frame.Position.Y - self.High) / seconds
	if fresh then
		self.Heave, self.HeaveSpeed = 0, 0
	else
		self.Heave, self.HeaveSpeed = Spring(self.Heave, self.HeaveSpeed - (climb - self.Climb), 0, HEAVE_SWING, HEAVE_CALM, seconds)
		self.Heave = math.clamp(self.Heave, -HEAVE_MOST, HEAVE_MOST)
	end
	self.High, self.Climb = frame.Position.Y, climb
	if fresh then
		self.Heading, self.Distance, self.Turning = way, reach, 0
		self.Trail, self.TrailSpeed, self.Dodge, self.DodgeSpeed = 0, 0, 0, 0
		self.Pull, self.PullSpeed, self.Free = 0, 0, 1
	else
		local behind = math.atan2(RightOf(self.Heading):Dot(way), self.Heading:Dot(way))
		local turned
		turned, self.Turning = Spring(0, self.Turning, behind, ARM, ARM_CALM, seconds)
		self.Heading = (self.Heading * math.cos(turned) + RightOf(self.Heading) * math.sin(turned)).Unit
		self.Distance += (reach - self.Distance) * (1 - math.exp(-seconds * 4))
		local trail = math.clamp(-pushed:Dot(RightOf(self.Heading)) * TRAIL, -TRAIL_MOST, TRAIL_MOST)
		local pull = math.clamp(pushed:Dot(self.Heading) * PULL, -PULL_MOST, PULL_MOST)
		self.Pull, self.PullSpeed = Spring(self.Pull, self.PullSpeed, pull, PUSH_SWING, PUSH_CALM, seconds)
		self.Trail, self.TrailSpeed = Spring(self.Trail, self.TrailSpeed, trail, PUSH_SWING, PUSH_CALM, seconds)
	end
	local target = frame.Position + Vector3.new(0, OVER + self.Heave, 0)
	local hung = target + RightOf(self.Heading) * self.Trail
	local eye = hung - self.Heading * (self.Distance + self.Pull)
	local aside = Aside(self, target, travel, flat.Magnitude, eye)
	if not fresh then
		self.Dodge, self.DodgeSpeed = Spring(self.Dodge, self.DodgeSpeed, aside, 6, 1, seconds)
	end
	eye += RightOf(travel) * self.Dodge
	local free = self.Car:Free(target, eye, TRUNK_ROOM)
	self.Free += (free - self.Free) * (1 - math.exp(-seconds * (if free < self.Free then SHORTEN else LENGTHEN)))
	eye = target:Lerp(eye, self.Free)
	local pace = math.clamp(flat.Magnitude / 25, 0, 1)
	local shake = Vector3.new(math.noise(self.Buzz, 1.5, 0), math.noise(self.Buzz, 11.5, 0), math.noise(self.Buzz, 21.5, 0))
		* (pace * (Sprung.Worn(frame.Position) + 3 * Rough(state)) + 7 * self.Jolt)
	local wander = Vector3.new(math.noise(self.Clock * 0.9, 41.5, 0) * 0.6, math.noise(self.Clock * 0.7, 51.5, 0), 0) * (WANDER * pace)
	-- Not into a bank behind the car.
	local least = Path.Height(eye.X, eye.Z) + 1
	eye = Vector3.new(eye.X, math.max(eye.Y, least) + shake.Y * 0.004, eye.Z)
	local down = LOOKS_DOWN + SHORT_DOWN * (1 - self.Free)
	-- The dodge moves the eye alone: it goes on looking where the car goes.
	local look = CFrame.lookAt(Vector3.zero, self.Heading * math.cos(down) - Vector3.new(0, math.sin(down), 0))
	return look * CFrame.Angles(wander.X + shake.X * SHAKE, wander.Y + shake.Y * SHAKE, shake.Z * SHAKE * 1.5) + eye
end

-- `frame` is where the car is drawn, `felt` its acceleration in its own axes.
function Cameras.Step(self: Cameras, frame: CFrame, state: Types.CarState, felt: Vector3, seconds: number)
	local fresh = self.Resets ~= state.Resets or self.View ~= state.View
	if self.View ~= state.View then
		self.Camera.FieldOfView, self.Camera.NearPlaneZ = LENS[state.View], NEAR[state.View]
	end
	self.Resets, self.View = state.Resets, state.View
	if fresh then
		self.Sway, self.SwaySpeed, self.Jolt = Vector3.zero, Vector3.zero, 0
		self.Kick, self.KickSpeed = Vector3.zero, Vector3.zero
	end
	Give(self, Vector3.new(math.clamp(felt.X, -14, 14), math.clamp(felt.Y, -25, 25) * 0.7, math.clamp(felt.Z, -14, 14)), seconds)

	local camera = self.Camera
	self.Buzz += seconds * (6 + METRE * math.abs(state.Speed))
	self.Clock += seconds
	self.Jolt *= math.exp(-seconds * 7)
	Swing(self, seconds)
	local kicked = self.Kick * (if state.View == "Chase" then HUNG elseif state.View == "Cockpit" then SEATED else BOLTED)
	local kick = CFrame.Angles(kicked.X, 0, kicked.Z)
	if state.View == "Chase" then
		camera.CFrame = Chase(self, frame, state, felt, seconds, fresh) * kick
		return
	end
	-- The engine and the road shake the mount, some fifteen times a second: one to three lines of a picture of 720, and
	-- never slow enough to make one sick. The slow part comes with the body on its springs.
	local road = 0.0026 * math.clamp(math.abs(state.Speed) / 45, 0, 1) * Sprung.Worn(frame.Position) + 0.0022 * Rough(state)
	local tremble = 0.0004 * (state.Rpm / math.max(state.MaxRpm, 1)) + road + 0.008 * self.Jolt
	local sway = self.Sway
	if state.View == "Cockpit" then
		tremble, sway = tremble * NECK, sway * NECK
	end
	local turn = CFrame.Angles(
		math.noise(self.Buzz, 1.5, 0) * tremble * 1.6 + sway.Z * 0.22 + sway.Y * 0.35,
		math.noise(self.Buzz, 11.5, 0) * tremble * 1.2 - sway.X * 0.12,
		math.noise(self.Buzz, 21.5, 0) * tremble * 1.4 - sway.X * 0.3
	)
	local shift = sway * 0.45 + Vector3.new(0, math.noise(self.Buzz, 31.5, 0) * tremble * 0.8, 0)
	local mount = if state.View == "Bonnet" then BONNET else COCKPIT
	camera.CFrame = frame * (mount + shift) * turn * kick
end

-- The car ran something down and loses so many metres a second: the picture is kicked and shakes for a third of a second.
function Cameras.Knock(self: Cameras, lost: number, side: number)
	self.Jolt = math.max(self.Jolt, math.min(lost / 2, 1))
	local hard = math.min(lost, 2.5)
	self.KickSpeed += Vector3.new(-KICK, 0, -KICK_ROLL * side) * hard
	self.PullSpeed -= RUN_ON * hard
end

-- How far it sees, in metres. Each change is a cut for the upscaler, so this is for the loading picture only.
function Cameras.Reach(self: Cameras, metres: number)
	self.Camera.FarPlaneZ = metres
end

return Cameras
