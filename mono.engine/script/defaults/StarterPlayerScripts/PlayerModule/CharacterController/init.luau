--!strict
-- The default character controller. The engine binds the module that
-- `StarterPlayer.CharacterController` names: it calls `Step(ctx)` once per
-- character every fixed tick on the authority and on the predicting client,
-- and `Animate(ctx)` after the step's commit. A replacement module returns
-- the same two functions.
local Motor = require(script.Motor)
local States = require(script.States)
local Animate = require(script.Animate)

return {
	-- Movement, then the state that follows from it.
	Step = function(ctx: any)
		Motor.Step(ctx)
		States.Step(ctx)
	end,

	-- Track weights and speeds from the committed state.
	Animate = Animate.Step,
}
