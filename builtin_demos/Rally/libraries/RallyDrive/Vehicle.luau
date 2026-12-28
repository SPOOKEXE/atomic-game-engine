--!strict
-- The car as a body on four springs and four tyres, worked out from the shape of the ground alone. The engine's own
-- wheels are rigid cylinders with one friction number: no curve of grip over slip, so nothing to slide on, and only a
-- server may drive them. Here every tyre has its own load, slip and surface, and a tick is cut into small steps, so a
-- drive goes the same way at any frame rate.
--
-- It has two ways to go. By itself it holds the road: too fast for a bend it runs wide, full gas in a low gear steps the
-- tail out a little, and it never turns round. While the drift button is held the rear lets go, and gas, brake, steering
-- and weight make the angle. Nothing holds it at one: there is only a net against turning round.
--
-- The car's frame has its origin on the ground midway between the axles at rest, -Z forwards, +X to the right.

local Gearbox = require(script.Parent.Gearbox)

local Vehicle = {}
Vehicle.__index = Vehicle

Vehicle.WheelBase = 2.54
Vehicle.Track = 1.52
Vehicle.WheelRadius = 0.315
Vehicle.HalfWidth = 0.9
Vehicle.HalfLength = 2.02

local MASS = 1230
local GRAVITY = 9.81
local STEPS_A_SECOND = 240
-- Kilogram square metres about the body's X, Y and Z.
local INERTIA = Vector3.new(1500, 1750, 520)
local CENTRE = Vector3.new(0, 0.46, -0.06)
local RADIUS = Vehicle.WheelRadius
local WHEEL_INERTIA = 1.25

local DROOP = 0.4 -- from the mount down to a hub that hangs free
local TRAVEL = 0.2
local FULL_LOCK = math.rad(34)

-- Where tyre forces reach the body, above the ground: the springs' links keep it from diving and leaning as much as a
-- box on springs would. High up, because the tyres push twice as hard as a road car's.
local PITCH_CENTRE = 0.3
local ROLL_CENTRE = 0.29
-- The share of the weight carried by the links that is reckoned with, and the seconds in which it moves.
local LINKS, PRESS_LAG = 0.7, 0.04

-- Shares of the torque, by itself and in a drift.
local REAR_DRIVE = 0.75
local REAR_DRIVE_LOOSE = 0.75
local FRONT_BRAKE = 3000 -- newton metres on one wheel
local REAR_BRAKE = 1700
local HANDBRAKE = 5200
local CORNER = 0.55 -- metres, how round the car's corners are to what it hits
local HIT_SPIN = math.rad(190) -- the fastest turn that a tree gives, radians a second

-- The rear tyres answer to less slip than the front ones and hold a little more, so the nose runs wide first.
local REAR_STIFF, REAR_MORE = 0.6, 1.12
-- The share of their grip that they keep while the car drifts: off the pedals, where they bite again, and with all of the
-- gas or the brake, and the share of a pedal's way that is as good as all of it.
local LIFTED_GRIP, LOOSE_GRIP = 1.1, 0.95
local LOOSE_BY = 0.6
-- What of that is left on the pedals with the wheel straight, and steered out of the bend. Steered into it all of it
-- holds, so the wheel makes the arc: tight, wide or straight on.
local UNSTEERED, STEERED_OUT = 0.6, 0.25
-- The button is still a handbrake to a driver who is off the gas: it drags the rear wheels by so many newton metres each.
local DRAGS = 700
-- Seconds in which the rear lets go when the button goes down and holds again after it.
local LET_GO, HOLD_AGAIN = 0.08, 0.4
-- Metres a second between which the button turns from a handbrake into the drift.
local DRIFT_FROM, DRIFT_FULL = 5.5, 8.5
-- The button pulls the rear wheels for so many seconds, which throws the tail out. Then the engine turns them.
-- The rear stays loose for longer, whatever the pedals do, and bites again over the last so many seconds of that.
local YANK, THROWN, THROWN_FADES = 0.3, 1.1, 0.4
-- Steered out of it for so many seconds the button drifts the car to the other side.
local SWING_OVER = 1.6
-- The net that catches a tail: its pace back for each radian too far, the fastest, both a second, and the seconds in which
-- the car's turning follows.
local ANGLE_PACE, ANGLE_FASTEST, ANGLE_LAG = 5, math.rad(62), 0.08
-- The angle that the rear axle may have without the button, on tar and on loose ground, and how much more while the rear
-- wheels spin. From half of it on the car is helped back.
local HELD_ANGLE: { [string]: number } = { Asphalt = math.rad(3), Gravel = math.rad(3), Grass = math.rad(5) }
local POWERED, POWER_FADES = math.rad(5), 0.35
-- And in a drift: nothing up to the first angle, all of the net at so much more.
local FARTHEST, NET = math.rad(48), math.rad(10)
-- Hands in a drift. The front wheels point along the way they go and bite into the bend by `BITE` and by what is steered,
-- and turn against a tail that swings out fast. Nothing here knows an angle: gas, brake, weight and road make it.
local BITE, BITE_IN, BITE_OUT, BITE_MOST = math.rad(4.5), math.rad(5), math.rad(6), math.rad(20)
-- Held against the slide the wheel is wound on by so much more, between these seconds: a tap trims the angle, and a driver
-- who keeps at it gets the car round to the other side.
local BITE_HELD, HELD_FROM, HELD_FOR = math.rad(12), 0.3, 0.4
local HANDS_BACK = 0.2 -- seconds, for a tail that comes back in
local HANDS_AHEAD, HANDS_FROM = 0.15, math.rad(35) -- seconds, and the angle from which they do all of it
local SHAKEN = 0.8 -- seconds after a blow in which nothing helps
-- What breaks turns the car by this share of what its push would, and one that turns it by so many radians a second shakes the
-- driver as a tree that stands does. A smaller one leaves more of the help.
local TWISTS, SHAKES = 0.8, 2
-- How square a thing is met, 1 for straight on: below the first it only scrapes along, from the second on the car's front has it.
local SCRAPES, CAUGHT = 0.35, 0.6

