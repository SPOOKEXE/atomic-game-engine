--!strict
-- The car and all that hangs from it. `Driving` owns the physics, the box, the views and the order of steps:
--
--   each tick    keys or the demo's driver -> the car -> State -> every part's `Step(State, seconds)`
--   each frame   where the engine draws the car -> the camera -> every part's `Draw(State, seconds)`, if it has one
--
-- A part placed in `Step` is blended by the engine between two ticks, as the car itself is, and the camera reads that
-- same blend. So whatever sits in the car stands still in the picture at any frame rate. A part that places something
-- in `Draw` instead would lag behind it. (A module named Drive can not be reached with a dot: instances have a method
-- of that name.)

local RunService = game:GetService("RunService")

local Cameras = require(script.Parent.Cameras)
local Controls = require(script.Parent.Controls)
local Gearbox = require(script.Parent.Gearbox)
local Path = require(script.Parent.Parent.RallyTrack.Path)
local Pilot = require(script.Parent.Pilot)
local Posts = require(script.Parent.Posts)
local Sprung = require(script.Parent.Sprung)
local Terrain = require(script.Parent.Terrain)
local Types = require(script.Parent.Parent.RallyShared.Types)
local Vehicle = require(script.Parent.Vehicle)

local Driving = {}
Driving.__index = Driving

export type Piece = {
	Step: (self: any, state: Types.CarState, seconds: number) -> (),
	Draw: ((self: any, state: Types.CarState, seconds: number) -> ())?,
}

export type Options = {
	Mode: string?, -- "player", "parked", "auto" or "drift"
	At: number?, -- metres along the road, the start line without it
	View: string?,
	Log: boolean?, -- a line of numbers twice a second
}

local COVERED_FRAMES = 4 -- drawn before a new view or place is shown; the upscaler's first are raw blocks
local TOUR_FRAMES = 48 -- the upscaler needs some thirty frames of one view to draw it sharp
local STUCK = 4 -- seconds on its roof or caught before the car is set back on the road
local EXTRA_LOCK, MOST_LOCK = math.rad(10), math.rad(37)
local MENDS = 8 -- broken things put up again in a tick, the nearest first, most of them behind the black picture
local FARTHEST = 60 -- metres from the road's middle; past the first rows of the wood the trunks stop nothing

type Lying = { Thing: Vehicle.Thing, At: Vector3 }

-- What a state says broke in all the ticks in which nothing did.
local NOTHING = table.freeze({} :: { { Sound: string, Size: number, At: Vector3 } })

export type Driving = typeof(setmetatable(
	{} :: {
		State: Types.CarState,
		Car: Vehicle.Vehicle,
		Sprung: Sprung.Sprung,
		Posts: Posts.Posts,
		Lying: { Lying }, -- what the car broke, until it is put back
		Mending: { Lying }, -- and what is to be put up again, the next one last
		Cameras: Cameras.Cameras,
		Controls: Controls.Controls,
		Pilot: Pilot.Pilot?,
		Parts: { { Name: string, Piece: Piece, Failed: boolean } },
		World: Instance, -- all of the demo stands in it, and its attribute "Faults" counts what is missing or failed
		Rig: Part, -- never seen: the engine says through it where it draws the car
		Cover: ScreenGui?,
		Covered: number, -- ticks the black picture still stays, and frames
		Unseen: number,
		At: number,
		Trouble: number,
		Log: boolean,
		Logged: number,
		Tour: boolean, -- every view in turn
		Shown: number, -- frames drawn in this view of the tour
	},
	Driving
))

local function NewState(view: string): Types.CarState
	local wheels: { Types.Wheel } = {}
	for index = 1, 4 do
		wheels[index] = {
			Frame = CFrame.identity,
			Spin = 0,
			SpinSpeed = 0,
			Compression = 0,
			Slip = 0,
			Grounded = true,
			Contact = Vector3.zero,
			Surface = "Asphalt",
		}
	end
	return {
		Frame = CFrame.identity,
		Velocity = Vector3.zero,
		Speed = 0,
		Rpm = 0,
		MaxRpm = Gearbox.MaxRpm,
		Gear = 1,
		SinceShift = 10,
		Throttle = 0,
		Brake = 0,
		Handbrake = false,
		Pad = false,
		Steer = 0,
		Drift = 0,
		Along = 0,
		Aside = 0,
		Wheels = wheels,
		View = view,
		Seconds = 0,
		Struck = 0,
		Broke = NOTHING,
		Resets = 0,
	}
