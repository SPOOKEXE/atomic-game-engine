--!strict
-- AnimationGraph: data-driven animation graphs over persistent AnimationTracks.
--
-- A graph is a tree of plain node tables built with the constructors below.
-- `Compile` turns it into an immutable plan once (shared by every character),
-- `New` binds a plan to one Animator and loads one track per clip binding,
-- and `Update` evaluates the plan against a parameter table each tick. The
-- graph owns no playback: it only calls Play, Stop, AdjustWeight and
-- AdjustSpeed on the tracks it loaded, and only when a value changed, so a
-- steady character makes no calls at all.
--
--   local AnimationGraph = require(PlayerModule.AnimationGraph)
--   local G = AnimationGraph
--   local plan = G.Compile(G.Output({
--       G.StateMachine({
--           Initial = "Idle",
--           States = {
--               Idle = G.Clip("Idle", { Looped = true }),
--               Move = G.BlendSpace1D("Speed", {
--                   { Value = 6, Node = G.Clip("Walk", { Looped = true, SpeedParameter = "Speed", ReferenceSpeed = 8 }) },
--                   { Value = 14, Node = G.Clip("Run", { Looped = true, SpeedParameter = "Speed", ReferenceSpeed = 16 }) },
--               }, { SyncGroup = "Locomotion" }),
--           },
--           Transitions = {
--               { From = "*", To = "Move", When = { Parameter = "Speed", Above = 0.5 }, Duration = 0.2 },
--               { From = "Move", To = "Idle", When = { Parameter = "Speed", Below = 0.5 }, Duration = 0.2 },
--           },
--       }),
--       G.Layer({ Child = G.Slot("Action"), Mask = { "Torso", "Head", "LeftShoulder", "RightShoulder" }, Priority = "Action" }),
--   }), clips)                                  -- clips: { [string]: Animation }
--   local runtime = G.New(plan, animator)       -- per character
--   G.Update(runtime, { Speed = 12 }, dt)       -- per tick
--
-- Nodes:
--   Clip(name, options)            one track: Looped, Speed, SpeedParameter / ReferenceSpeed
--                                  (rate = parameter / reference), SyncGroup, Priority
--   BlendSpace1D(param, points)    linear weights between the two points around the
--                                  parameter, clamped at the ends; weights sum to 1
--   StateMachine(definition)       one active state; ordered transitions, first match
--                                  wins, "*" matches any source, at most one transition
--                                  per machine per tick, Duration is the crossfade, a
--                                  transition with Interruptible = false blocks others
--                                  until its Duration has passed
--   Layer(definition)              child restricted to a bone Mask at a Priority,
--                                  Additive or override, scaled by Weight or WeightParameter
--   Slot(name)                     where game code plays actions with PlayAction
--   Empty()                        contributes nothing; every track under it fades out
--   Output(layers)                 the root: the first layer is the base, the rest stack
--
-- Conditions are tables whose present fields must all hold: Parameter with Equals,
-- NotEquals, Above or Below; AfterTime (seconds in the source state); And (more
-- conditions); Test (a function of parameters and time in state).
--
-- Per-character state (`Runtime`) is a few small arrays; the plan is frozen and
-- shared. Marker events reach game code through `ConnectMarker`, which connects a
-- handler to every loaded track's GetMarkerReachedSignal.
local AnimationGraph = {}

-- Track changes smaller than this are not sent.
local WEIGHT_EPSILON = 0.01
local SPEED_EPSILON = 0.02
-- Fade for weight changes no transition asked for (blend parameter motion).
local BLEND_FADE = 0.1
-- Clip rate limits for speed-matched clips.
local MINIMUM_RATE = 0.25
local MAXIMUM_RATE = 2.5

export type Parameters = { [string]: any }

export type Condition = {
	Parameter: string?,
	Equals: any?,
	NotEquals: any?,
	Above: number?,
	Below: number?,
	AfterTime: number?,
	And: { Condition }?,
	Test: ((Parameters, number) -> boolean)?,
}