-- What standing water takes of the grip, and of the grip under the engine.
local WATER, WATER_DRIVE = 0.08, 0.35
-- Metres that a tyre rolls before it pushes sideways with all that its slip is worth.
local RELAXES = 0.35
-- A good right foot lets the tyres spin and eases off when they run this much ahead of the road, in metres a second, by
-- this share for each one more and never below the least.
local EASE_FROM, EASE_BY, EASE_LEAST = 5, 0.08, 0.5
-- With the wheel turned it lets less of that happen, because tyres that spin do not steer: so much less at full lock.
local EASE_STEERED = 0.5

local DRAG = 0.5 * 1.22 * 0.98
local LIFT = 0.5 * 1.22 * 0.55 -- pressed down by the wing, shared by both axles

type Tyre = { Grip: number, Drive: number, SlipAlong: number, SlipAcross: number, Shape: number, Stiffness: number, Roll: number, Rough: number }

-- Grip rises to its most at a slip of one (each way measured by its own peak) and falls to `tail` far beyond it.
local function NewTyre(grip: number, drive: number, along: number, across: number, tail: number, roll: number, rough: number): Tyre
	local shape = 2 - 2 / math.pi * math.asin(tail)
	return {
		Grip = grip,
		Drive = drive,
		SlipAlong = along,
		SlipAcross = across,
		Shape = shape,
		Stiffness = math.tan(math.pi / 2 / shape),
		Roll = roll,
		Rough = rough,
	}
end

-- A tyre that slides holds this much better than the curve says, all of it from the second slip on. Up to the peak nothing
-- changes, so the car lets go where it always did, and then a slide scrubs off more speed and turns tighter.
local SLIDES_BETTER, SLIDES_FROM, SLIDES_FULL = 0.15, 1, 2

local TYRES: { [string]: Tyre } = {
	Asphalt = NewTyre(1.84, 0.88, 0.11, 0.15, 0.8, 0.012, 0.0035),
	Gravel = NewTyre(1.15, 0.68, 0.2, 0.26, 0.92, 0.035, 0.013),
	Grass = NewTyre(0.85, 0.7, 0.24, 0.3, 0.9, 0.1, 0.022),
}
-- Long grass and soft ground hold the whole car back, by the square of its speed: with all four wheels on it and the
-- throttle open it gets to some 90 km/h, and one that comes faster slows down. One pull at the car's middle and not one
-- at each wheel, or two wheels on the grass would drag it off the road.
local SOFT = 0.0055 * MASS

-- What the driver asks for. `Steer` is -1 left to 1 right, the pedals 0 to 1.
export type Input = { Steer: number, Throttle: number, Brake: number, Handbrake: boolean }

-- The ground at a place: its height, the way up from it, what it is made of and how much water stands on it, 0 to 1.
export type Ground = (x: number, z: number) -> (number, Vector3, string, number?)

-- How a thing was hit: where, at the height of the car's middle, which way the car goes, level and one long, and the metres
-- a second that counted, see `Thing.Breaks`.
export type Hit = { At: Vector3, Way: Vector3, Speed: number }

-- Something that stops the car up to a speed and breaks from there on. All circles of one thing hold the same table.
export type Thing = {
	-- Metres a second from which it breaks, as the car moves where it touches: all of that for what the leading side of the car
	-- catches, less for what its last hand's breadth does, nothing for what scrapes along it.
	Breaks: number,
	Costs: number, -- metres a second that the car loses by it when it meets it with its middle, less and a turn at a corner
	Sound: string, -- "Tree", "Wood", "Metal" or "Wire"
	Size: number, -- 0 to 1, how large it is, for the sound and the shake
	Down: boolean, -- set when it breaks and taken back before `Mend`: what is down stops nothing
	Break: (hit: Hit) -> (), -- once, after the car's step in which it broke
	Mend: () -> (), -- when the car is put back, for each one that is down
}

-- A circle seen from above. Without a thing it never gives way.
export type Collider = { X: number, Z: number, Radius: number, Thing: Thing? }

-- What the car broke in a step, what it lost by that, and on which side: -1 at its left edge, 1 at its right.
export type Broken = { Thing: Thing, Hit: Hit, Lost: number, Side: number }

export type Corner = {
	Mount: Vector3, -- from the centre of mass, in the car's frame
	Front: boolean,
	Spring: number,
	Damper: number,
	Rest: number, -- pressed in this far when the car stands level
	Angle: number, -- steered, radians, right is positive
	Turning: number, -- radians a second, forwards is positive
	Turned: number,
	Compression: number,
	Load: number,
	Press: number, -- what the tyre itself is pressed down with: the links carry their share past the spring
	Sliding: number, -- its slip sideways, which builds up over the first metres
	Slip: number,
	Spinning: number, -- slip forwards over the best the tyre can use
	Freedom: number,
	Grounded: boolean,
	Contact: Vector3,
	Surface: string,
	Along: number, -- newtons the tyre pushes the car with, forwards
	Across: number, -- and to the right
}

export type Vehicle = typeof(setmetatable(
	{} :: {
		Ground: Ground,
		Colliders: { [number]: { Collider } },
		Position: Vector3, -- of the centre of mass
		Turn: CFrame,
		Velocity: Vector3,
		Spin: Vector3,
		Wheels: { Corner },
		Box: Gearbox.Gearbox,
		Steer: number, -- radians at the front wheels
		Throttle: number, -- what the engine gets, whichever pedal gives it
		Brake: number,
		Handbrake: boolean,
		Acceleration: Vector3, -- felt in the car, gravity left out
		Drift: number,
		Speed: number,
		Ease: number,
		Standing: boolean,
		Owed: number, -- metres a second that a blow has yet to take
		Owing: number, -- and how many of them each second
		Twist: number, -- radians a second that the same blow has yet to turn it by
		Broke: { Broken }, -- in the last step, for whoever steps the car to tell the things
		Asked: number, -- how the driver holds the wheel
		Loose: number, -- 0 holds the road, 1 drifts
		Side: number, -- the way it drifts round: -1 left, 1 right, 0 not yet
		Against: number, -- seconds steered out of the drift
		Power: number, -- 0 to 1, how far the rear wheels spin under the engine
		Yank: number, -- seconds that the button still holds the rear wheels
		Out: number, -- radians that the tail is out on the drift's own side, and how fast that grows
		Opening: number,
		Shaken: number, -- seconds until the help is back after a blow
	},
	Vehicle
))