end

-- `hang` is where the drawn body is in the car's own frame.
local function Fill(self: Driving, hang: CFrame)
	local state, car = self.State, self.Car
	local frame = car:Frame()
	state.Frame = frame * hang
	state.Velocity = car.Velocity
	state.Speed = car.Speed
	state.Rpm = car.Box:Rpm()
	state.Gear = car.Box.Gear
	state.SinceShift = car.Box.SinceShift
	state.Throttle, state.Brake, state.Handbrake = car.Throttle, car.Brake, car.Handbrake
	state.Steer = car.Steer / Vehicle.FullLock
	state.Drift = car.Drift
	state.Along, state.Aside = Path.Nearest(frame.Position.X, frame.Position.Z)
	-- In a slide the tyres need less lock than the eye expects: the drawn wheels turn on, to where the car goes. It comes in
	-- as the hands go over to that side.
	local over = if state.Drift < 0 then -1 else 1
	local lock, slid = car.Steer * over, state.Drift * over
	local against = over * math.clamp(math.min(slid, MOST_LOCK) - lock, 0, EXTRA_LOCK) * math.clamp(lock / math.rad(8), 0, 1) * math.clamp(slid * 4 - 0.4, 0, 1)
	for index, wheel in car.Wheels do
		local shown = state.Wheels[index]
		shown.Frame = car:Hub(wheel) * CFrame.new(0, self.Sprung.Rise[index], 0)
		if index <= 2 then
			shown.Frame *= CFrame.Angles(0, -against, 0)
		end
		shown.Spin = wheel.Turned
		shown.SpinSpeed = wheel.Turning
		shown.Compression = wheel.Compression
		shown.Slip = wheel.Slip
		shown.Grounded = wheel.Grounded
		shown.Contact = wheel.Contact
		shown.Surface = wheel.Surface
	end
	self.Rig.CFrame = state.Frame
end

function Driving.new(parent: Instance, options: Options?): Driving
	local chosen: Options = options or {}
	local rig = Instance.new("Part")
	rig.Name = "Car"
	rig.Anchored = true
	rig.CanCollide = false
	rig.CanQuery = false
	rig.CanTouch = false
	rig.Transparency = 1
	rig.Size = Vector3.new(1, 1, 1)
	rig.Parent = parent

	local mode = chosen.Mode or "player"
	local at = if chosen.At ~= nil and chosen.At >= 0 then chosen.At else Path.StartAlong
	local posts, car = Posts.new(), Vehicle.new(Terrain)
	local self: Driving
	self = setmetatable({
		State = NewState(if chosen.View == nil or chosen.View == "Tour" then "Cockpit" else chosen.View),
		Tour = chosen.View == "Tour",
		Shown = 0,
		Car = car,
		Sprung = Sprung.new(),
		Posts = posts,
		Lying = {},
		Mending = {},
		Cameras = Cameras.new(posts.Boards, car),
		Controls = Controls.new(function()
			self:Reset()
		end, function()
			self:NextView()
		end),
		Pilot = if mode == "player" then nil else Pilot.new(mode),
		Parts = {},
		World = parent,
		Rig = rig,
		Cover = nil :: ScreenGui?,
		Covered = 0,
		Unseen = 0,
		At = at,
		Trouble = 0,
		Log = chosen.Log or false,
		Logged = 0,
	}, Driving)
	self.Car:Place(Path.Frame(at, Path.LaneWidth / 2))
	Fill(self, CFrame.identity)
	return self
end

-- Says what is missing or failed, and counts it where a test can see it.
function Driving.Fault(self: Driving, what: string)
	local world = self.World
	world:SetAttribute("Faults", (world:GetAttribute("Faults") :: number? or 0) + 1)
	warn(`Rally: {what}`)
end

