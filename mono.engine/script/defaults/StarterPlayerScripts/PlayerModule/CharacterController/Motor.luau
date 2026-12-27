--!strict
-- Movement policy: how fast a character walks, accelerates, brakes, jumps,
-- falls, turns and climbs. `CharacterController.Step` calls `Motor.Step(ctx)`
-- once per character per fixed tick, on the authority and on the predicting
-- client, then hands its two answers to `States`.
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
--   * `Motor.Step` returns `jumped, climbing`, which the default `States`
--     reads. A replacement returns the same two booleans or changes `States`
--     to match.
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

-- The fastest turn toward the facing, in radians per second. Resolves a
-- reversal in a sixth of a second.
Motor.TurnSpeed = 18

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

-- Moves one character for one tick. Returns whether it jumped and whether it
-- is climbing a Climbable surface.
function Motor.Step(ctx: any): (boolean, boolean)
	local humanoid = ctx.Humanoid
	local dt: number = ctx.DeltaTime
	local state: string = ctx.State
	local inert = state == "Dead" or state == "Physics" or humanoid.Health <= 0
	local intent = ctx.Intent
	local move: Vector3 = if inert then Vector3.zero else intent.MoveDirection
	move = Vector3.new(move.X, 0, move.Z)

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

	local hits = ctx:Move(Vector3.new(horizontal.X, vertical, horizontal.Z) + ctx.ExternalVelocity + ctx.RootMotion)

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

	-- Facing: the intent's when it names one (shift lock, first person), the
	-- walk when AutoRotate, otherwise unchanged; root motion turns on top.
	local facing: Vector3 = intent.FacingDirection
	local wanted: Vector3? = nil
	if not inert and facing.Magnitude > 0 then
		wanted = facing
	elseif not inert and humanoid.AutoRotate and move.Magnitude > 0 then
		wanted = move
	end
	local current = yawOf(ctx.CFrame.LookVector)
	local yaw = current
	if wanted ~= nil then
		local turn = shortestTurn(current, yawOf(wanted))
		if ctx.Tier == "Full" then
			local limit = Motor.TurnSpeed * dt
			turn = math.clamp(turn, -limit, limit)
		end
		yaw += turn
	end
	yaw += ctx.RootMotionYaw * dt
	if yaw ~= current then
		ctx:Face(Vector3.new(-math.sin(yaw), 0, -math.cos(yaw)))
	end

	return jumped, climbing
end

return Motor