local BLOW = 0.07 -- seconds that a blow takes
local CELL = 8
-- Metres of radius below which a thing hides nothing from the camera: wires, thin posts and saplings.
local SLIM = 0.07
local function CellOf(x: number, z: number): number
	return math.floor(x / CELL) * 65536 + math.floor(z / CELL)
end

function Vehicle.new(ground: Ground): Vehicle
	local wheels: { Corner } = {}
	for index = 1, 4 do
		local front = index <= 2
		local side = if index % 2 == 1 then -1 else 1
		local reach = Vehicle.WheelBase / 2 + (if front then CENTRE.Z else -CENTRE.Z)
		local load = MASS * GRAVITY / 2 * (Vehicle.WheelBase - reach) / Vehicle.WheelBase
		-- Soft, long springs of a car made for bad roads: about two swings a second.
		local spring = load / GRAVITY * (2 * math.pi * (if front then 1.95 else 2.1)) ^ 2
		local rest = load / spring
		wheels[index] = {
			Mount = Vector3.new(
				side * Vehicle.Track / 2,
				RADIUS - rest + DROOP,
				(if front then -1 else 1) * Vehicle.WheelBase / 2
			) - CENTRE,
			Front = front,
			Spring = spring,
			Damper = 2 * 0.42 * math.sqrt(spring * load / GRAVITY),
			Rest = rest,
			Angle = 0,
			Turning = 0,
			Turned = 0,
			Compression = rest,
			Load = load,
			Press = load,
			Sliding = 0,
			Slip = 0,
			Spinning = 0,
			Freedom = 1 / WHEEL_INERTIA,
			Grounded = true,
			Contact = Vector3.zero,
			Surface = "Asphalt",
			Along = 0,
			Across = 0,
		}
	end
	return setmetatable({
		Ground = ground,
		Colliders = {},
		Position = Vector3.zero,
		Turn = CFrame.identity,
		Velocity = Vector3.zero,
		Spin = Vector3.zero,
		Wheels = wheels,
		Box = Gearbox.new(),
		Steer = 0,
		Throttle = 0,
		Brake = 0,
		Handbrake = false,
		Acceleration = Vector3.zero,
		Drift = 0,
		Speed = 0,
		Ease = 1,
		Standing = false,
		Owed = 0,
		Owing = 0,
		Twist = 0,
		Broke = {},
		Asked = 0,
		Loose = 0,
		Side = 0,
		Against = 0,
		Power = 0,
		Yank = 0,
		Out = 0,
		Opening = 0,
		Shaken = 0,
	}, Vehicle)
end

-- Things that stand in the way, as circles seen from above.
function Vehicle.AddColliders(self: Vehicle, list: { Collider })
	for _, collider in list do
		local reach = collider.Radius
		local seen: { [number]: boolean } = {}
		for _, x in { collider.X - reach, collider.X + reach } do
			for _, z in { collider.Z - reach, collider.Z + reach } do
				local cell = CellOf(x, z)
				if not seen[cell] then
					seen[cell] = true
					local held = self.Colliders[cell]
					if held == nil then
						held = {}
						self.Colliders[cell] = held
					end
					table.insert(held, collider)
				end
			end
		end
	end
end

-- The share of the way from one place to another, seen from above, that keeps `room` metres from all colliders but slim ones.
-- For ways no longer than a square of the table.
function Vehicle.Free(self: Vehicle, from: Vector3, to: Vector3, room: number): number
	local wayX, wayZ = to.X - from.X, to.Z - from.Z
	local length = math.sqrt(wayX * wayX + wayZ * wayZ)
	if length < 1e-3 then
		return 1
	end
	wayX, wayZ = wayX / length, wayZ / length
	local here = CellOf((from.X + to.X) / 2, (from.Z + to.Z) / 2)
	local free = length
	for across = -1, 1 do
		for along = -1, 1 do
			for _, collider in self.Colliders[here + across * 65536 + along] or {} do
				local thing = collider.Thing
				if collider.Radius < SLIM or thing ~= nil and thing.Down then
					continue
				end
				local offX, offZ = collider.X - from.X, collider.Z - from.Z
				local ahead, aside = offX * wayX + offZ * wayZ, offX * wayZ - offZ * wayX
				local reach = collider.Radius + room
				if ahead > 0 and math.abs(aside) < reach then
					free = math.min(free, math.max(ahead - math.sqrt(reach * reach - aside * aside), 0))
				end
			end
		end
	end
	return free / length
end

-- Puts the car on the ground at a frame of the road, at rest and in first gear.
function Vehicle.Place(self: Vehicle, frame: CFrame)
	self.Turn = frame.Rotation
	self.Position = frame:PointToWorldSpace(CENTRE)
	self.Velocity, self.Spin, self.Acceleration = Vector3.zero, Vector3.zero, Vector3.zero
	self.Steer, self.Throttle, self.Brake, self.Drift, self.Speed = 0, 0, 0, 0, 0
	self.Handbrake, self.Standing, self.Owed, self.Twist = false, true, 0, 0
	self.Loose, self.Side, self.Against, self.Shaken, self.Power, self.Yank, self.Out, self.Opening = 0, 0, 0, 0, 0, 0, 0, 0
	self.Box = Gearbox.new()
	for _, wheel in self.Wheels do
		wheel.Angle, wheel.Turning, wheel.Turned, wheel.Slip = 0, 0, 0, 0
		wheel.Compression = wheel.Rest
		wheel.Grounded = true
		wheel.Freedom = 1 / WHEEL_INERTIA
	end
