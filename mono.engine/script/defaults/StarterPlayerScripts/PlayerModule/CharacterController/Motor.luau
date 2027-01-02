--!strict
-- Movement policy: how fast a character walks, accelerates, brakes, jumps,
-- falls, turns, climbs and swims. `CharacterController.Step` calls `Motor.Step(ctx)`
-- once per character per fixed tick, on the authority and on the predicting
-- client, then hands its three answers to `States`.
--
-- The engine moves the capsule: `ctx:Move(velocity)` sweeps it through the
-- world (slide, step up to `StepHeight`, slope limit, ground snap), so a fork
-- of this file keeps all of that. Everything here is a plain function of
-- `ctx`: no state between calls, no instance writes, no clock. Prediction
-- replays it many times for one input.
--
-- Customising:
--   * Tune the numbers below (`Motor.GroundAcceleration`, `Motor.TurnSpeed`,
--     ...) from this file; they are read every step.
--   * Edit `Motor.Step` or replace this module. It must call `ctx:Move` (once
--     is normal; a climb moves twice) and may call `ctx:Face`.
--   * `Motor.Step` returns `jumped, climbing, swimming`, which the default
--     `States` reads. A replacement returns the same booleans or changes
--     `States` to match.
local Motor = {}

-- Ground acceleration toward the walk, in metres per second squared. Roblox's
-- ground walk starts and stops at once, so the default is immediate; a finite
-- figure eases in.
Motor.GroundAcceleration = math.huge

-- Ground braking with no input, in metres per second squared. Immediate, as
-- above.
Motor.GroundDeceleration = math.huge

-- Acceleration toward the walk while airborne.
Motor.AirAcceleration = 30

-- The share of the pull that comes from the side on a body that is not upright yet, from which
-- on it falls along the pull and not along its own up.
Motor.LeastSlant = 0.02

-- The fastest turn toward the facing, in radians per second. Resolves a
-- reversal in a sixth of a second.
Motor.TurnSpeed = 18

-- Swimming. Heights are shares of the capsule's half height, counted from its middle, so a
-- body of another size swims alike.

-- Where the surface is on a body that floats.
Motor.FloatLine = 0.4
-- Water over this height makes a body swim, and it swims on until the water is under the
-- second one and there is ground below. One height for both would flicker in waves.
Motor.SwimEnter = 0.3
Motor.SwimLeave = 0.1

-- Acceleration toward the stroke, in metres per second squared, and what the water adds to it
-- per metre per second squared of the difference: a dive from a cliff ends in a few metres.
Motor.SwimAcceleration = 12
Motor.SwimDrag = 0.3

-- Metres per second a body that asks for nothing rises at under water.
Motor.Buoyancy = 1

-- Near the surface, a look less steep down than this swims along the surface: a camera behind
-- the shoulder always looks down a little. The sine of the angle.
Motor.DiveAngle = 0.5

-- A body that presses against an edge climbs it when its top is no higher over the water than
-- this share of the half height. Metres per second it climbs at.
Motor.LedgeHeight = 0.6
Motor.LedgeSpeed = 6

local function approach(current: Vector3, target: Vector3, step: number): Vector3
	local difference = target - current
	local distance = difference.Magnitude
	if distance <= step or distance <= 0 then
		return target
	end
	return current + difference.Unit * step
end

local function yawOf(direction: Vector3): number
	return math.atan2(-direction.X, -direction.Z)
end

local function shortestTurn(from: number, to: number): number
	local turn = (to - from) % (2 * math.pi)
	if turn > math.pi then
		turn -= 2 * math.pi
	end
	return turn
end

-- Whether the policy lets this character jump now.
function Motor.CanJump(ctx: any): boolean
	return ctx.Grounded == true and ctx.State ~= "Dead" and ctx.State ~= "Physics" and ctx.Disabled.Jumping ~= true
end

-- The vertical speed a jump leaves the ground at.
function Motor.JumpSpeed(ctx: any): number
	local humanoid = ctx.Humanoid
	if humanoid.UseJumpPower then
		return humanoid.JumpPower
	end
	return math.sqrt(2 * math.abs(ctx.Gravity.Y) * humanoid.JumpHeight)
end

-- Turns the body: toward the intent's facing when it names one (shift lock, first person),
-- toward the walk when AutoRotate, otherwise not. Root motion turns on top.
local function turn(ctx: any, move: Vector3, inert: boolean)
	local dt: number = ctx.DeltaTime
	local facing: Vector3 = ctx.Intent.FacingDirection
	local wanted: Vector3? = nil
	if not inert and facing.Magnitude > 0 then
		wanted = facing
	elseif not inert and ctx.Humanoid.AutoRotate and move.Magnitude > 0 then
		wanted = move
	end
	local current = yawOf(ctx.CFrame.LookVector)
	local yaw = current
	if wanted ~= nil then
		local left = shortestTurn(current, yawOf(wanted))
		if ctx.Tier == "Full" then
			local limit = Motor.TurnSpeed * dt
			left = math.clamp(left, -limit, limit)
		end
		yaw += left
	end
	yaw += ctx.RootMotionYaw * dt
	if yaw ~= current then
		ctx:Face(Vector3.new(-math.sin(yaw), 0, -math.cos(yaw)))
	end
