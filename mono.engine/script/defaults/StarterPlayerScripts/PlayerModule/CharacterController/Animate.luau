--!strict
-- The default animation controller: committed state and speed in, track
-- weights and speeds out, through the `AnimationGraph` library and the clips
-- `Animations` builds. The engine calls `Animate.Step(ctx)` on the authority
-- after each character's step commits; it never runs during prediction.
--
-- ctx fields read: Character (the model), Animator (optional; found under the
-- character's Humanoid otherwise), Graph (optional per-character table the
-- engine keeps; a weak table keyed by animator stands in without it), State,
-- StateElapsed, Velocity, Grounded, DeltaTime, Tier. A plain table with these
-- fields works, which is how tests drive it.
--
-- Default graph: a StateMachine over ctx.State with states Idle, Move
-- (BlendSpace1D of Walk and Run by horizontal speed, speed-matched, sync group
-- "Locomotion"), Jump, Fall, Land, Climb and Dead (no clip, every track fades
-- out), plus an "UpperBody" layer holding the empty "Action" slot.
--
-- Customising, from any server script:
--   local Animate = require(PlayerModule.CharacterController.Animate)
--   Animate.SetGraph(myGraph)                -- an AnimationGraph node tree; nil restores the default
--   Animate.SetClip("Run", myAnimation)      -- swap one clip, keep the graph
--   local runtime = Animate.GetRuntime(character)
--   AnimationGraph.PlayAction(runtime, "Action", reload, 0.1)
--   AnimationGraph.ConnectMarker(runtime, "Footstep", function(clip) ... end)
-- Characters pick a change up on their next Step; their tracks are rebuilt once.
local AnimationGraph = require(script.Parent.Parent.AnimationGraph)
local Animations = require(script.Parent.Parent.Animations)

local G = AnimationGraph

local Animate = {}

-- Horizontal speed below which a grounded character counts as standing.
local MOVING_SPEED = 0.5

-- Bones the upper-body layer is masked to.
Animate.UpperBody = { "Torso", "Head", "LeftShoulder", "RightShoulder" }

local function onState(name: string): AnimationGraph.Condition
	return { Parameter = "State", Equals = name }
end

-- The default locomotion graph.
function Animate.DefaultGraph(): AnimationGraph.Node
	local running = onState("Running")
	return G.Output({
		G.StateMachine({
			Initial = "Idle",
			States = {
				Idle = G.Clip("Idle", { Looped = true }),
				Move = G.BlendSpace1D("Speed", {
					{
						Value = 6,
						Node = G.Clip("Walk", { Looped = true, SpeedParameter = "Speed", ReferenceSpeed = 8 }),
					},
					{
						Value = 14,
						Node = G.Clip("Run", { Looped = true, SpeedParameter = "Speed", ReferenceSpeed = 16 }),
					},
				}, { SyncGroup = "Locomotion" }),
				Jump = G.Clip("Jump"),
				Fall = G.Clip("Fall", { Looped = true }),
				Land = G.Clip("Land"),
				Climb = G.Clip("Climb", { Looped = true, SpeedParameter = "ClimbSpeed", ReferenceSpeed = 8 }),
				Dead = G.Empty(),
			},
			Transitions = {
				{ From = "*", To = "Dead", When = onState("Dead"), Duration = 0.2 },
				{ From = "*", To = "Jump", When = onState("Jumping"), Duration = 0.1 },
				{ From = "*", To = "Fall", When = onState("Freefall"), Duration = 0.2 },
				{ From = "*", To = "Climb", When = onState("Climbing"), Duration = 0.2 },
				{ From = "Fall", To = "Land", When = onState("Landed"), Duration = 0.1 },
				{ From = "Jump", To = "Land", When = onState("Landed"), Duration = 0.1 },
				{ From = "Land", To = "Move", When = { Parameter = "Speed", Above = MOVING_SPEED, AfterTime = 0.15 }, Duration = 0.15 },
				{ From = "Land", To = "Idle", When = { AfterTime = 0.3 }, Duration = 0.2 },
				{
					From = "*",
					To = "Move",
					When = { Parameter = "State", Equals = "Running", And = { { Parameter = "Speed", Above = MOVING_SPEED } } },
					Duration = 0.2,
				},
				{
					From = "*",
					To = "Idle",
					When = { Parameter = "Speed", Below = MOVING_SPEED, And = { running } },
					Duration = 0.2,
				},
				{ From = "*", To = "Idle", When = onState("Idle"), Duration = 0.2 },
			},
		}),
		G.Layer({
			Child = G.Slot("Action"),
			Mask = Animate.UpperBody,
			Priority = "Action",
		}),
	})