end

function Vehicle.Frame(self: Vehicle): CFrame
	return self.Turn + (self.Position - self.Turn:VectorToWorldSpace(CENTRE))
end

-- Where a wheel's hub is, steered: -Z forwards, +X out to the car's right.
function Vehicle.Hub(self: Vehicle, wheel: Corner): CFrame
	local down = wheel.Mount - Vector3.new(0, DROOP - wheel.Compression, 0)
	return (self.Turn + (self.Position + self.Turn:VectorToWorldSpace(down))) * CFrame.Angles(0, -wheel.Angle, 0)
end

-- A push at a point of the world, as a change of speed and spin.
local function Push(self: Vehicle, impulse: Vector3, at: Vector3)
	self.Velocity += impulse / MASS
	local turned = self.Turn:VectorToObjectSpace((at - self.Position):Cross(impulse))
	self.Spin += self.Turn:VectorToWorldSpace(turned / INERTIA)
end

-- Takes some metres a second from the car, but never more than a third of what it has. Not at once: metal bends first, and
-- the car, its springs and the cameras feel a push that lasts.
function Vehicle.Slow(self: Vehicle, lost: number)
	self.Owed = math.min(self.Owed + lost, self.Velocity.Magnitude / 3)
	self.Owing = self.Owed / BLOW
end

-- Breaks a thing that was hit hard enough. `arm` is where, from the car's middle, `speed` how fast the car is there, `out` the
-- push off the thing and `caught` 1 where the front has it whole. That is dragged against the way the car goes, for it gives
-- way: at a corner it turns the car towards itself and costs less. One not caught whole pushes the car off, hence the high
-- power, or a car that touches a fence would be drawn into it and take all of it.
local function Fell(self: Vehicle, thing: Thing, arm: Vector3, speed: Vector3, out: Vector3, caught: number)
	thing.Down = true
	local level = Vector3.new(speed.X, 0, speed.Z)
	local way = level.Unit
	local lever = arm:Cross(out:Lerp(-way, caught ^ 4)).Y
	local lost = thing.Costs / (1 + lever * lever * MASS / INERTIA.Y)
	local owed = self.Owed
	self:Slow(lost)
	lost = math.max(self.Owed - owed, 0)
	local twist = lever * lost * MASS / INERTIA.Y * TWISTS
	self.Twist += twist
	self.Shaken = math.max(self.Shaken, SHAKEN * math.min(math.abs(twist) / SHAKES, 1))
	local flat = Vector3.new(self.Velocity.X, 0, self.Velocity.Z)
	table.insert(self.Broke, {
		Thing = thing,
		Hit = { At = self.Position + arm, Way = if flat.Magnitude > 1 then flat.Unit else way, Speed = level.Magnitude * caught },
		Lost = lost,
		Side = math.clamp(arm:Dot(self.Turn.RightVector) / Vehicle.HalfWidth, -1, 1),
	})
end

-- Keeps the car out of the colliders near it, and breaks what it hits hard enough. Seen from above it is a box with round corners that glance off a stone.
-- Pushes are level and at the height of the centre of mass, so a tree stops or turns the car and never throws it up.
local function Collide(self: Vehicle)
	local here = CellOf(self.Position.X, self.Position.Z)
	local right, ahead = self.Turn.RightVector, self.Turn.LookVector
	local halfWide, halfLong = Vehicle.HalfWidth - CORNER, Vehicle.HalfLength - CORNER
	for across = -1, 1 do
		for along = -1, 1 do
			local list = self.Colliders[here + across * 65536 + along]
			if list == nil then
				continue
			end
			for _, collider in list do
				local thing = collider.Thing
				if thing ~= nil and thing.Down then
					continue
				end
				local offX, offZ = collider.X - self.Position.X, collider.Z - self.Position.Z
				local sideways = offX * right.X + offZ * right.Z
				local forwards = offX * ahead.X + offZ * ahead.Z
				local nearSide = math.clamp(sideways, -halfWide, halfWide)
				local nearAhead = math.clamp(forwards, -halfLong, halfLong)
				local apartSide, apartAhead = sideways - nearSide, forwards - nearAhead
				local apart = math.sqrt(apartSide * apartSide + apartAhead * apartAhead)
				local reach = collider.Radius + CORNER
				if apart >= reach then
					continue
				end
				local deep: number
				if apart > 1e-4 then
					apartSide, apartAhead = apartSide / apart, apartAhead / apart
					deep = reach - apart
				else
					-- Its middle is inside the car: out by the nearest side. One on the car's axis has no sign, and any side does.
					local toSide = halfWide - math.abs(sideways)
					local toEnd = halfLong - math.abs(forwards)
					if toSide < toEnd then
						apartSide, apartAhead, deep = if sideways < 0 then -1 else 1, 0, toSide + reach
					else
						apartSide, apartAhead, deep = 0, if forwards < 0 then -1 else 1, toEnd + reach
					end
				end
				local out = -(right * apartSide + ahead * apartAhead)
				out = Vector3.new(out.X, 0, out.Z).Unit
				local arm = (right * nearSide + ahead * nearAhead - out * CORNER) * Vector3.new(1, 0, 1)
				local speed = self.Velocity + self.Spin:Cross(arm)
				local into = speed:Dot(out)
				if thing ~= nil and into < 0 then
					-- As square as it was at the first touch, however deep this small step has come.
					local pace = math.sqrt(speed.X * speed.X + speed.Z * speed.Z)
					local square = -into / pace
					if apart > 1e-4 then
						square = math.sqrt(math.max(1 - (apart / reach) ^ 2 * (1 - square * square), 0))
					end
					local caught = math.clamp((square - SCRAPES) / (CAUGHT - SCRAPES), 0, 1)
					if pace * caught >= thing.Breaks then
						Fell(self, thing, arm, speed, out, caught)
						continue
					end
				end
				self.Position += out * math.min(deep, 0.25)
				if into >= 0 then
					continue
				end
				local lever = arm:Cross(out).Y
				local heft = 1 / (1 / MASS + lever * lever / INERTIA.Y)
				local stop = -into * 1.18 * heft
				local slide = speed - out * into
				slide = Vector3.new(slide.X, 0, slide.Z)
				local impulse = out * stop
				if slide.Magnitude > 0.1 then
					impulse -= slide.Unit * math.min(stop * 0.2, slide.Magnitude * heft * 0.5)
				end
				Push(self, impulse, self.Position + arm)
				self.Shaken = SHAKEN
				-- A corner that catches would whirl the car round like a top: the rest of the blow stops it instead.
				local whirl = self.Spin.Y - math.clamp(self.Spin.Y, -HIT_SPIN, HIT_SPIN)
				self.Spin -= Vector3.new(0, whirl, 0)
			end
		end
	end