-- Hangs a part on the car. Parts step in the order they are added.
function Driving.Add(self: Driving, name: string, piece: Piece)
	table.insert(self.Parts, { Name = name, Piece = piece, Failed = false })
end

-- Black until so many ticks and the upscaler's first frames are over. `Draw` takes it away.
local function Hide(self: Driving, ticks: number)
	self.Covered = math.max(self.Covered, ticks)
	self.Unseen = COVERED_FRAMES
	if self.Cover ~= nil then
		self.Cover.Enabled = true
	end
end

-- Calls what another library gave a thing. One that fails is named, and the drive goes on.
local function Tell(self: Driving, what: string, call: (...any) -> (), ...: any)
	local fine, why = pcall(call, ...)
	if not fine then
		self:Fault(`{what} failed: {why}`)
	end
end

-- Tells the things that the car broke in this tick, and lets the car feel it.
local function Break(self: Driving)
	local broke = self.Car.Broke
	self.State.Broke = NOTHING
	if #broke == 0 then
		return
	end
	local told = {}
	local lost, side = 0, 0
	for _, broken in broke do
		local thing, hit = broken.Thing, broken.Hit
		table.insert(told, { Sound = thing.Sound, Size = thing.Size, At = hit.At })
		table.insert(self.Lying, { Thing = thing, At = hit.At })
		if broken.Lost >= lost then
			side = broken.Side
		end
		lost += broken.Lost
		Tell(self, `a {thing.Sound} that breaks`, thing.Break, hit)
	end
	self.State.Broke = told
	self.Sprung:Knock(lost, side)
	self.Cameras:Knock(lost, side)
end

-- Puts up some of what lay when the car was put back.
local function Mend(self: Driving)
	for _ = 1, MENDS do
		local lying = table.remove(self.Mending)
		if lying == nil then
			return
		end
		lying.Thing.Down = false
		Tell(self, `a {lying.Thing.Sound} that is mended`, lying.Thing.Mend)
	end
end