end

local definition: AnimationGraph.Node? = nil
local overrides: { [string]: Instance } = {}
local plan: AnimationGraph.Plan? = nil
local planRevision = 0
local compiledAt = -1

-- What Animate keeps per character: the graph runtime and its parameters.
type Holder = { Runtime: AnimationGraph.Runtime?, Parameters: AnimationGraph.Parameters? }

-- Per-character holders when the engine hands no `ctx.Graph`.
local holders: { [Instance]: Holder } = setmetatable({}, { __mode = "k" }) :: any
local byCharacter: { [Instance]: Instance } = setmetatable({}, { __mode = "k" }) :: any

-- Replaces the graph for every character; nil restores the default.
function Animate.SetGraph(graph: AnimationGraph.Node?)
	definition = graph
	planRevision += 1
end

-- Replaces one clip by name for every character.
function Animate.SetClip(name: string, animation: Instance)
	overrides[name] = animation
	planRevision += 1
end

local function currentPlan(): AnimationGraph.Plan
	local revision = planRevision + Animations.Revision * 65536
	local compiled = plan
	if compiled ~= nil and compiledAt == revision then
		return compiled
	end
	local clips = table.clone(Animations.Get())
	for name, animation in overrides do
		clips[name] = animation
	end
	compiled = AnimationGraph.Compile(definition or Animate.DefaultGraph(), clips)
	plan = compiled
	compiledAt = revision
	assert(compiled ~= nil)
	return compiled
end

local function animatorOf(ctx: any): Instance?
	if ctx.Animator ~= nil then
		return ctx.Animator
	end
	local character: Instance? = ctx.Character
	if character == nil then
		return nil
	end
	local humanoid = character:FindFirstChildWhichIsA("Humanoid")
	return if humanoid ~= nil then humanoid:FindFirstChildWhichIsA("Animator") else nil
end

-- The graph runtime driving a character, or nil before its first Step.
function Animate.GetRuntime(character: Instance): AnimationGraph.Runtime?
	local animator = byCharacter[character]
	local holder = if animator ~= nil then holders[animator] else nil
	return if holder ~= nil then holder.Runtime else nil
end

-- The parameters the default graph reads, from one Animate context.
function Animate.Parameters(ctx: any, into: AnimationGraph.Parameters?): AnimationGraph.Parameters
	local parameters = into or {}
	local velocity: Vector3 = ctx.Velocity or Vector3.zero
	parameters.State = ctx.State or "Idle"
	parameters.Speed = Vector3.new(velocity.X, 0, velocity.Z).Magnitude
	parameters.ClimbSpeed = math.abs(velocity.Y)
	parameters.VerticalSpeed = velocity.Y
	parameters.Grounded = ctx.Grounded == true
	parameters.Tier = ctx.Tier or "Full"
	return parameters
end

-- Updates one character's tracks from its committed state.
function Animate.Step(ctx: any)
	local animator = animatorOf(ctx)
	if animator == nil then
		return
	end
	local current = currentPlan()
	local holder: Holder = ctx.Graph or holders[animator] or {}
	holders[animator] = holder
	if ctx.Character ~= nil then
		byCharacter[ctx.Character] = animator
	end
	local runtime = holder.Runtime
	if runtime == nil or runtime.Plan ~= current then
		if runtime ~= nil then
			AnimationGraph.Destroy(runtime)
		end
		runtime = AnimationGraph.New(current, animator)
		holder.Runtime = runtime
	end
	assert(runtime ~= nil)
	local parameters = Animate.Parameters(ctx, holder.Parameters)
	holder.Parameters = parameters
	AnimationGraph.Update(runtime, parameters, ctx.DeltaTime or 0)
end

return Animate