end

-- Points of the shell that may meet the ground: bumpers, then the roof.
local SHELL = {
	Vector3.new(-0.8, 0.24, -1.95),
	Vector3.new(0.8, 0.24, -1.95),
	Vector3.new(-0.8, 0.28, 1.95),
	Vector3.new(0.8, 0.28, 1.95),
	Vector3.new(-0.85, 0.75, 0),
	Vector3.new(0.85, 0.75, 0),
	Vector3.new(-0.6, 1.36, -0.1),
	Vector3.new(0.6, 1.36, -0.1),
	Vector3.new(-0.6, 1.36, 0.9),
	Vector3.new(0.6, 1.36, 0.9),
}

-- How far the wheels turn for a whole wheel's lock at a speed: a keyboard says only left, right or nothing, so at speed
-- that means the most the tyres can use.
function Vehicle.Reach(speed: number): number
	local bend = math.atan(Vehicle.WheelBase * 1.7 * GRAVITY / math.max(speed * speed, 1))
	return math.min(FULL_LOCK, bend + math.rad(7.5))
end

-- Turns the front wheels to what the driver asks. They turn into a slide by themselves, as a car's own caster makes them.
local function SteerTo(self: Vehicle, asked: number, step: number)
	local velocity = self.Turn:VectorToObjectSpace(self.Velocity)
	local forwards = -velocity.Z
	local fast = math.max(math.abs(forwards), 0.1)
	local goal = asked * Vehicle.Reach(forwards)
	if forwards > 4 then
		local spin = self.Turn:VectorToObjectSpace(self.Spin).Y
		local slide = math.atan2(velocity.X - spin * (Vehicle.WheelBase / 2), forwards)
		local beyond = math.max(0, math.abs(slide) - math.rad(3)) * math.sign(slide)
		local caster = goal + beyond * math.clamp((forwards - 4) / 6, 0, 1)
		local out = -self.Drift * self.Side
		self.Opening += ((out - self.Out) / step - self.Opening) * math.min(1, step / 0.04)
		self.Out = out
		local steered = asked * self.Side
		local ahead = if self.Opening > 0 then HANDS_AHEAD * math.clamp(out / HANDS_FROM, 0, 1) else HANDS_BACK
		local into = BITE + steered * (if steered > 0 then BITE_IN else BITE_OUT + BITE_HELD * math.clamp((self.Against - HELD_FROM) / HELD_FOR, 0, 1)) - self.Opening * ahead
		local bite = self.Side * math.clamp(into, -BITE_MOST, BITE_MOST)
		goal = caster + (slide + bite - caster) * self.Loose
	end
	goal = math.clamp(goal, -FULL_LOCK, FULL_LOCK)
	-- Hands move the wheel quickest when the car is slow or already sliding.
	local rate = math.rad(150) / (1 + fast / 38) + math.abs(self.Drift) * math.rad(160)
	if goal * self.Steer < 0 or math.abs(goal) < math.abs(self.Steer) then
		rate *= 1.35
	end
	self.Steer += math.clamp(goal - self.Steer, -rate * step, rate * step)
	-- The inner wheel turns more than the outer, so both roll about one point.
	local slope = math.tan(self.Steer)
	local shift = slope * Vehicle.Track / 2 / Vehicle.WheelBase
	self.Wheels[1].Angle = math.atan(slope / (1 + shift))
	self.Wheels[2].Angle = math.atan(slope / (1 - shift))
end

-- What the drift button does to the car: lets the rear go, and says which way round and at what angle it slides.
local function Button(self: Vehicle, step: number)
	self.Yank = math.max(0, self.Yank - step)
	local pace = self.Velocity.Magnitude
	local wanted = if self.Handbrake and self.Speed > 0 then math.clamp((pace - DRIFT_FROM) / (DRIFT_FULL - DRIFT_FROM), 0, 1) else 0
	self.Loose += math.clamp(wanted - self.Loose, -step / HOLD_AGAIN, step / LET_GO)
	if not self.Handbrake then
		self.Against = 0
		if self.Loose == 0 then
			self.Side = 0
		end
		return
	end
	if self.Side == 0 and math.abs(self.Asked) > 0.15 then
		self.Side = math.sign(self.Asked)
	end
	self.Against = if self.Asked * self.Side < -0.5 then self.Against + step else 0
	if self.Against > SWING_OVER then
		self.Side, self.Against = -self.Side, 0
	end
end

-- The turning force that a good driver would find with hands and feet, on top of what the tyres give (`turning`), when the
-- tail is further out than it may be. It is reckoned from the way the car goes, which turns with the push of the tyres.
local function Help(self: Vehicle, force: Vector3, turning: number, up: Vector3): number
	local flat = self.Velocity - up * self.Velocity:Dot(up)
	local went = self.Turn:VectorToObjectSpace(flat)
	local spin = self.Spin:Dot(up)
	local bending = flat:Cross(force):Dot(up) / (MASS * math.max(flat:Dot(flat), 25))

	local rear = math.atan2(went.X + spin * (Vehicle.WheelBase / 2), -went.Z)
	local free = 0
	for _, wheel in self.Wheels do
		free += HELD_ANGLE[wheel.Surface] / 8
	end
	local range = free
	free += POWERED * self.Power
	free += (FARTHEST - free) * self.Loose
	range += (NET - range) * self.Loose
	local share = math.clamp((math.abs(rear) - free) / range, 0, 1)
	share *= (1 - self.Shaken / SHAKEN) * math.clamp((flat.Magnitude - 3) / 3, 0, 1)
	if share == 0 then
		return 0
	end
	local wanted = bending + math.clamp((math.sign(rear) * free - rear) * ANGLE_PACE, -ANGLE_FASTEST, ANGLE_FASTEST)
	return ((wanted - spin) / ANGLE_LAG * INERTIA.Y - turning) * share
