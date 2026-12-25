--!strict
-- How far the drawn body hangs over its wheels. The tyres need stiff springs to answer a key well, so the car that is
-- driven leans by one degree at most and looks like a box on the road. What is drawn is heavy: it leans further out of a
-- bend, squats and dives, comes late when the ground under it tips and hangs more level than a bank, and its wheels sink
-- into soft ground. Nothing here goes back into the drive.

local Path = require(script.Parent.Parent.RallyTrack.Path)
local Puddle = require(script.Parent.Parent.RallyTrack.Puddle)
local Vehicle = require(script.Parent.Vehicle)

local Sprung = {}
Sprung.__index = Sprung

-- Radians, and metres, for each metre a second squared.
local ROLL, PITCH, DROP = math.rad(3.6) / 9.81, math.rad(1.7) / 9.81, 0.006
local MOST, MOST_UP = 20, 12 -- metres a second squared: a tree gives far more
-- A little more than one swing a second. It runs past its rest once, by a tenth, and what comes after can not be seen.
local STIFF, CALM = (2 * math.pi * 1.15) ^ 2, 2 * 0.6 * (2 * math.pi * 1.15)
-- The share of the ground's tipping that the body does not follow at once, and the share of a side slope that the springs
-- take up for good, past the bank that a road has.
local LATE = 0.7
local LEVEL, ROAD_BANK = 0.7, math.rad(3.5)
-- Metres that the ground is uneven by, and the share of it that goes straight into the body, past the springs.
local UNEVEN: { [string]: number } = { Asphalt = 0.012, Gravel = 0.03, Grass = 0.09 }
local STRAIGHT: { [string]: number } = { Asphalt = 0.4, Gravel = 0.15, Grass = 0.06 }
-- An old road also rises and sinks slowly, by this much, which sets the car swaying on its springs.
local SWELL, SWELL_LONG = 0.045, 1 / 13
local LONG, SHORT = 1 / 5.2, 1 / 1.9 -- one over the length of the bumps
-- Metres that a wheel sinks in when it carries a quarter of the car at a walk, and at speed it has less time to.
local SOFT: { [string]: number } = { Asphalt = 0, Gravel = 0.012, Grass = 0.065 }
local QUARTER = 3000 -- newtons
-- Water stands where the road has sunk: metres that a wheel falls into the deepest pool.
local HOLE = 0.045
-- Metres a second that a wheel's corner is thrown up with at a step in the ground: the lip between tar and gravel or grass.
local LIP = 0.18
local FAST = 28 -- metres a second at which all of this is in full
local ARCH = 0.06 -- metres between a tyre and its arch when the car stands
local ROLL_MOST, PITCH_MOST = math.rad(9), math.rad(6)

export type Sprung = typeof(setmetatable(
	{} :: {
		Hang: Vector3, -- pitch and roll in radians (X and Z), and metres up (Y)
		Speed: Vector3,
		Rise: { number }, -- metres that each drawn wheel is off its place: up on a bump, down in soft ground
		Uneven: { number }, -- under each wheel, eased so that an edge of the road is no step
		Pool: { number }, -- metres that the road is sunk under it
		Sunk: { number }, -- metres that it has pressed into soft ground
		Under: { string }, -- the ground of the last tick
		Stand: CFrame, -- where the drawn body is in the car's own frame
	},
	Sprung
))

function Sprung.new(): Sprung
	return setmetatable({
		Hang = Vector3.zero,
		Speed = Vector3.zero,
		Rise = { 0, 0, 0, 0 },
		Uneven = { 0, 0, 0, 0 },
		Pool = { 0, 0, 0, 0 },
		Sunk = { 0, 0, 0, 0 },
		Under = { "", "", "", "" },
		Stand = CFrame.identity,
	}, Sprung)
end

function Sprung.Rest(self: Sprung)
	local fresh = Sprung.new()
	self.Hang, self.Speed, self.Under = fresh.Hang, fresh.Speed, fresh.Under
	self.Rise, self.Uneven, self.Pool, self.Sunk = fresh.Rise, fresh.Uneven, fresh.Pool, fresh.Sunk
	self.Stand = fresh.Stand
end

local function Bump(at: Vector3): number
	return math.noise(at.X * LONG, at.Z * LONG, 3.7) + 0.6 * math.noise(at.X * SHORT, at.Z * SHORT, 8.2)
end

-- How worn the road is at a place, about 1: smooth stretches, and patches that shake what drives over them.
function Sprung.Worn(at: Vector3): number
	return math.clamp(0.9 + 2.2 * math.noise(at.X / 31, at.Z / 31, 5.1), 0.3, 2.2)
end

-- What a lift of one corner does to pitch, height and roll.
local function Corner(index: number, front: boolean, up: number): Vector3
	local share = up / 4
	return Vector3.new(
		(if front then share else -share) / (Vehicle.WheelBase / 2),
		share,
		(if index % 2 == 0 then share else -share) / (Vehicle.Track / 2)
	)
end

