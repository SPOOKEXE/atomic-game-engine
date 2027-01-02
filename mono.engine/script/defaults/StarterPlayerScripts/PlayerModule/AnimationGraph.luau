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
--               Move = G.BlendSpace2D("MoveX", "MoveZ", {
--                   { X = 0, Y = 6, Node = G.Clip("Walk", { Looped = true, SpeedParameter = "Speed", ReferenceSpeed = 8 }) },
--                   { X = 6, Y = 0, Node = G.Clip("StrafeRight", { Looped = true, SpeedParameter = "Speed", ReferenceSpeed = 8 }) },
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
--   G.Update(runtime, { Speed = 12, MoveX = 0, MoveZ = 12 }, dt)   -- per tick
--
-- Nodes:
--   Clip(name, options)            one track: Looped, Speed, SpeedParameter / ReferenceSpeed
--                                  (rate = parameter / reference), SyncGroup, Priority
--   BlendSpace1D(param, points)    linear weights between the two points around the
--                                  parameter, clamped at the ends; weights sum to 1
--   BlendSpace2D(px, py, points)   polar gradient-band weights over points at (X, Y):
--                                  each point's influence falls off toward every other
--                                  point by radius and by angle, then weights normalise
--                                  to 1; outside the points the nearest ones hold
--   Select(param, cases, options)  the case whose Value equals the parameter, else
--                                  options.Fallback (required); options.Duration fades
--                                  every weight change under it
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
-- Zero weight: a blend space whose parameter is missing or not finite, or whose
-- weights sum to zero, plays options.Fallback when given and its first point
-- otherwise; a Select without a Fallback does not compile. No blend outputs
-- nothing by accident; Empty() as a fallback says so on purpose.
--
-- Conditions are tables whose present fields must all hold: Parameter with Equals,
-- NotEquals, Above or Below; AfterTime (seconds in the source state); And (more
-- conditions); Test (a function of parameters and time in state).
--
-- Per-character state (`Runtime`) is a few small arrays; the plan is frozen and
-- shared. Marker events reach game code through `ConnectMarker`, which forwards
-- one occurrence per sync group (from its heaviest playing track), none from
-- graph tracks hidden by a playing full-body action at a higher priority, and
-- none from an action after it was stopped or replaced.
local AnimationGraph = {}

-- Track changes smaller than this are not sent.
local WEIGHT_EPSILON = 0.01
local SPEED_EPSILON = 0.02
-- Fade for weight changes no transition asked for (blend parameter motion).
local BLEND_FADE = 0.1
-- Clip rate limits for speed-matched clips.
local MINIMUM_RATE = 0.25
local MAXIMUM_RATE = 2.5
-- How strongly angle counts against radius in BlendSpace2D (one radian of
-- turn weighs as much as doubling the speed).
local ANGLE_SCALE = 2
local PI = math.pi
local TAU = 2 * math.pi

-- Priority order, for deciding which full-body action hides which track.
local RANK: { [string]: number } = { Core = 0, Idle = 1, Movement = 2, Action = 3, Override = 4 }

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

export type BlendPoint2D = {
	X: number,
	Y: number,
	Node: Node,
}

export type Case = {
	Value: any,
	Node: Node,
}

export type BlendOptions = {
	SyncGroup: string?,
	Fallback: Node?,
}

export type SelectOptions = {
	Fallback: Node,
	Duration: number?,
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

export type ActionOptions = {
	FadeTime: number?,
	Looped: boolean?,
	Speed: number?,
	Weight: number?,
	-- Stops the actions playing in every other slot first.
	Cancel: boolean?,
}

export type Node = {
	Kind: "Clip" | "BlendSpace1D" | "BlendSpace2D" | "Select" | "StateMachine" | "Layer" | "Slot" | "Empty" | "Output",
	Name: string?,
	Options: ClipOptions?,
	Parameter: string?,
	ParameterY: string?,
	Points: { BlendPoint }?,
	Points2D: { BlendPoint2D }?,
	Cases: { Case }?,
	Fallback: Node?,
	Duration: number?,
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

-- What a BlendSpace2D's band weight reads of one point `i` against another
-- `j` that does not depend on the sample. `AngleIJ` is already scaled by
-- `ANGLE_SCALE`; an `Opposite` pair turns toward the sample instead.
type BandPair = {
	Mean: number,
	RadialIJ: number,
	AngleIJ: number,
	Polar: boolean,
	Opposite: boolean,
	LengthSquared: number,
}

-- A node after compilation: children compiled, clips numbered.
type Compiled = {
	Kind: string,
	Binding: number,
	Speed: number,
	SpeedParameter: string?,
	ReferenceSpeed: number,
	Parameter: string?,
	ParameterY: string?,
	Values: { number },
	ValuesY: { number },
	Magnitudes: { number },
	Angles: { number },
	-- A BlendSpace2D's point pairs per point (see `bandPairs`).
	Pairs: { { BandPair } },
	Cases: { any },
	Fallback: Compiled?,
	Duration: number,
	Owned: { number },
	Children: { Compiled },
	Machine: number,
	Initial: string,
	States: { [string]: Compiled },
	StateBindings: { [string]: { number } },
	Transitions: { Transition },
	-- Per state, the transitions that can leave it, in declared order.
	Leaving: { [string]: { Transition } },
	Weight: number,
	WeightParameter: string?,
	Slot: string?,
}

export type Plan = {
	Bindings: { Binding },
	Root: Compiled,
	Machines: { Compiled },
	Slots: { [string]: LayerDefinition },
	-- Binding indices per sync group, ascending.
	Groups: { [string]: { number } },
}

-- One BlendSpace2D's last sample in one runtime and the point weights it
-- gave: a character walking steadily samples the same point every tick, and
-- the weights are a pure function of it.
type BlendMemo = {
	X: number,
	Y: number,
	Total: number,
	Shares: { number },
}

type MachineState = {
	Current: string,
	Elapsed: number,
	Locked: number,
}

type Action = {
	Animation: Instance,
	Track: AnimationTrack,
	Slot: string,
}

-- One `ConnectMarker` registration; action tracks loaded later join it.
type MarkerHandler = {
	Name: string,
	Handler: (clip: string) -> (),
	Connections: { RBXScriptConnection },
}

export type MarkerConnection = {
	Disconnect: (self: MarkerConnection) -> (),
	Connected: boolean,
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
	-- The action each slot last played and has not stopped.
	Current: { [string]: Action },
	Markers: { MarkerHandler },
	Calls: number,
	-- Per BlendSpace2D node, the last sample and the weights it gave.
	Blends: { [Compiled]: BlendMemo },
}

-- Constructors. Each returns a plain node table; graphs are data.

function AnimationGraph.Clip(name: string, options: ClipOptions?): Node
	return { Kind = "Clip", Name = name, Options = options or {} }
end

function AnimationGraph.BlendSpace1D(parameter: string, points: { BlendPoint }, options: BlendOptions?): Node
	return {
		Kind = "BlendSpace1D",
		Parameter = parameter,
		Points = points,
		SyncGroup = options and options.SyncGroup,
		Fallback = options and options.Fallback,
	}
end

function AnimationGraph.BlendSpace2D(
	parameterX: string,
	parameterY: string,
	points: { BlendPoint2D },
	options: BlendOptions?
): Node
	return {
		Kind = "BlendSpace2D",
		Parameter = parameterX,
		ParameterY = parameterY,
		Points2D = points,
		SyncGroup = options and options.SyncGroup,
		Fallback = options and options.Fallback,
	}
end

function AnimationGraph.Select(parameter: string, cases: { Case }, options: SelectOptions): Node
	return {
		Kind = "Select",
		Parameter = parameter,
		Cases = cases,
		Fallback = options and options.Fallback,
		Duration = options and options.Duration,
	}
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
		ParameterY = nil,
		Values = {},
		ValuesY = {},
		Magnitudes = {},
		Angles = {},
		Pairs = {},
		Cases = {},
		Fallback = nil,
		Duration = 0,
		Owned = {},
		Children = {},
		Machine = 0,
		Initial = "",
		States = {},
		StateBindings = {},
		Transitions = {},
		Leaving = {},
		Weight = 1,
		WeightParameter = nil,
		Slot = nil,
	}
end

local function finite(value: any): boolean
	return type(value) == "number" and value == value and value ~= math.huge and value ~= -math.huge
end

local compileNode: (Node, Context) -> Compiled

-- An angle in [-pi, pi).
local function wrap(angle: number): number
	return (angle + PI) % TAU - PI
end

-- The sample-independent half of `bandWeight` for every point of a
-- BlendSpace2D: per point, the other points in order, leaving out a pair
-- with no length to measure along.
local function bandPairs(magnitudes: { number }, angles: { number }): { { BandPair } }
	local all: { { BandPair } } = {}
	for index = 1, #magnitudes do
		local mi, ai = magnitudes[index], angles[index]
		local list: { BandPair } = {}
		for other = 1, #magnitudes do
			if other ~= index then
				local mj = magnitudes[other]
				local mean = (mi + mj) * 0.5
				local radialIJ = if mean > 0 then (mj - mi) / mean else 0
				local polar = mi > 0 and mj > 0
				local angleIJ = if polar then wrap(angles[other] - ai) else 0
				local opposite = polar and math.abs(angleIJ) > PI - 1e-6
				if opposite then
					angleIJ = PI
				end
				angleIJ *= ANGLE_SCALE
				local lengthSquared = radialIJ * radialIJ + angleIJ * angleIJ
				if lengthSquared > 0 then
					table.insert(list, {
						Mean = mean,
						RadialIJ = radialIJ,
						AngleIJ = angleIJ,
						Polar = polar,
						Opposite = opposite,
						LengthSquared = lengthSquared,
					})
				end
			end
		end
		all[index] = list
	end
	return all
end

-- The binding indices compiled while `body` runs.
local function owned(context: Context, body: () -> ()): { number }
	local first = #context.Plan.Bindings + 1
	body()
	local indices = {}
	for index = first, #context.Plan.Bindings do
		table.insert(indices, index)
	end
	return indices
end

-- Compiles a blend's optional fallback under the blend's sync group.
local function compileFallback(node: Node, out: Compiled, context: Context)
	if node.Fallback ~= nil then
		out.Fallback = compileNode(node.Fallback, context)
	end
end

function compileNode(node: Node, context: Context): Compiled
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
		assert(RANK[binding.Priority] ~= nil, `AnimationGraph: unknown priority '{binding.Priority}'`)
		table.insert(context.Plan.Bindings, binding)
		out.Binding = #context.Plan.Bindings
		if binding.SyncGroup ~= nil then
			local group = context.Plan.Groups[binding.SyncGroup] or {}
			context.Plan.Groups[binding.SyncGroup] = group
			table.insert(group, out.Binding)
		end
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
			assert(finite(point.Value) and point.Value > previous, "AnimationGraph: BlendSpace1D points must ascend")
			previous = point.Value
			table.insert(out.Values, point.Value)
			table.insert(out.Children, compileNode(point.Node, context))
		end
		compileFallback(node, out, context)
		context.SyncGroup = outer
	elseif kind == "BlendSpace2D" then
		local points = node.Points2D :: { BlendPoint2D }
		assert(#points > 0, "AnimationGraph: a BlendSpace2D needs at least one point")
		out.Parameter = node.Parameter
		out.ParameterY = node.ParameterY
		local outer = context.SyncGroup
		context.SyncGroup = node.SyncGroup or outer
		for index, point in points do
			assert(finite(point.X) and finite(point.Y), "AnimationGraph: BlendSpace2D points must be finite")
			for other = 1, index - 1 do
				assert(
					points[other].X ~= point.X or points[other].Y ~= point.Y,
					`AnimationGraph: BlendSpace2D has two points at ({point.X}, {point.Y})`
				)
			end
			table.insert(out.Values, point.X)
			table.insert(out.ValuesY, point.Y)
			table.insert(out.Magnitudes, math.sqrt(point.X * point.X + point.Y * point.Y))
			table.insert(out.Angles, math.atan2(point.Y, point.X))
			table.insert(out.Children, compileNode(point.Node, context))
		end
		out.Pairs = bandPairs(out.Magnitudes, out.Angles)
		compileFallback(node, out, context)
		context.SyncGroup = outer
	elseif kind == "Select" then
		local cases = node.Cases :: { Case }
		assert(node.Fallback ~= nil, "AnimationGraph: a Select needs a Fallback for values no case matches")
		out.Parameter = node.Parameter
		out.Duration = node.Duration or 0
		out.Owned = owned(context, function()
			for index, case in cases do
				for other = 1, index - 1 do
					assert(cases[other].Value ~= case.Value, `AnimationGraph: Select has two cases for '{case.Value}'`)
				end
				table.insert(out.Cases, case.Value)
				table.insert(out.Children, compileNode(case.Node, context))
			end
			compileFallback(node, out, context)
		end)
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
			out.StateBindings[name] = owned(context, function()
				out.States[name] = compileNode(machine.States[name], context)
			end)
		end
		for _, transition in machine.Transitions or {} do
			assert(
				transition.From == "*" or machine.States[transition.From] ~= nil,
				`AnimationGraph: transition from unknown state '{transition.From}'`
			)
			assert(machine.States[transition.To] ~= nil, `AnimationGraph: transition to unknown state '{transition.To}'`)
			table.insert(out.Transitions, transition)
		end
		for _, name in names do
			local leaving = {}
			for _, transition in out.Transitions do
				if (transition.From == "*" or transition.From == name) and transition.To ~= name then
					table.insert(leaving, transition)
				end
			end
			out.Leaving[name] = leaving
			table.freeze(leaving)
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
	if node.Fallback ~= nil then
		freeze(node.Fallback)
	end
	seal(node)
end

-- Compiles a graph once. `clips` maps the clip names the graph uses to
-- Animation instances. The plan is frozen and may be shared by any number of
-- characters.
function AnimationGraph.Compile(root: Node, clips: { [string]: Instance }): Plan
	local plan: Plan = { Bindings = {}, Root = blank("Empty"), Machines = {}, Slots = {}, Groups = {} }
	plan.Root = compileNode(root, { Plan = plan, Clips = clips, Layer = nil, SyncGroup = nil })
	freeze(plan.Root)
	for _, binding in plan.Bindings do
		seal(binding)
	end
	for _, group in plan.Groups do
		seal(group)
	end
	seal(plan.Bindings)
	seal(plan.Machines)
	seal(plan.Slots)
	seal(plan.Groups)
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
		Current = {},
		Markers = {},
		Calls = 0,
		Blends = {},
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
	local all = condition.And
	if all ~= nil then
		for _, more in all do
			if not holds(more, parameters, elapsed) then
				return false
			end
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
	local elapsed = state.Elapsed
	for _, transition in node.Leaving[state.Current] do
		if holds(transition.When, parameters, elapsed) then
			state.Current = transition.To
			state.Elapsed = 0
			if transition.Interruptible == false then
				state.Locked = transition.Duration or 0
			end
			return transition
		end
	end
	return nil
end

-- Point `index`'s unnormalised polar gradient-band weight at a sample of
-- `magnitude` and `angle`: the smallest, over every other point, of how far
-- the sample still is from that point's side, by radius (relative to the pair's
-- mean radius) and by angle. A point at the origin has no angle.
local function bandWeight(node: Compiled, index: number, magnitude: number, angle: number): number
	local mi = node.Magnitudes[index]
	-- The sample's angle from this point, scaled. Only a polar pair reads it.
	local sampleAngle = if mi > 0 and magnitude > 0 then wrap(angle - node.Angles[index]) * ANGLE_SCALE else 0
	local weight = 1
	for _, pair in node.Pairs[index] do
		local mean = pair.Mean
		local radialIP = if mean > 0 then (magnitude - mi) / mean else 0
		local angleIJ, angleIP = 0, 0
		if pair.Polar then
			angleIP = sampleAngle
			angleIJ = pair.AngleIJ
			-- Opposite points: turn toward the sample.
			if pair.Opposite and angleIP < 0 then
				angleIJ = -angleIJ
			end
		end
		weight = math.min(weight, 1 - (radialIP * pair.RadialIJ + angleIP * angleIJ) / pair.LengthSquared)
		-- The weight only falls from here, and below zero it counts as zero.
		if weight <= 0 then
			return 0
		end
	end
	return weight
end

local evaluate: (Runtime, Compiled, number, number, Parameters, number) -> ()

-- A blend with nothing to show plays its fallback, or its first point.
local function fallBack(runtime: Runtime, node: Compiled, weight: number, fade: number, parameters: Parameters, deltaTime: number)
	evaluate(runtime, node.Fallback or node.Children[1], weight, fade, parameters, deltaTime)
end

function evaluate(runtime: Runtime, node: Compiled, weight: number, fade: number, parameters: Parameters, deltaTime: number)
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
			local rate = if finite(value) then value / node.ReferenceSpeed else 1
			speed = math.clamp(rate, MINIMUM_RATE, MAXIMUM_RATE) * node.Speed
		end
		runtime.Speeds[index] = speed
	elseif kind == "BlendSpace1D" then
		local values = node.Values
		local value = parameters[node.Parameter :: string]
		local count = #values
		if not finite(value) then
			fallBack(runtime, node, weight, fade, parameters, deltaTime)
		elseif count == 1 or value <= values[1] then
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
	elseif kind == "BlendSpace2D" then
		local x = parameters[node.Parameter :: string]
		local y = parameters[node.ParameterY :: string]
		if not finite(x) or not finite(y) then
			fallBack(runtime, node, weight, fade, parameters, deltaTime)
			return
		end
		local memo = runtime.Blends[node]
		if memo == nil then
			memo = { X = 0, Y = 0, Total = -1, Shares = {} }
			runtime.Blends[node] = memo
		end
		local shares = memo.Shares
		local total = memo.Total
		if total < 0 or memo.X ~= x or memo.Y ~= y then
			local magnitude = math.sqrt(x * x + y * y)
			local angle = math.atan2(y, x)
			total = 0
			for index = 1, #node.Children do
				local share = bandWeight(node, index, magnitude, angle)
				shares[index] = share
				total += share
			end
			memo.X, memo.Y, memo.Total = x, y, total
		end
		if total <= 0 then
			fallBack(runtime, node, weight, fade, parameters, deltaTime)
			return
		end
		for index, child in node.Children do
			local share = shares[index]
			if share > 0 then
				evaluate(runtime, child, weight * share / total, fade, parameters, deltaTime)
			end
		end
	elseif kind == "Select" then
		local value = parameters[node.Parameter :: string]
		local chosen = node.Fallback :: Compiled
		for index, case in node.Cases do
			if case == value then
				chosen = node.Children[index]
				break
			end
		end
		local selectFade = math.max(fade, node.Duration)
		if node.Duration > 0 then
			for _, index in node.Owned do
				runtime.Fades[index] = math.max(runtime.Fades[index], selectFade)
			end
		end
		evaluate(runtime, chosen, weight, selectFade, parameters, deltaTime)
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
			scale = if finite(value) then math.clamp(value, 0, 1) else 0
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
	local desired, appliedWeights, appliedSpeeds = runtime.Desired, runtime.Applied, runtime.AppliedSpeed
	local fades, speeds = runtime.Fades, runtime.Speeds
	for index, track in runtime.Tracks do
		local wanted = desired[index]
		-- Most clips of a graph are silent and stay so.
		if wanted == 0 and appliedWeights[index] == 0 then
			continue
		end
		local target = math.clamp(wanted, 0, 1)
		if target < WEIGHT_EPSILON then
			target = 0
		end
		local applied = appliedWeights[index]
		if target == 0 then
			if applied > 0 then
				track:Stop(fades[index])
				appliedWeights[index] = 0
				runtime.Calls += 1
			end
		elseif applied == 0 then
			local speed = speeds[index]
			track:Play(fades[index], target, speed)
			appliedWeights[index] = target
			appliedSpeeds[index] = speed
			runtime.Calls += 1
		else
			if math.abs(target - applied) > WEIGHT_EPSILON then
				track:AdjustWeight(target, fades[index])
				appliedWeights[index] = target
				runtime.Calls += 1
			end
			local speed = speeds[index]
			if math.abs(speed - appliedSpeeds[index]) > SPEED_EPSILON then
				track:AdjustSpeed(speed)
				appliedSpeeds[index] = speed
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
	local desired, fades = runtime.Desired, runtime.Fades
	for index in runtime.Tracks do
		desired[index] = 0
		fades[index] = BLEND_FADE
	end
	evaluate(runtime, runtime.Plan.Root, 1, BLEND_FADE, parameters, deltaTime)
	apply(runtime)
	return runtime.Calls - before
end

-- Marker forwarding.

-- Whether a playing full-body action in a slot above `priority` hides a
-- graph track.
local function hidden(runtime: Runtime, priority: string): boolean
	local rank = RANK[priority] or 0
	for slot, action in runtime.Current do
		local layer = runtime.Plan.Slots[slot]
		if layer.Mask == nil and (RANK[layer.Priority or "Action"] or 0) > rank and action.Track.IsPlaying then
			return true
		end
	end
	return false
end

-- Whether graph track `index` speaks for its sync group: the playing track
-- with the highest current weight, ties to the lower binding.
local function leads(runtime: Runtime, index: number): boolean
	local group = runtime.Plan.Bindings[index].SyncGroup
	if group == nil then
		return true
	end
	local best, heaviest = 0, -1
	for _, other in runtime.Plan.Groups[group] do
		local track = runtime.Tracks[other]
		if track.IsPlaying and track.WeightCurrent > heaviest then
			best, heaviest = other, track.WeightCurrent
		end
	end
	return best == index
end

local function connectAction(runtime: Runtime, entry: MarkerHandler, action: Action)
	local clip = action.Animation.Name
	table.insert(
		entry.Connections,
		action.Track:GetMarkerReachedSignal(entry.Name):Connect(function()
			if runtime.Current[action.Slot] == action then
				entry.Handler(clip)
			end
		end)
	)
end

-- Connects `handler(clip)` to the named marker on every track the graph
-- loaded and every action track, now or later. Markers fire from the
-- authoritative track clock; see the header for which occurrences forward.
function AnimationGraph.ConnectMarker(runtime: Runtime, name: string, handler: (clip: string) -> ()): MarkerConnection
	local entry: MarkerHandler = { Name = name, Handler = handler, Connections = {} }
	for index, track in runtime.Tracks do
		local binding = runtime.Plan.Bindings[index]
		local clip = binding.Clip
		table.insert(
			entry.Connections,
			track:GetMarkerReachedSignal(name):Connect(function()
				if leads(runtime, index) and not hidden(runtime, binding.Priority) then
					handler(clip)
				end
			end)
		)
	end
	for _, actions in runtime.Actions do
		for _, action in actions do
			connectAction(runtime, entry, action)
		end
	end
	table.insert(runtime.Markers, entry)
	local connection = { Connected = true } :: MarkerConnection
	function connection.Disconnect(self: MarkerConnection)
		self.Connected = false
		for _, each in entry.Connections do
			each:Disconnect()
		end
		table.clear(entry.Connections)
		local at = table.find(runtime.Markers, entry)
		if at ~= nil then
			table.remove(runtime.Markers, at)
		end
	end
	return connection
end

-- Actions.

-- Stops whatever plays in a slot.
function AnimationGraph.StopAction(runtime: Runtime, slot: string, fade: number?)
	runtime.Current[slot] = nil
	for _, action in runtime.Actions[slot] or {} do
		if action.Track.IsPlaying then
			action.Track:Stop(fade)
		end
	end
end

-- Plays `animation` in a slot, on a track loaded once per slot and animation
-- and configured with the slot's layer (mask, priority, blend mode). Whatever
-- else played in the slot stops; with `Cancel`, so does every other slot.
function AnimationGraph.PlayAction(runtime: Runtime, slot: string, animation: Instance, options: ActionOptions?): AnimationTrack
	local layer = runtime.Plan.Slots[slot]
	assert(layer ~= nil, `AnimationGraph: no slot named '{slot}'`)
	local settings: ActionOptions = options or {}
	local fade = settings.FadeTime
	if settings.Cancel then
		for other in runtime.Actions do
			if other ~= slot then
				AnimationGraph.StopAction(runtime, other, fade)
			end
		end
	end
	local actions = runtime.Actions[slot]
	if actions == nil then
		actions = {}
		runtime.Actions[slot] = actions
	end
	local chosen: Action? = nil
	for _, action in actions do
		if action.Animation == animation then
			chosen = action
		elseif action.Track.IsPlaying then
			action.Track:Stop(fade)
		end
	end
	if chosen == nil then
		local loaded = (runtime.Animator:LoadAnimation(animation) :: any) :: AnimationTrack
		configure(loaded, settings.Looped == true, layer.Priority or "Action", layer, nil)
		local made: Action = { Animation = animation, Track = loaded, Slot = slot }
		table.insert(actions, made)
		for _, entry in runtime.Markers do
			connectAction(runtime, entry, made)
		end
		chosen = made
	end
	local action = chosen :: Action
	action.Track.Looped = settings.Looped == true
	action.Track:Play(fade, settings.Weight, settings.Speed)
	runtime.Current[slot] = action
	return action.Track
end

-- The active state of every machine (in compile order), the weight each clip
-- was given this tick, the action playing in each slot, and how many tracks
-- the graph holds.
function AnimationGraph.Describe(
	runtime: Runtime
): { States: { string }, Weights: { [string]: number }, Actions: { [string]: string }, Tracks: number }
	local states = {}
	for _, state in runtime.Machines do
		table.insert(states, state.Current)
	end
	local weights: { [string]: number } = {}
	for index, binding in runtime.Plan.Bindings do
		weights[binding.Clip] = (weights[binding.Clip] or 0) + runtime.Applied[index]
	end
	local actions: { [string]: string } = {}
	for slot, action in runtime.Current do
		if action.Track.IsPlaying then
			actions[slot] = action.Animation.Name
		end
	end
	return { States = states, Weights = weights, Actions = actions, Tracks = #runtime.Tracks }
end

-- Stops and removes every track the graph loaded and every marker handler.
function AnimationGraph.Destroy(runtime: Runtime)
	for _, entry in runtime.Markers do
		for _, connection in entry.Connections do
			connection:Disconnect()
		end
	end
	table.clear(runtime.Markers)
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
	table.clear(runtime.Current)
end

return AnimationGraph