end

local function SmallStep(self: Vehicle, planes: { { At: Vector3, Up: Vector3, Tyre: Tyre, Water: number } }, step: number)
	local turn = self.Turn
	local up, ahead, right = turn.UpVector, turn.LookVector, turn.RightVector
	local force = Vector3.new(0, -MASS * GRAVITY, 0)
	local torque = Vector3.zero
	local wheels = self.Wheels

	local fast = self.Velocity.Magnitude
	force -= self.Velocity * (DRAG * fast)
	force -= up * (LIFT * self.Speed * self.Speed)
	local soft = 0
	for _, wheel in wheels do
		if wheel.Grounded and wheel.Surface == "Grass" then
			soft += 0.25
		end
	end
	force -= self.Velocity * (SOFT * soft * fast)

	-- Springs first: an anti-roll bar needs both sides of an axle.
	for index, wheel in wheels do
		local plane = planes[index]
		local arm = turn:VectorToWorldSpace(wheel.Mount)
		local lean = up:Dot(plane.Up)
		wheel.Grounded = false
		wheel.Load = 0
		if lean < 0.3 then
			wheel.Compression = math.max(0, wheel.Compression - 2 * step)
			continue
		end
		local drop = (self.Position + arm - plane.At):Dot(plane.Up) / lean
		local pressed = DROOP - (drop - RADIUS / lean)
		if pressed <= 0 then
			wheel.Compression = math.max(0, wheel.Compression - 2 * step)
			continue
		end
		local rate = -(self.Velocity + self.Spin:Cross(arm)):Dot(plane.Up) / lean
		local load = wheel.Spring * pressed + wheel.Damper * math.clamp(rate, -1.6, 2.6)
		if pressed > TRAVEL - 0.05 then
			load += 260000 * (pressed - TRAVEL + 0.05)
		end
		wheel.Compression = math.min(pressed, TRAVEL + 0.03)
		wheel.Load = load
		wheel.Grounded = true
		wheel.Contact = self.Position + arm - up * drop
	end
	for axle = 1, 3, 2 do
		local left, other = wheels[axle], wheels[axle + 1]
		local bar = (if axle == 1 then 17000 else 21000) * (left.Compression - other.Compression)
		if left.Grounded then
			left.Load += bar
		end
		if other.Grounded then
			other.Load -= bar
		end
	end

	-- The links hold part of the car's lean and dive, so no spring feels that part, but the tyres do.
	local pushed = 0
	for _, wheel in wheels do
		pushed += wheel.Along
	end
	local follow = math.min(1, step / PRESS_LAG)
	for index, wheel in wheels do
		local first = if index <= 2 then 1 else 3
		local aside = wheels[first].Across + wheels[first + 1].Across
		local moved = pushed * PITCH_CENTRE / Vehicle.WheelBase / 2 * (if wheel.Front then -1 else 1)
		moved += aside * ROLL_CENTRE / Vehicle.Track * (if index % 2 == 1 then 1 else -1)
		local press = if wheel.Grounded then math.max(0, wheel.Load + moved * LINKS) else 0
		wheel.Press = if wheel.Grounded then wheel.Press + (press - wheel.Press) * follow else 0
	end

	-- What the engine sends: shares of each wheel, the clutch and the differentials between them.
	local loose = self.Loose
	local trodden = math.min(1, math.max(self.Throttle, self.Brake, math.min(1, self.Yank / THROWN_FADES) * loose) / LOOSE_BY)
	local leant = self.Asked * self.Side
	local leaning = UNSTEERED + leant * (if leant > 0 then 1 - UNSTEERED else UNSTEERED - STEERED_OUT)
	local pulled = self.Handbrake and (self.Yank > THROWN - YANK or self.Speed < DRIFT_FROM)
	local rearShare = if pulled then 0 else REAR_DRIVE + (REAR_DRIVE_LOOSE - REAR_DRIVE) * loose
	local frontShare = 1 - rearShare
	local turning = (wheels[1].Turning + wheels[2].Turning) * frontShare / 2
		+ (wheels[3].Turning + wheels[4].Turning) * rearShare / 2
	local freedom = 0
	for index, wheel in wheels do
		local share = (if index <= 2 then frontShare else rearShare) / 2
		freedom += share * share * wheel.Freedom
	end
	-- In a drift the driver has it all.
	local fastest = 0
	for _, wheel in wheels do
		fastest = math.max(fastest, math.abs(wheel.Turning))
	end
	local turned = math.abs(self.Asked)
	local ease = math.clamp(1 - (fastest * RADIUS - fast - EASE_FROM * (1 - EASE_STEERED * turned)) * EASE_BY * (1 + 2 * EASE_STEERED * turned), EASE_LEAST * (1 - EASE_STEERED * turned), 1)

	self.Ease += ((if pulled then 1 else ease + (1 - ease) * loose) - self.Ease) * math.min(1, step / 0.03)
	local drive = self.Box:Step(step, self.Throttle, self.Ease, turning, freedom)
	local centre = if pulled
		then 0
		else (1 - 0.8 * loose) * math.clamp((wheels[1].Turning + wheels[2].Turning - wheels[3].Turning - wheels[4].Turning) * 22, -700, 700)

	for index, wheel in wheels do
		local other = wheels[if index % 2 == 1 then index + 1 else index - 1]
		local lock = math.clamp((other.Turning - wheel.Turning) * 34, -450, 450)
		local pull = drive * (if wheel.Front then frontShare else rearShare) / 2 + lock
		pull += if wheel.Front then -centre / 2 else centre / 2
		local brake = self.Brake * (if wheel.Front then FRONT_BRAKE else REAR_BRAKE)
		local locks = pulled and not wheel.Front
		if locks then
			brake += HANDBRAKE
		elseif not wheel.Front and self.Handbrake then
			brake += DRAGS * loose * (1 - trodden)
		end

		local along, across, load = 0, 0, math.max(0, wheel.Load)
		local stiff, most, denominator = 0, 0, 1
		local plane = planes[index]
		local tyre = plane.Tyre
		local aim, side = ahead, right
		if load > 0 then
			-- The contact, a little above the ground: see PITCH_CENTRE.
			local arm = wheel.Contact - self.Position
			local speed = self.Velocity + self.Spin:Cross(arm)
			if wheel.Front then
				local cos, sin = math.cos(wheel.Angle), math.sin(wheel.Angle)
				aim = ahead * cos + right * sin
			end
			aim = (aim - plane.Up * aim:Dot(plane.Up)).Unit
			side = aim:Cross(plane.Up)
			along = speed:Dot(aim)
			across = speed:Dot(side)
			denominator = math.max(math.abs(along), 2.5)
			local slipAlong = (wheel.Turning * RADIUS - along) / (denominator * tyre.SlipAlong)
			local driven = slipAlong * drive > 0
			local peak, hold = tyre.SlipAcross, 1
			if not wheel.Front then
				peak *= REAR_STIFF + (1 - REAR_STIFF) * loose
				hold = REAR_MORE + (LIFTED_GRIP + (LOOSE_GRIP * leaning - LIFTED_GRIP) * trodden - REAR_MORE) * loose
			end
			wheel.Sliding += (-across / (denominator * peak) - wheel.Sliding) * math.min(1, denominator * step / RELAXES)
			local slipAcross = wheel.Sliding
			local slip = math.sqrt(slipAlong * slipAlong + slipAcross * slipAcross)
			-- A tyre pressed twice as hard does not grip quite twice as well, which is what weight thrown about costs.
			local press = wheel.Press * math.clamp(1.06 - 0.06 * wheel.Press / 3000, 0.75, 1.1)
			local sideways = press * hold * tyre.Grip * (1 - WATER * plane.Water)
			most = if driven then press * tyre.Drive * (1 - WATER_DRIVE * plane.Water) else sideways
			local share = math.sin(tyre.Shape * math.atan(tyre.Stiffness * math.max(slip, 1e-3))) / math.max(slip, 1e-3)
			share *= 1 + SLIDES_BETTER * math.clamp((slip - SLIDES_FROM) / (SLIDES_FULL - SLIDES_FROM), 0, 1)
			stiff = most * share / (tyre.SlipAlong * denominator)
			local sidePush = sideways * share * slipAcross
			wheel.Across = sidePush
			wheel.Slip = math.clamp((slip - 0.8) / 2.4, 0, 1)
			force += plane.Up * load + side * sidePush
			local low = arm + plane.Up * ROLL_CENTRE
			torque += arm:Cross(plane.Up * load) + low:Cross(side * sidePush)
		else
			wheel.Across = 0
			wheel.Slip = 0
			wheel.Sliding = 0
		end

		-- The wheel's own turning, solved with the tyre's answer in it: stiff tyres would shake it to pieces otherwise.
		local ease = 1 + step / WHEEL_INERTIA * RADIUS * RADIUS * stiff
		wheel.Freedom = 1 / (WHEEL_INERTIA * ease)
		local spun = (wheel.Turning + step / WHEEL_INERTIA * (pull + RADIUS * stiff * along)) / ease
		local held = brake * step * wheel.Freedom
		if math.abs(spun) <= held then
			spun = 0
		else
			spun -= math.sign(spun) * held
		end
		if brake > 0 and not locks and load > 0 and math.abs(along) > 2 then
			-- A good foot: the pedal is held where the tyres stop best and still steer.
			local least = math.abs(along) * (1 - tyre.SlipAlong * 0.95) / RADIUS
			if math.abs(spun) < least then
				spun = math.sign(along) * math.min(least, math.max(math.abs(wheel.Turning), math.abs(spun)))
			end
		end
		wheel.Turning = spun
		if load > 0 then
			local pushAlong = stiff * (spun * RADIUS - along)
			pushAlong = math.clamp(pushAlong, -most, most)
			pushAlong -= load * tyre.Roll * math.clamp(along, -1, 1)
			wheel.Along = pushAlong
			wheel.Spinning = math.max(0, (spun * RADIUS - along) / (denominator * tyre.SlipAlong))
			local arm = wheel.Contact - self.Position + plane.Up * PITCH_CENTRE
			force += aim * pushAlong
			torque += arm:Cross(aim * pushAlong)
		else
			wheel.Along = 0
			wheel.Spinning = 0
		end
		wheel.Turned += spun * step
	end

	self.Shaken = math.max(0, self.Shaken - step)
	local power = if drive > 0 then math.clamp((math.max(wheels[3].Spinning, wheels[4].Spinning) - 1) / 1.5, 0, 1) else 0
	-- Not on the way out of a drift: there the rear wheels first have to hold again.
	self.Power += math.clamp((if self.Loose > 0 then 0 else power) - self.Power, -step / POWER_FADES, step / 0.05)
	if fast > 3 and self.Speed > 2 and up.Y > 0.6 then
		torque += up * Help(self, force, torque:Dot(up), up)
	end

	-- A rally car that is thrown over is no fun: from a steep lean it is pushed back upright, not so strongly that a bank
	-- can not lay it down.
	local lean = up:Cross(planes[2].Up + planes[3].Up) / 2
	if up.Y > 0.1 and lean.Magnitude > 0.35 then
		torque += lean * 26000 - (self.Spin - up * self.Spin:Dot(up)) * 2200
	end

	-- The shell on the ground, when it leans far or a bump is deeper than the springs.
	local low = self.Position - up * CENTRE.Y
	if up.Y < 0.8 or (low - planes[1].At):Dot(planes[1].Up) < 0.05 or (low - planes[4].At):Dot(planes[4].Up) < 0.05 then
		for _, point in SHELL do
			local arm = turn:VectorToWorldSpace(point - CENTRE)
			local at = self.Position + arm
			local plane = planes[(if point.Z <= 0 then 1 else 3) + (if point.X > 0 then 1 else 0)]
			local deep = (plane.At - at):Dot(plane.Up)
			if deep > 0 and deep < 1.5 then
				local speed = self.Velocity + self.Spin:Cross(arm)
				local into = speed:Dot(plane.Up)
				local press = math.max(0, 70000 * math.min(deep, 0.3) - 7000 * into)
				local slide = speed - plane.Up * into
				local rub = plane.Up * press
				if slide.Magnitude > 0.05 then
					rub -= slide.Unit * press * 0.45 * math.min(1, slide.Magnitude)
				end
				force += rub
				torque += arm:Cross(rub)
			end
		end
	end

	local before = self.Velocity
	self.Velocity += force * (step / MASS)
	if self.Owed > 0 then
		local taken = math.min(self.Owed, self.Owing * step)
		self.Velocity *= 1 - math.min(taken / math.max(self.Velocity.Magnitude, 0.1), 1)
		local turned = self.Twist * taken / self.Owed
		self.Twist -= turned
		self.Owed -= taken
		-- No faster round than by a tree that stands, unless it turned faster before.
		local most = math.max(HIT_SPIN, math.abs(self.Spin.Y))
		self.Spin = Vector3.new(self.Spin.X, math.clamp(self.Spin.Y + turned, -most, most), self.Spin.Z)
	end
	local bodyTorque = turn:VectorToObjectSpace(torque)
	self.Spin += turn:VectorToWorldSpace(bodyTorque / INERTIA) * step
	self.Spin *= 1 - 0.12 * step
	self.Acceleration += ((self.Velocity - before) / step - self.Acceleration) * math.min(1, step / 0.03)

	-- Tyres creep down a slope however hard they are braked. A car that has stopped stays.
	local still = self.Velocity.Magnitude < 0.12 and self.Spin.Magnitude < 0.12
	self.Standing = still and self.Throttle == 0 and (self.Brake > 0 or self.Handbrake) and up.Y > 0.7
	if self.Standing then
		self.Velocity = Vector3.new(0, self.Velocity.Y, 0)
		self.Spin = Vector3.new(self.Spin.X, 0, self.Spin.Z)
	end
	self.Position += self.Velocity * step
	local rate = self.Spin.Magnitude
	if rate > 1e-6 then
		self.Turn = CFrame.fromAxisAngle(self.Spin / rate, rate * step) * turn
	end
