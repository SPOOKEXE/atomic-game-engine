--!strict
-- A small library for turning character state into animation track weights.
-- `CharacterController.Animate` builds one graph over the default clip set.
local AnimationGraph = {}

export type Graph = {
	Clips: { [string]: string },
}

-- A graph over a set of clips, keyed by state name.
function AnimationGraph.new(clips: { [string]: string }): Graph
	return { Clips = clips }
end

-- Sets track weights for one character from the graph.
function AnimationGraph.Evaluate(_graph: Graph, _ctx: any) end

return AnimationGraph