end

-- Metres the feet are under the top of the edge that lies `way` of a body in the water, or nil
-- where there is none it could stand on, or one too high to pull itself up on.
local function edgeAbove(ctx: any, way: Vector3): number?
	local water = ctx.Water
	local half: number = water.HalfHeight
	-- Over the middle of the body, and it goes down as the body comes up.
	local top = water.Height + Motor.LedgeHeight * half
	if top <= -half then
		return nil
	end
	local up: Vector3 = ctx.Upright:VectorToWorldSpace(Vector3.yAxis)
	local over: Vector3 = ctx.Upright:VectorToWorldSpace(way) * (water.Radius * 1.5)
	-- From over its own head, which is in the way of no ray there.
	local eye = math.max(top, half * 1.05)
	local from = ctx.CFrame.Position + up * eye
	if workspace:Raycast(from, over) ~= nil then
		return nil
	end
	local hit = workspace:Raycast(from + over, up * -(eye + half))
	if hit == nil or eye - hit.Distance > top or hit.Normal:Dot(up) < math.cos(math.rad(ctx.Humanoid.MaxSlopeAngle)) then
		return nil
	end
	return eye + half - hit.Distance
end

-- Whether a body in the water swims rather than stands in it.
local function isAfloat(ctx: any): boolean
	local water = ctx.Water
	local height: number = water.Height
	if ctx.State ~= "Swimming" then
		return height > Motor.SwimEnter * water.HalfHeight
	end
	-- Off the ground it may hang out over a trough of the waves for a moment.
	local leave = Motor.SwimLeave * water.HalfHeight
	return height > (if ctx.Grounded then leave else -leave)
end

-- Whether a body is halfway out of the water, pulling itself over an edge.
local function isLeavingWater(ctx: any, move: Vector3): boolean
	if ctx.State ~= "Climbing" or move.Magnitude <= 0.1 then
		return false
	end
	local left = edgeAbove(ctx, move.Unit)
	return left ~= nil and left > -0.1 * ctx.Water.HalfHeight
end

-- One tick of a body in deep water, which has already been found to swim. Up is +Y, as in all of ctx.
-- Returns whether it climbs.
local function swim(ctx: any): boolean
	local water = ctx.Water
	local humanoid = ctx.Humanoid
	local dt: number = ctx.DeltaTime
	local speed: number = humanoid.SwimSpeed
	local move: Vector3 = ctx.Intent.MoveDirection
	local half: number = water.HalfHeight
	-- How far the body hangs under the place it floats at.
	local under: number = water.Height - Motor.FloatLine * half

	if under < Motor.SwimEnter * half and move.Y < 0 and move.Y > -Motor.DiveAngle * move.Magnitude then
		local level = Vector3.new(move.X, 0, move.Z)
		move = level.Unit * move.Magnitude
	end
	local wish = move * speed
	if ctx.Intent.Jump then
		wish = Vector3.new(wish.X, math.max(wish.Y, speed), wish.Z)
	end

	-- The water carries the body, and brakes what is faster than it.
	local flow: Vector3 = water.Velocity
	local velocity: Vector3 = ctx.Velocity
	local function toward(current: Vector3, target: Vector3): Vector3
		local lag = (target - current).Magnitude
		return approach(current, target, (Motor.SwimAcceleration + Motor.SwimDrag * lag * lag) * dt)
	end
	if wish.Y < 0 then
		velocity = toward(velocity, flow + wish)
	else
		local level = toward(Vector3.new(velocity.X, 0, velocity.Z), Vector3.new(flow.X + wish.X, 0, flow.Z + wish.Z))
		-- How fast the surface over one place rises, and what the body adds to that as it goes over the
		-- slopes of the waves. Deep down it follows neither.
		local slope: Vector3 = water.Normal
		local steepX, steepZ = 0, 0
		if slope.Y > 0.1 then
			steepX, steepZ = -slope.X / slope.Y, -slope.Z / slope.Y
		end
		local rises = flow.Y - flow.X * steepX - flow.Z * steepZ
		local follows = math.clamp(1 - under / half, 0, 1)
		local surface = (rises + level.X * steepX + level.Z * steepZ) * follows
		-- As fast to its line as it may be and still come to rest there. The water has already risen
		-- this tick, and the body not yet.
		local off = under - rises * follows * dt
		local gap = math.abs(off)
		local reach = math.min(gap * 8, math.sqrt(1.6 * Motor.SwimAcceleration * gap))
		local rise = if off > 0 then math.min(reach, math.max(wish.Y, Motor.Buoyancy)) else -reach
		local height = toward(Vector3.new(0, velocity.Y - surface, 0), Vector3.new(0, rise, 0)).Y + surface
		velocity = Vector3.new(level.X, height, level.Z)
	end

	local way = Vector3.new(move.X, 0, move.Z)
	local presses = way.Magnitude > 0.1
	if presses then
		way = way.Unit
	end
	-- It was on its way up an edge: on it goes until its feet are over it.
	if ctx.State == "Climbing" and presses then
		local left = edgeAbove(ctx, way)
		if left ~= nil and left > -0.1 * half then
			ctx:Move(way * speed + Vector3.new(0, math.min(Motor.LedgeSpeed, (left + 0.12 * half) / math.max(dt, 1e-3)), 0))
			return true
		end
	end

	local hits = ctx:Move(velocity + ctx.ExternalVelocity + ctx.RootMotion)
	if presses then
		for _, hit in hits do
			local pressing: number = -way:Dot(hit.Normal)
			if pressing > 0.3 and hit.Climbable then
				ctx:Move(Vector3.new(0, pressing * humanoid.WalkSpeed, 0))
				return true
			elseif pressing > 0.3 then
				local left = edgeAbove(ctx, way)
				return left ~= nil and left > 0
			end
		end
	end
	return false