end

-- Moves the car on by one tick.
function Vehicle.Step(self: Vehicle, input: Input, seconds: number)
	if input.Handbrake and not self.Handbrake then
		self.Yank = THROWN
	end
	self.Handbrake, self.Asked = input.Handbrake, input.Steer
	table.clear(self.Broke)
	self.Turn = self.Turn:Orthonormalize()

	-- The pedals mean the way the car should go: the brake becomes the throttle of reverse once it has stopped.
	local box = self.Box
	local speed = self.Velocity:Dot(self.Turn.LookVector)
	if box.Gear > 0 and input.Brake > 0.1 and input.Throttle == 0 and speed < 0.4 then
		box:Into(-1)
	elseif box.Gear < 0 and input.Throttle > 0.05 and speed > -0.6 then
		box:Into(1)
	end
	if box.Gear < 0 then
		self.Throttle, self.Brake = input.Brake, input.Throttle
	else
		self.Throttle, self.Brake = input.Throttle, input.Brake
	end
	-- Nobody at the pedals of a car at rest: it stays where it is.
	if self.Throttle == 0 and self.Brake == 0 and math.abs(speed) < 0.6 then
		self.Brake = 0.4
	end

	local spun = 0
	for _, wheel in self.Wheels do
		spun = math.max(spun, wheel.Turning)
	end
	box:Choose(seconds, speed / RADIUS, self.Throttle, self.Brake, self.Loose > 0 or self.Handbrake, spun)

	-- The ground once for each wheel and tick, where the wheel will be half way through it.
	local planes = {}
	local lead = self.Velocity * (seconds / 2)
	for index, wheel in self.Wheels do
		local at = self.Position + self.Turn:VectorToWorldSpace(wheel.Mount) + lead
		local height, normal, surface, water = self.Ground(at.X, at.Z)
		local tyre = TYRES[surface]
		local rough = tyre.Rough
			* (math.noise(at.X * 1.1, 4.5, at.Z * 1.1) + 0.7 * math.noise(at.X * 0.31, 9.5, at.Z * 0.31))
		wheel.Surface = surface
		planes[index] = { At = Vector3.new(at.X, height + rough, at.Z), Up = normal, Tyre = tyre, Water = water or 0 }
	end

	local steps = math.max(1, math.ceil(seconds * STEPS_A_SECOND - 0.01))
	local step = seconds / steps
	for _ = 1, steps do
		Button(self, step)
		SteerTo(self, input.Steer, step)
		SmallStep(self, planes, step)
		Collide(self)
		local flat = self.Turn:VectorToObjectSpace(self.Velocity)
		self.Speed = -flat.Z
		local pace = math.sqrt(flat.X * flat.X + flat.Z * flat.Z)
		-- Positive when the car goes to the right of where it points, as in a slide out of a left bend.
		self.Drift = if pace > 1.5 and box.Gear >= 0 then math.atan2(flat.X, -flat.Z) * math.min(1, (pace - 1.5) / 2) else 0
	end
end

Vehicle.FullLock = FULL_LOCK

return Vehicle
