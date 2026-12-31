--!strict
-- The default character controller. The engine binds the module that
-- `StarterPlayer.CharacterController` names: it calls `Step(ctx)` once per
-- character on its tier's ticks on the authority (every tick at Full, see
-- ctx.Tier) and on the predicting client, and `Animate(ctx)` on the authority
-- after the step's commit and on the predicting client after its newest
-- predicted step (ctx.Predicting). A replacement module returns the same two
-- functions. With the property nil, characters only fall: no walking,
-- jumping, turning or state change.
--
-- `ctx` during Step (read-only; methods stage, the engine commits after):
--   CFrame, Velocity, Grounded, GroundNormal  pose and motion, updated by Move
--                      (in the air GroundNormal is the steep face it slides down)
--   ExternalVelocity   knockback, already decayed
--   Intent             { MoveDirection, FacingDirection, Jump }
--   State, Previous, StateElapsed, Requests (array), Disabled (set)
--   Water              nil on dry land and for a humanoid with CanSwim off, else
--                      { Height, Depth, Velocity, Normal, HalfHeight, Radius }:
--                      metres of water over the middle of the capsule (less than
--                      zero: the middle is out of it), metres from the surface to
--                      the bed, how the water moves, which way its surface faces,
--                      waves included, and the size of the capsule
--   Humanoid           tuning: WalkSpeed, SwimSpeed, JumpPower, JumpHeight, UseJumpPower,
--                      AutoRotate, StepHeight, MaxSlopeAngle,
--                      GroundSnapDistance, HipHeight, Health, MaxHealth
--   DeltaTime, Predicting, Tier, Gravity, RootMotion, RootMotionYaw
--   Upright            turns a direction of ctx into the world's
-- Every direction and velocity in ctx, and every one given to its methods, has
-- +Y as the character's own up. On a planet, or on a wall under a
-- GravityController, the engine turns them, so a Step that treats Y as height
-- works everywhere. To cast a ray, use ctx.CFrame.Position (the true place) and
-- ctx.Upright:VectorToWorldSpace(direction).
--   ctx:Move(velocity) -> hits   ctx:SetState(name)   ctx:Face(direction)
-- Step must be a pure function of ctx: it is replayed for prediction.
local Motor = require(script.Motor)
local States = require(script.States)
local Animate = require(script.Animate)

return {
	-- Movement, then the state that follows from it.
	Step = function(ctx: any)
		local jumped, climbing, swimming = Motor.Step(ctx)
		States.Step(ctx, jumped, climbing, swimming)
	end,

	-- Track weights and speeds from the committed or predicted state.
	Animate = Animate.Step,
}