export type Transition = {
	From: string,
	To: string,
	When: Condition,
	Duration: number?,
	Interruptible: boolean?,
}

export type BlendPoint = {
	Value: number,
	Node: Node,
}

export type ClipOptions = {
	Looped: boolean?,
	Speed: number?,
	SpeedParameter: string?,
	ReferenceSpeed: number?,
	SyncGroup: string?,
	Priority: string?,
}

export type StateMachineDefinition = {
	Initial: string,
	States: { [string]: Node },
	Transitions: { Transition }?,
}

export type LayerDefinition = {
	Child: Node,
	Mask: { string }?,
	MaskDescendants: boolean?,
	Additive: boolean?,
	Priority: string?,
	Weight: number?,
	WeightParameter: string?,
}

export type Node = {
	Kind: "Clip" | "BlendSpace1D" | "StateMachine" | "Layer" | "Slot" | "Empty" | "Output",
	Name: string?,
	Options: ClipOptions?,
	Parameter: string?,
	Points: { BlendPoint }?,
	SyncGroup: string?,
	Machine: StateMachineDefinition?,
	Layer: LayerDefinition?,
	Layers: { Node }?,
}

-- One track the plan loads per character.
type Binding = {
	Clip: string,
	Animation: Instance,
	Looped: boolean,
	Priority: string,
	Mask: { string }?,
	MaskDescendants: boolean,
	Additive: boolean,
	SyncGroup: string?,
}

-- A node after compilation: children compiled, clips numbered.
type Compiled = {
	Kind: string,
	Binding: number,
	Speed: number,
	SpeedParameter: string?,
	ReferenceSpeed: number,
	Parameter: string?,
	Values: { number },
	Children: { Compiled },
	Machine: number,
	Initial: string,
	States: { [string]: Compiled },
	StateBindings: { [string]: { number } },
	Transitions: { Transition },
	Weight: number,
	WeightParameter: string?,
	Slot: string?,
}

export type Plan = {
	Bindings: { Binding },
	Root: Compiled,
	Machines: { Compiled },
	Slots: { [string]: LayerDefinition },
}

type MachineState = {
	Current: string,
	Elapsed: number,
	Locked: number,
}

type Action = {
	Animation: Instance,
	Track: AnimationTrack,
}

export type Runtime = {
	Plan: Plan,
	Animator: Instance,
	Tracks: { AnimationTrack },
	Applied: { number },
	AppliedSpeed: { number },
	Desired: { number },
	Fades: { number },
	Speeds: { number },
	Machines: { MachineState },
	Actions: { [string]: { Action } },
	Calls: number,
}

-- Constructors. Each returns a plain node table; graphs are data.

function AnimationGraph.Clip(name: string, options: ClipOptions?): Node
	return { Kind = "Clip", Name = name, Options = options or {} }
end

function AnimationGraph.BlendSpace1D(parameter: string, points: { BlendPoint }, options: { SyncGroup: string? }?): Node
	return { Kind = "BlendSpace1D", Parameter = parameter, Points = points, SyncGroup = options and options.SyncGroup }
end

function AnimationGraph.StateMachine(definition: StateMachineDefinition): Node
	return { Kind = "StateMachine", Machine = definition }
end

function AnimationGraph.Layer(definition: LayerDefinition): Node
	return { Kind = "Layer", Layer = definition }
end

function AnimationGraph.Slot(name: string): Node
	return { Kind = "Slot", Name = name }
end

function AnimationGraph.Empty(): Node
	return { Kind = "Empty" }
end

function AnimationGraph.Output(layers: { Node }): Node
	return { Kind = "Output", Layers = layers }
end

-- Compilation.

type Context = {
	Plan: Plan,
	Clips: { [string]: Instance },
	Layer: LayerDefinition?,
	SyncGroup: string?,
}

local function blank(kind: string): Compiled
	return {
		Kind = kind,
		Binding = 0,
		Speed = 1,
		SpeedParameter = nil,
		ReferenceSpeed = 1,
		Parameter = nil,
		Values = {},
		Children = {},
		Machine = 0,
		Initial = "",
		States = {},
		StateBindings = {},
		Transitions = {},
		Weight = 1,
		WeightParameter = nil,
		Slot = nil,
	}
