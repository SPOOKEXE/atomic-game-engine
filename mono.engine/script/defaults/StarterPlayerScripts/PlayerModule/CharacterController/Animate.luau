--!strict
-- The default animation controller: committed state and speed in, track
-- weights out, through the `AnimationGraph` library and the `Animations` set.
local AnimationGraph = require(script.Parent.Parent.AnimationGraph)
local Animations = require(script.Parent.Parent.Animations)

local Animate = {}

local graph = AnimationGraph.new(Animations)

-- Updates one character's tracks from its committed state.
function Animate.Step(ctx: any)
	AnimationGraph.Evaluate(graph, ctx)
end

return Animate