-- Puts the car on the road at a place, at rest. The engine blends a jump over one tick, so a black picture hides it.
local function PutAt(self: Driving, along: number)
	self.Car:Place(Path.Frame(along, Path.LaneWidth / 2))
	self.Sprung:Rest()
	self.Posts:Rise()
	table.move(self.Lying, 1, #self.Lying, #self.Mending + 1, self.Mending)
	table.clear(self.Lying)
	local here = self.Car.Position
	table.sort(self.Mending, function(one: Lying, other: Lying)
		return (one.At - here).Magnitude > (other.At - here).Magnitude
	end)
	self.State.Struck, self.State.Broke = 0, NOTHING
	self.State.Resets += 1
	self.Trouble = 0
	Hide(self, 2)
	Fill(self, CFrame.identity)
end

-- Back to the start, at rest and in first gear, at once.
function Driving.Reset(self: Driving)
	PutAt(self, self.At)
end

function Driving.NextView(self: Driving)
	local views = Cameras.Views
	self.State.View = views[(table.find(views, self.State.View) or 0) % #views + 1]
	-- One tick at least: the dial comes and goes with a tick.
	Hide(self, 1)
end

local function Run(self: Driving, entry: { Name: string, Piece: Piece, Failed: boolean }, method: string, seconds: number)
	local call = (entry.Piece :: any)[method]
	if entry.Failed or call == nil then
		return
	end
	-- One part that fails is left out and says why; the drive goes on.
	debug.profilebegin(`Rally.{entry.Name}.{method}`)
	local fine, why = pcall(call, entry.Piece, self.State, seconds)
	debug.profileend()
	if not fine then
		entry.Failed = true
		self:Fault(`{entry.Name}:{method} failed and is left out: {why}`)
	end
end

-- Whether the car can not get on by itself: over on its side, or pushing and not moving.
local function Watch(self: Driving, seconds: number)
	local car, state = self.Car, self.State
	local over = car.Turn.UpVector.Y < 0.35
	local caught = car.Throttle > 0.5 and car.Velocity.Magnitude < 0.7 and state.Seconds > 2 and not car.Handbrake
	if over or caught then
		self.Trouble += seconds
	else
		self.Trouble = math.max(0, self.Trouble - 2 * seconds)
	end
	if self.Trouble > STUCK or math.abs(state.Aside) > FARTHEST then
		PutAt(self, state.Along)
	end
end

-- One tick: the player's hands, the car, then every part of it.
function Driving.Step(self: Driving, seconds: number)
	local state = self.State
	local pilot = self.Pilot
	debug.profilebegin("Rally.Car")
	local pad = if pilot ~= nil then pilot:Step(state, self.Car:Frame(), seconds) else nil
	local car = self.Car
	local motion = { Speed = car.Speed, Drift = car.Drift, Yaw = -car.Turn:VectorToObjectSpace(car.Spin).Y }
	car:Step(self.Controls:Step(seconds, motion, pad), seconds)
	state.Seconds += seconds
	Break(self)
	Mend(self)
	local lost, side = self.Posts:Step(car, self.Sprung.Stand, seconds)
	state.Struck = lost
	if lost > 0 then
		self.Sprung:Knock(lost, side)
		self.Cameras:Knock(lost, side)
	end
	-- What the rear tyres rub: over the road in a slide, and on the spot when they spin at a start.
	local slide, rubs = 0, car.Velocity.Magnitude
	for index = 3, 4 do
		local wheel = car.Wheels[index]
		if wheel.Grounded then
			slide += wheel.Slip / 2
			rubs = math.max(rubs, math.abs(wheel.Turning * Vehicle.WheelRadius - car.Speed))
		end
	end
	for _, broken in car.Broke do
		lost += broken.Lost
	end
	self.Controls:Feel(slide * math.clamp(rubs / 10, 0, 1), lost, seconds)
	state.Pad = self.Controls.OnPad
	Watch(self, seconds)
	Fill(self, self.Sprung:Step(car, state.Along, state.Aside, seconds))
	self.Covered = math.max(self.Covered - 1, 0)
	debug.profileend()
	for _, entry in self.Parts do
		Run(self, entry, "Step", seconds)
	end
	if self.Log and state.Seconds - self.Logged >= 0.5 then
		self.Logged = state.Seconds
		local felt = self:Felt() / 9.81
		print(
			string.format(
				"RALLY t %.1f along %.0f aside %.1f km/h %.0f gear %d rpm %.0f drift %.0f steer %.2f g %.2f %.2f resets %d",
				state.Seconds,
				state.Along,
				state.Aside,
				state.Speed * 3.6,
				state.Gear,
				state.Rpm,
				math.deg(state.Drift),
				state.Steer,
				felt.X,
				-felt.Z,
				state.Resets
			)
		)
	end
end

-- What a body in the car feels, in the car's axes, gravity left out.
function Driving.Felt(self: Driving): Vector3
	return self.Car.Turn:VectorToObjectSpace(self.Car.Acceleration)
end

-- One frame: the camera, from where the car is drawn, and the parts that draw something of their own.
function Driving.Draw(self: Driving, seconds: number)
	if self.Unseen > 0 then
		self.Unseen -= 1
	elseif self.Covered == 0 and self.Cover ~= nil and self.Cover.Enabled then
		self.Cover.Enabled = false
	end
	if self.Tour then
		self.Shown += 1
		if self.Shown > TOUR_FRAMES then
			self.Shown = 0
			self:NextView()
		end
	end
	local stick, mouse = self.Controls:Look()
	self.Cameras:Look(stick, mouse)
	self.Cameras:Step(self.Rig:GetRenderCFrame(), self.State, self:Felt(), seconds)
	for _, entry in self.Parts do
		Run(self, entry, "Draw", seconds)
	end
end

-- Shows it where it stands, at rest and only so many metres of it: `Draw` on every frame from now on.
function Driving.Look(self: Driving, metres: number)
	self.Cameras:Reach(metres)
	-- What hangs from the car has no place before its first step.
	self:Step(1 / 60)
	RunService.RenderStepped:Connect(function(seconds: number)
		self:Draw(seconds)
	end)
end

-- Lets it drive: `Step` on every tick from now on. Call `Look` before it.
function Driving.Run(self: Driving)
	RunService.Heartbeat:Connect(function(seconds: number)
		self:Step(seconds)
	end)
end

return Driving