end

-- Moves one character for one tick. Returns whether it jumped, whether it is climbing a
-- Climbable surface or out of the water over an edge, and whether it swims.
function Motor.Step(ctx: any): (boolean, boolean, boolean)
	local humanoid = ctx.Humanoid
	local dt: number = ctx.DeltaTime
	local state: string = ctx.State
	local inert = state == "Dead" or state == "Physics" or humanoid.Health <= 0
	local intent = ctx.Intent
	local move: Vector3 = if inert then Vector3.zero else intent.MoveDirection
	move = Vector3.new(move.X, 0, move.Z)

	-- Only near water is there any, so all others pay for one look.
	if ctx.Water ~= nil and not inert and not ctx.Disabled.Swimming then
		local afloat = isAfloat(ctx)
		if afloat or isLeavingWater(ctx, move) then
			local climbing = swim(ctx)
			turn(ctx, move, inert)
			return false, climbing, afloat
		end
	end

	local velocity: Vector3 = ctx.Velocity
	local horizontal = Vector3.new(velocity.X, 0, velocity.Z)
	local target = move * humanoid.WalkSpeed
	local rate = if ctx.Grounded
		then (if target.Magnitude > 0 then Motor.GroundAcceleration else Motor.GroundDeceleration)
		else Motor.AirAcceleration
	-- Too steep to stand on: it slides, and the walk steers across the slope and
	-- down it. Braking the slide or walking against it would hold the body there.
	local slope: Vector3 = ctx.GroundNormal
	local downhill = Vector3.new(slope.X, 0, slope.Z)
	if not ctx.Grounded and state ~= "Climbing" and downhill.Magnitude > 1e-3 then
		downhill = downhill.Unit
		local walk = target:Dot(downhill)
		target += downhill * (math.max(walk, horizontal:Dot(downhill), 0) - walk)
	end
	-- A step of no time still takes a jump, and an endless rate times no time is
	-- no number.
	horizontal = approach(horizontal, target, if dt > 0 then rate * dt else 0)

	local vertical = if ctx.Grounded then 0 else velocity.Y
	local jumped = false
	if intent.Jump and Motor.CanJump(ctx) then
		vertical = Motor.JumpSpeed(ctx)
		jumped = true
	end
	local wasClimbing = state == "Climbing"
	if not ctx.Grounded and not jumped and not wasClimbing then
		vertical += ctx.Gravity.Y * dt
	elseif wasClimbing then
		vertical = 0
	end

	local going = Vector3.new(horizontal.X, vertical, horizontal.Z)
	-- Nothing pulls a body aside that stands upright. One that falls through the middle of a round
	-- world is still turning over, and the air must not brake its fall as if that were a walk.
	local pull: Vector3 = ctx.Gravity
	if not ctx.Grounded and not wasClimbing and math.abs(pull.X) + math.abs(pull.Z) > Motor.LeastSlant * pull.Magnitude then
		local fall = pull.Unit * velocity:Dot(pull.Unit)
		going = approach(velocity - fall, target, rate * dt) + fall + pull * dt
	end

	local hits = ctx:Move(going + ctx.ExternalVelocity + ctx.RootMotion)

	-- Pushing into a Climbable surface climbs it at the pace the push has.
	local climbing = false
	if not inert and not jumped and move.Magnitude > 0 then
		for _, hit in hits do
			if hit.Climbable then
				local pressing = -move:Dot(hit.Normal) * humanoid.WalkSpeed
				if pressing > 0 then
					ctx:Move(Vector3.new(0, pressing, 0))
					climbing = true
					break
				end
			end
		end
	end

	turn(ctx, move, inert)

	return jumped, climbing, false
end

return Motor