end

local function compileNode(node: Node, context: Context): Compiled
	local kind = node.Kind
	local out = blank(kind)
	if kind == "Clip" then
		local name = node.Name :: string
		local animation = context.Clips[name]
		assert(animation ~= nil, `AnimationGraph: no clip named '{name}'`)
		local options: ClipOptions = node.Options or {}
		local layer = context.Layer
		local binding: Binding = {
			Clip = name,
			Animation = animation,
			Looped = options.Looped == true,
			Priority = options.Priority or (layer and layer.Priority) or "Core",
			Mask = layer and layer.Mask,
			MaskDescendants = layer ~= nil and layer.MaskDescendants == true,
			Additive = layer ~= nil and layer.Additive == true,
			SyncGroup = options.SyncGroup or context.SyncGroup,
		}
		table.insert(context.Plan.Bindings, binding)
		out.Binding = #context.Plan.Bindings
		out.Speed = options.Speed or 1
		out.SpeedParameter = options.SpeedParameter
		out.ReferenceSpeed = options.ReferenceSpeed or 1
		assert(out.ReferenceSpeed > 0, "AnimationGraph: ReferenceSpeed must be positive")
	elseif kind == "BlendSpace1D" then
		local points = node.Points :: { BlendPoint }
		assert(#points > 0, "AnimationGraph: a BlendSpace1D needs at least one point")
		out.Parameter = node.Parameter
		local outer = context.SyncGroup
		context.SyncGroup = node.SyncGroup or outer
		local previous = -math.huge
		for _, point in points do
			assert(point.Value > previous, "AnimationGraph: BlendSpace1D points must ascend")
			previous = point.Value
			table.insert(out.Values, point.Value)
			table.insert(out.Children, compileNode(point.Node, context))
		end
		context.SyncGroup = outer
	elseif kind == "StateMachine" then
		local machine = node.Machine :: StateMachineDefinition
		assert(machine.States[machine.Initial] ~= nil, "AnimationGraph: the Initial state is not a state")
		table.insert(context.Plan.Machines, out)
		out.Machine = #context.Plan.Machines
		out.Initial = machine.Initial
		-- Sorted, so binding order does not depend on table iteration order.
		local names = {}
		for name in machine.States do
			table.insert(names, name)
		end
		table.sort(names)
		for _, name in names do
			local first = #context.Plan.Bindings + 1
			out.States[name] = compileNode(machine.States[name], context)
			local owned = {}
			for index = first, #context.Plan.Bindings do
				table.insert(owned, index)
			end
			out.StateBindings[name] = owned
		end
		for _, transition in machine.Transitions or {} do
			assert(
				transition.From == "*" or machine.States[transition.From] ~= nil,
				`AnimationGraph: transition from unknown state '{transition.From}'`
			)
			assert(machine.States[transition.To] ~= nil, `AnimationGraph: transition to unknown state '{transition.To}'`)
			table.insert(out.Transitions, transition)
		end
	elseif kind == "Layer" then
		local layer = node.Layer :: LayerDefinition
		local outer = context.Layer
		context.Layer = layer
		out.Weight = layer.Weight or 1
		out.WeightParameter = layer.WeightParameter
		table.insert(out.Children, compileNode(layer.Child, context))
		context.Layer = outer
	elseif kind == "Slot" then
		local name = node.Name :: string
		assert(context.Plan.Slots[name] == nil, `AnimationGraph: slot '{name}' appears twice`)
		context.Plan.Slots[name] = context.Layer or { Child = node }
		out.Slot = name
	elseif kind == "Output" then
		for _, layer in node.Layers or {} do
			table.insert(out.Children, compileNode(layer, context))
		end
	else
		assert(kind == "Empty", `AnimationGraph: unknown node kind '{kind}'`)
	end
	return out
end

-- Freezes a table without narrowing its static type.
local function seal(value: any)
	table.freeze(value)
end

local function freeze(node: Compiled)
	for _, child in node.Children do
		freeze(child)
	end
	for _, child in node.States do
		freeze(child)
	end
	seal(node)
end

-- Compiles a graph once. `clips` maps the clip names the graph uses to
-- Animation instances. The plan is frozen and may be shared by any number of
-- characters.
function AnimationGraph.Compile(root: Node, clips: { [string]: Instance }): Plan
	local plan: Plan = { Bindings = {}, Root = blank("Empty"), Machines = {}, Slots = {} }
	plan.Root = compileNode(root, { Plan = plan, Clips = clips, Layer = nil, SyncGroup = nil })
	freeze(plan.Root)
	for _, binding in plan.Bindings do
		seal(binding)
	end
	seal(plan.Bindings)
	seal(plan.Machines)
	seal(plan.Slots)
	seal(plan)
	return plan
end

-- Runtime.

local function configure(track: AnimationTrack, looped: boolean, priority: string, layer: LayerDefinition?, syncGroup: string?)
	track.Looped = looped
	track.Priority = (Enum.AnimationPriority :: any)[priority]
	if layer ~= nil then
		if layer.Additive then
			track.BlendMode = Enum.AnimationBlendMode.Additive
		end
		if layer.Mask ~= nil then
			track:SetMask(layer.Mask, layer.MaskDescendants == true)
		end
	end
	if syncGroup ~= nil then
		track.SyncGroup = syncGroup
	end
end

-- Binds a plan to one Animator: loads one track per clip binding, now and
-- never again. The returned table is the character's whole graph state.
function AnimationGraph.New(plan: Plan, animator: Instance): Runtime
	local runtime: Runtime = {
		Plan = plan,
		Animator = animator,
		Tracks = {},
		Applied = {},
		AppliedSpeed = {},
		Desired = {},
		Fades = {},
		Speeds = {},
		Machines = {},
		Actions = {},
		Calls = 0,
	}
	for index, binding in plan.Bindings do
		local track = (animator:LoadAnimation(binding.Animation) :: any) :: AnimationTrack
		local layer: LayerDefinition? = nil
		if binding.Mask ~= nil or binding.Additive then
			local masked: LayerDefinition = {
				Child = AnimationGraph.Empty(),
				Mask = binding.Mask,
				MaskDescendants = binding.MaskDescendants,
				Additive = binding.Additive,
			}
			layer = masked
		end
		configure(track, binding.Looped, binding.Priority, layer, binding.SyncGroup)
		runtime.Tracks[index] = track
		runtime.Applied[index] = 0
		runtime.AppliedSpeed[index] = 1
		runtime.Desired[index] = 0
		runtime.Fades[index] = BLEND_FADE
		runtime.Speeds[index] = 1
	end
	for index, machine in plan.Machines do
		runtime.Machines[index] = { Current = machine.Initial, Elapsed = 0, Locked = 0 }
	end
	return runtime
end

local function holds(condition: Condition, parameters: Parameters, elapsed: number): boolean
	if condition.Parameter ~= nil then
		local value = parameters[condition.Parameter]
		if condition.Equals ~= nil and value ~= condition.Equals then
			return false
		end
		if condition.NotEquals ~= nil and value == condition.NotEquals then
			return false
		end
		if condition.Above ~= nil and not (type(value) == "number" and value > condition.Above) then
			return false
		end
		if condition.Below ~= nil and not (type(value) == "number" and value < condition.Below) then
			return false
		end
	end
	if condition.AfterTime ~= nil and elapsed < condition.AfterTime then
		return false
	end
	if condition.Test ~= nil and not condition.Test(parameters, elapsed) then
		return false
	end
	for _, more in condition.And or {} do
		if not holds(more, parameters, elapsed) then
			return false
		end
	end
	return true
end

-- Advances one machine by one tick and takes at most one transition.
-- Returns the transition taken, if any.
local function stepMachine(node: Compiled, state: MachineState, parameters: Parameters, deltaTime: number): Transition?
	state.Elapsed += deltaTime
	state.Locked = math.max(state.Locked - deltaTime, 0)
	if state.Locked > 0 then
		return nil
	end
	for _, transition in node.Transitions do
		if (transition.From == "*" or transition.From == state.Current) and transition.To ~= state.Current then
			if holds(transition.When, parameters, state.Elapsed) then
				state.Current = transition.To
				state.Elapsed = 0
				if transition.Interruptible == false then
					state.Locked = transition.Duration or 0
				end
				return transition
			end
		end
	end
	return nil
end

local function evaluate(
	runtime: Runtime,
	node: Compiled,
	weight: number,
	fade: number,
	parameters: Parameters,
	deltaTime: number
)
	if weight <= 0 then
		return
	end
	local kind = node.Kind
	if kind == "Clip" then
		local index = node.Binding
		runtime.Desired[index] += weight
		runtime.Fades[index] = math.max(runtime.Fades[index], fade)
		local speed = node.Speed
		if node.SpeedParameter ~= nil then
			local value = parameters[node.SpeedParameter]
			local rate = if type(value) == "number" then value / node.ReferenceSpeed else 1
			speed = math.clamp(rate, MINIMUM_RATE, MAXIMUM_RATE) * node.Speed
		end
		runtime.Speeds[index] = speed
	elseif kind == "BlendSpace1D" then
		local values = node.Values
		local raw = parameters[node.Parameter :: string]
		local value = if type(raw) == "number" then raw else values[1]
		local count = #values
		if count == 1 or value <= values[1] then
			evaluate(runtime, node.Children[1], weight, fade, parameters, deltaTime)
		elseif value >= values[count] then
			evaluate(runtime, node.Children[count], weight, fade, parameters, deltaTime)
		else
			for index = 1, count - 1 do
				local low, high = values[index], values[index + 1]
				if value <= high then
					local alpha = (value - low) / (high - low)
					evaluate(runtime, node.Children[index], weight * (1 - alpha), fade, parameters, deltaTime)
					evaluate(runtime, node.Children[index + 1], weight * alpha, fade, parameters, deltaTime)
					break
				end
			end
		end
	elseif kind == "StateMachine" then
		local state = runtime.Machines[node.Machine]
		local previous = state.Current
		local taken = stepMachine(node, state, parameters, deltaTime)
		local stateFade = fade
		if taken ~= nil then
			stateFade = math.max(fade, taken.Duration or 0)
			for _, index in node.StateBindings[previous] do
				runtime.Fades[index] = math.max(runtime.Fades[index], stateFade)
			end
		end
		evaluate(runtime, node.States[state.Current], weight, stateFade, parameters, deltaTime)
	elseif kind == "Layer" then
		local scale = node.Weight
		if node.WeightParameter ~= nil then
			local value = parameters[node.WeightParameter]
			scale = if type(value) == "number" then math.clamp(value, 0, 1) else 0
		end
		evaluate(runtime, node.Children[1], weight * scale, fade, parameters, deltaTime)
	elseif kind == "Output" then
		local children = node.Children
		-- A coarse tier evaluates the base layer only.
		local last = if parameters.Tier == "Coarse" then math.min(#children, 1) else #children
		for index = 1, last do
			evaluate(runtime, children[index], weight, fade, parameters, deltaTime)
		end
	end
end

-- Sends the evaluated weights and speeds to the tracks that changed.
local function apply(runtime: Runtime)
	for index, track in runtime.Tracks do
		local target = math.clamp(runtime.Desired[index], 0, 1)
		if target < WEIGHT_EPSILON then
			target = 0
		end
		local applied = runtime.Applied[index]
		local fade = runtime.Fades[index]
		local speed = runtime.Speeds[index]
		if target == 0 then
			if applied > 0 then
				track:Stop(fade)
				runtime.Applied[index] = 0
				runtime.Calls += 1
			end
		elseif applied == 0 then
			track:Play(fade, target, speed)
			runtime.Applied[index] = target
			runtime.AppliedSpeed[index] = speed
			runtime.Calls += 1
		else
			if math.abs(target - applied) > WEIGHT_EPSILON then
				track:AdjustWeight(target, fade)
				runtime.Applied[index] = target
				runtime.Calls += 1
			end
			if math.abs(speed - runtime.AppliedSpeed[index]) > SPEED_EPSILON then
				track:AdjustSpeed(speed)
				runtime.AppliedSpeed[index] = speed
				runtime.Calls += 1
			end
		end
	end
end

-- Evaluates the plan for one character and updates its tracks. Returns how
-- many track calls it made, which is zero for a character whose parameters
-- did not change.
function AnimationGraph.Update(runtime: Runtime, parameters: Parameters, deltaTime: number): number
	local before = runtime.Calls
	for index in runtime.Tracks do
		runtime.Desired[index] = 0
		runtime.Fades[index] = BLEND_FADE
	end
	evaluate(runtime, runtime.Plan.Root, 1, BLEND_FADE, parameters, deltaTime)
	apply(runtime)
	return runtime.Calls - before
end

-- Plays `animation` in a slot, on a track loaded once per slot and animation
-- and configured with the slot's layer (mask, priority, blend mode).
function AnimationGraph.PlayAction(runtime: Runtime, slot: string, animation: Instance, fade: number?, looped: boolean?): AnimationTrack
	local layer = runtime.Plan.Slots[slot]
	assert(layer ~= nil, `AnimationGraph: no slot named '{slot}'`)
	local actions = runtime.Actions[slot]
	if actions == nil then
		actions = {}
		runtime.Actions[slot] = actions
	end
	local track: AnimationTrack? = nil
	for _, action in actions do
		if action.Animation == animation then
			track = action.Track
		elseif action.Track.IsPlaying then
			action.Track:Stop(fade)
		end
	end
	if track == nil then
		local loaded = (runtime.Animator:LoadAnimation(animation) :: any) :: AnimationTrack
		configure(loaded, looped == true, layer.Priority or "Action", layer, nil)
		table.insert(actions, { Animation = animation, Track = loaded })
		track = loaded
	end
	local playing = track :: AnimationTrack
	playing.Looped = looped == true
	playing:Play(fade)
	return playing
end

-- Stops whatever plays in a slot.
function AnimationGraph.StopAction(runtime: Runtime, slot: string, fade: number?)
	for _, action in runtime.Actions[slot] or {} do
		if action.Track.IsPlaying then
			action.Track:Stop(fade)
		end
	end
end

-- Connects `handler(clip)` to the named marker on every track the graph
-- loaded. Markers fire from the authoritative track clock.
function AnimationGraph.ConnectMarker(runtime: Runtime, name: string, handler: (clip: string) -> ()): { RBXScriptConnection }
	local connections = {}
	for index, track in runtime.Tracks do
		local clip = runtime.Plan.Bindings[index].Clip
		table.insert(
			connections,
			track:GetMarkerReachedSignal(name):Connect(function()
				handler(clip)
			end)
		)
	end
	return connections
end

-- The active state of every machine (in compile order), the weight each clip
-- was given this tick, and how many tracks the graph holds.
function AnimationGraph.Describe(runtime: Runtime): { States: { string }, Weights: { [string]: number }, Tracks: number }
	local states = {}
	for _, state in runtime.Machines do
		table.insert(states, state.Current)
	end
	local weights: { [string]: number } = {}
	for index, binding in runtime.Plan.Bindings do
		weights[binding.Clip] = (weights[binding.Clip] or 0) + runtime.Applied[index]
	end
	return { States = states, Weights = weights, Tracks = #runtime.Tracks }
end

-- Stops and removes every track the graph loaded.
function AnimationGraph.Destroy(runtime: Runtime)
	for _, track in runtime.Tracks do
		track:Stop(0)
		track:Destroy()
	end
	for _, actions in runtime.Actions do
		for _, action in actions do
			action.Track:Destroy()
		end
	end
	table.clear(runtime.Tracks)
	table.clear(runtime.Actions)
end

return AnimationGraph