-- The nose dips, most on the side that was hit, when the car runs something down and loses so many metres a second.
function Sprung.Knock(self: Sprung, lost: number, side: number)
	self.Speed += Vector3.new(-0.08, -0.12, -0.18 * side) * math.min(lost, 2.5)
end

-- One tick. `along` and `aside` are where the car is on the road. Gives where the drawn body is in the car's own frame.
function Sprung.Step(self: Sprung, car: Vehicle.Vehicle, along: number, aside: number, seconds: number): CFrame
	local felt = car.Turn:VectorToObjectSpace(car.Acceleration)
	local pace = math.clamp(car.Velocity.Magnitude / FAST, 0, 1)
	local ease = 1 - math.exp(-seconds * 12)
	local road = Path.Frame(along, aside)
	local worn = Sprung.Worn(car.Position)
	local bumps, straight, sunk = Vector3.zero, Vector3.zero, Vector3.zero
	for index, wheel in car.Wheels do
		local surface = if wheel.Grounded then wheel.Surface else "Asphalt"
		local uneven = UNEVEN[surface] * math.min(pace * 2, 1)
		self.Uneven[index] += (uneven - self.Uneven[index]) * ease
		uneven = self.Uneven[index]
		local high = if uneven > 1e-4 then Bump(wheel.Contact) * uneven else 0
		local swell = 0
		if surface == "Asphalt" then
			high *= worn
			swell = SWELL * pace * math.noise(wheel.Contact.X * SWELL_LONG, wheel.Contact.Z * SWELL_LONG, 1.3)
		end
		local press = if wheel.Grounded then math.clamp(wheel.Load / QUARTER, 0, 2) else 0
		local deep = SOFT[surface] * math.sqrt(press) / (1 + 0.5 * pace)
		self.Sunk[index] += (deep - self.Sunk[index]) * ease
		self.Rise[index] = (if surface == "Asphalt" then 0 else math.max(high, 0) * 0.5) - self.Sunk[index]

		local pool = 0
		if wheel.Grounded and surface == "Asphalt" and pace > 0.1 then
			local off = road:PointToObjectSpace(wheel.Contact)
			pool = HOLE * math.min(pace * 2, 1) * Puddle.At(along - off.Z, aside + off.X)
		end
		self.Pool[index] += (pool - self.Pool[index]) * (1 - math.exp(-seconds * 45))
		bumps += Corner(index, wheel.Front, high + swell - self.Pool[index])
		straight += Corner(index, wheel.Front, (high - self.Pool[index]) * STRAIGHT[surface])
		sunk += Corner(index, wheel.Front, -self.Sunk[index])

		local under = self.Under[index]
		if wheel.Grounded and surface ~= under then
			if under ~= "" then
				self.Speed += Corner(index, wheel.Front, LIP * 4 * pace)
			end
			self.Under[index] = surface
		end
	end
	-- Up to the right is a tilt that the springs answer by letting the right side down.
	local tilt = math.asin(math.clamp(car.Turn.RightVector.Y, -1, 1))
	local bank = math.sign(tilt) * math.clamp(math.abs(tilt) - ROAD_BANK, 0, math.rad(12))
	local goal = bumps
		+ sunk
		+ Vector3.new(
			-math.clamp(felt.Z, -MOST, MOST) * PITCH,
			-math.clamp(felt.Y, -MOST_UP, MOST_UP) * DROP,
			math.clamp(felt.X, -MOST, MOST) * ROLL - bank * LEVEL
		)
	-- What stands on springs stays where it is while the car turns under it, and then comes after.
	local turned = car.Turn:VectorToObjectSpace(car.Spin) * (LATE * seconds)
	self.Hang -= Vector3.new(turned.X, 0, turned.Z)

	local steps = math.clamp(math.ceil(seconds * 240), 1, 24)
	local step = seconds / steps
	for _ = 1, steps do
		self.Speed += ((goal - self.Hang) * STIFF - self.Speed * CALM) * step
		self.Hang += self.Speed * step
	end

	local hang = self.Hang + straight
	hang = Vector3.new(math.clamp(hang.X, -PITCH_MOST, PITCH_MOST), hang.Y, math.clamp(hang.Z, -ROLL_MOST, ROLL_MOST))
	-- An arch that comes down on its tyre would be cut by it: the body is held up by what is missing.
	local lift = 0
	for index, wheel in car.Wheels do
		local side = if index % 2 == 0 then 1 else -1
		local way = if wheel.Front then 1 else -1
		local down = self.Rise[index] - (hang.Y + hang.Z * side * Vehicle.HalfWidth + hang.X * way * Vehicle.WheelBase / 2)
		lift = math.max(lift, down - math.max(ARCH - (wheel.Compression - wheel.Rest), 0))
	end
	-- It turns about a line at the height of the hubs, which leaves the sills where the wheels are.
	self.Stand = CFrame.new(0, Vehicle.WheelRadius + hang.Y + lift, 0)
		* CFrame.Angles(hang.X, 0, hang.Z)
		* CFrame.new(0, -Vehicle.WheelRadius, 0)
	return self.Stand
end

return Sprung
