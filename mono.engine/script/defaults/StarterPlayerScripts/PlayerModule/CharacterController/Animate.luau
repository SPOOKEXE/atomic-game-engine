--!strict
-- The default animation controller: committed state and speed in, track
-- weights and speeds out, through the `AnimationGraph` library and the clips
-- `Animations` builds. The engine calls `Animate.Step(ctx)` on the authority
-- after each character's step commits, and on a predicting client once after
-- each new predicted step of its own character (ctx.Predicting), never per
-- replayed input. There `LoadAnimation` gives the graph client-local tracks:
-- the client's clock advances them and fires their markers, and they are
-- drawn in place of the authority's tracks of the same clips. The authority
-- publishes its SetGraph and SetClip choices to ReplicatedStorage.AnimateGraph
-- and a predicting client rebuilds its graph from them (see "Replicated
-- graph" below), so a server-side change reaches the client's prediction.
--
-- ctx fields read: Character (the model), Animator (optional; found under the
-- character's Humanoid otherwise), Graph (optional per-character table the
-- engine keeps; a weak table keyed by animator stands in without it), State,
-- StateElapsed, Velocity, Grounded, DeltaTime, Tier, Predicting, and for
-- swimming MoveDirection (given only then; a body that a river carries treads water), and for
-- facing CFrame (the committed or predicted root), else
-- Intent.FacingDirection, else the Humanoid's RootPart. A plain table with
-- these fields works, which is how tests drive it.
--
-- Default graph: a StateMachine over ctx.State with states Idle, Move
-- (BlendSpace2D over the velocity in the character's frame: Walk and Run
-- forward, and WalkBackward, StrafeLeft and StrafeRight at both walk and run
-- radius; speed-matched, sync group "Locomotion"), Jump, Fall, Land, Climb,
-- Swim (SwimIdle, or a stroke by how steep it goes: SwimDown, Swim, SwimUp), Sit and Dead (no
-- clip, every track fades out; a ragdoll and a platform stand use it too); an
-- "UpperBody" layer at Action priority holding the "Action" slot, masked to
-- `Animate.UpperBody`; and a
-- "FullBody" layer at Override priority holding the "FullBody" slot. Facing
-- comes from ctx, so a character facing one way and moving another (shift
-- lock, first person) strafes or backpedals.
--
-- Customising, from any server script:
--   local Animate = require(PlayerModule.CharacterController.Animate)
--   Animate.SetGraph(graphModule)            -- a ModuleScript returning an AnimationGraph node; nil restores the default
--   Animate.SetGraph(myGraph)                -- a node tree: this runtime only, it does not replicate
--   Animate.SetClip("Run", myAnimation)      -- swap one clip, keep the graph; nil restores it
--   Animate.PlayAction(character, "Reload")  -- upper body over locomotion
--   Animate.PlayAction(character, "Stun", { Slot = "FullBody" })  -- full body; cancels other slots
--   Animate.StopAction(character)            -- slot "Action" unless named
--   local runtime = Animate.GetRuntime(character)
--   AnimationGraph.ConnectMarker(runtime, "Footstep", function(clip) ... end)
-- Characters pick a graph or clip change up on their next Step; their tracks
-- are rebuilt once, which drops marker connections and playing actions.
--
-- Replicated graph: on the server, SetGraph and SetClip write
-- ReplicatedStorage.AnimateGraph, a Folder with a "Revision" attribute, an
-- ObjectValue "Graph" (the ModuleScript, or nil) and a Folder "Clips" of
-- ObjectValues named by clip, each holding its Animation. An Animation with
-- no parent is parented under its ObjectValue so it replicates; one under a
-- place that does not replicate (ServerStorage) reaches the client as nil and
-- the client keeps its default for that clip. A predicting client reads the
-- folder before each Step and rebuilds its graph when Revision changes. A
-- graph given as a node table cannot cross: the folder's Graph stays nil and
-- the client predicts its own graph. SetGraph and SetClip called on the client
-- change only that client's graph (cosmetic) and win over the replicated
-- choice field by field: a local graph over the replicated one, a local clip
-- over the replicated clip of that name. A local clip the authority does not
-- play leaves the authority's track of that name drawn beside it.
local AnimationGraph = require(script.Parent.Parent.AnimationGraph)
local Animations = require(script.Parent.Parent.Animations)

local G = AnimationGraph

local Animate = {}

-- Horizontal speed below which a grounded character counts as standing.
local MOVING_SPEED = 0.5

-- Bones the upper-body layer is masked to.
Animate.UpperBody = { "Torso", "Head", "LeftShoulder", "RightShoulder" }

-- Points of the Move blend space, in studs per second in the character's
-- frame (X right, Z forward), and the speed each clip's stride was made for.
-- The points sit on two rings, one at WALK and one at RUN, with a clip in all
-- four directions on each: a polar blend leaks a point's weight into the
-- directions beside it when the sample is further out than every point in its
-- own direction, so a strafe or backpedal at full speed needs its own outer
-- point to play alone.
local WALK, RUN, REFERENCE_WALK, REFERENCE_RUN = 6, 14, 8, 16

local function stride(name: string, reference: number): AnimationGraph.Node
	return G.Clip(name, { Looped = true, SpeedParameter = "Speed", ReferenceSpeed = reference })
end

local function onState(name: string): AnimationGraph.Condition
	return { Parameter = "State", Equals = name }
end

-- The sine of the angle that SwimDown and SwimUp are made for, and the speed of their stroke.
local STEEP_STROKE, REFERENCE_SWIM = 0.7, 8

local function stroke(name: string): AnimationGraph.Node
	return G.Clip(name, { Looped = true, SpeedParameter = "SwimSpeed", ReferenceSpeed = REFERENCE_SWIM })
end

-- The default locomotion graph.
function Animate.DefaultGraph(): AnimationGraph.Node
	local running = onState("Running")
	return G.Output({
		G.StateMachine({
			Initial = "Idle",
			States = {
				Idle = G.Clip("Idle", { Looped = true }),
				Move = G.BlendSpace2D("MoveX", "MoveZ", {
					{ X = 0, Y = WALK, Node = stride("Walk", REFERENCE_WALK) },
					{ X = 0, Y = RUN, Node = stride("Run", REFERENCE_RUN) },
					{ X = 0, Y = -WALK, Node = stride("WalkBackward", REFERENCE_WALK) },
					{ X = 0, Y = -RUN, Node = stride("WalkBackward", REFERENCE_WALK) },
					{ X = -WALK, Y = 0, Node = stride("StrafeLeft", REFERENCE_WALK) },
					{ X = -RUN, Y = 0, Node = stride("StrafeLeft", REFERENCE_WALK) },
					{ X = WALK, Y = 0, Node = stride("StrafeRight", REFERENCE_WALK) },
					{ X = RUN, Y = 0, Node = stride("StrafeRight", REFERENCE_WALK) },
				}, { SyncGroup = "Locomotion" }),
				Jump = G.Clip("Jump"),
				Fall = G.Clip("Fall", { Looped = true }),
				Land = G.Clip("Land"),
				Climb = G.Clip("Climb", { Looped = true, SpeedParameter = "ClimbSpeed", ReferenceSpeed = 8 }),
				-- A machine of its own, so that all others look at one more transition and not at two.
				Swim = G.StateMachine({
					Initial = "Tread",
					States = {
						Tread = G.Clip("SwimIdle", { Looped = true }),
						Stroke = G.BlendSpace1D("SwimPitch", {
							{ Value = -STEEP_STROKE, Node = stroke("SwimDown") },
							{ Value = 0, Node = stroke("Swim") },
							{ Value = STEEP_STROKE, Node = stroke("SwimUp") },
						}, { SyncGroup = "Stroke" }),
					},
					Transitions = {
						{ From = "Tread", To = "Stroke", When = { Parameter = "Stroke", Above = 0.1 }, Duration = 0.3 },
						{ From = "Stroke", To = "Tread", When = { Parameter = "Stroke", Below = 0.1 }, Duration = 0.4 },
					},
				}),
				Sit = G.Clip("Sit", { Looped = true }),
				Dead = G.Empty(),
			},
			Transitions = {
				{ From = "*", To = "Dead", When = onState("Dead"), Duration = 0.2 },
				{ From = "*", To = "Sit", When = onState("Seated"), Duration = 0.2 },
				{ From = "*", To = "Dead", When = onState("Ragdoll"), Duration = 0.1 },
				{ From = "*", To = "Dead", When = onState("PlatformStanding"), Duration = 0.1 },
				{ From = "*", To = "Jump", When = onState("Jumping"), Duration = 0.1 },
				{ From = "*", To = "Fall", When = onState("Freefall"), Duration = 0.2 },
				{ From = "*", To = "Climb", When = onState("Climbing"), Duration = 0.2 },
				{ From = "*", To = "Swim", When = onState("Swimming"), Duration = 0.3 },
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
		G.Layer({
			Child = G.Slot("FullBody"),
			Priority = "Override",
		}),
	})
end

local RunService = game:GetService("RunService")
local ReplicatedStorage = game:GetService("ReplicatedStorage")

-- Name of the replicated description under ReplicatedStorage.
Animate.ReplicatedName = "AnimateGraph"

-- What this runtime set with SetGraph and SetClip.
local definition: AnimationGraph.Node? = nil
local definitionModule: ModuleScript? = nil
local overrides: { [string]: Instance } = {}
-- What the authority published, as a predicting client last read it.
local replicatedDefinition: AnimationGraph.Node? = nil
local replicatedOverrides: { [string]: Instance } = {}
local replicatedRevision = 0
local plan: AnimationGraph.Plan? = nil
local planRevision = 0
local compiledAt = -1

-- What Animate keeps per character: the graph runtime and its parameters.
type Holder = {
	Runtime: AnimationGraph.Runtime?,
	Parameters: AnimationGraph.Parameters?,
	-- The plan whose clips are for another rig than this body's.
	Refused: AnimationGraph.Plan?,
}

-- Per-character holders when the engine hands no `ctx.Graph`.
local holders: { [Instance]: Holder } = setmetatable({}, { __mode = "k" }) :: any
local byCharacter: { [Instance]: Instance } = setmetatable({}, { __mode = "k" }) :: any

-- The node a graph ModuleScript returns.
local function graphOf(module: ModuleScript): AnimationGraph.Node
	local graph = require(module) :: any
	assert(type(graph) == "table", `Animate: {module:GetFullName()} must return an AnimationGraph node`)
	return graph
end

-- Writes this runtime's graph and clip choices to ReplicatedStorage for
-- predicting clients, in one call so they cross in one tick.
local function publish()
	local folder = ReplicatedStorage:FindFirstChild(Animate.ReplicatedName)
	if folder == nil then
		local made = Instance.new("Folder")
		made.Name = Animate.ReplicatedName
		local graph = Instance.new("ObjectValue")
		graph.Name = "Graph"
		graph.Parent = made
		local clips = Instance.new("Folder")
		clips.Name = "Clips"
		clips.Parent = made
		made.Parent = ReplicatedStorage
		folder = made
	end
	assert(folder ~= nil)
	local graph = folder:FindFirstChild("Graph") :: ObjectValue
	graph.Value = definitionModule :: any
	local clips = folder:FindFirstChild("Clips") :: Instance
	for _, value in clips:GetChildren() do
		if overrides[value.Name] == nil then
			value:Destroy()
		end
	end
	for name, animation in overrides do
		local value = clips:FindFirstChild(name) :: ObjectValue?
		if value == nil then
			local made = Instance.new("ObjectValue")
			made.Name = name
			made.Parent = clips
			value = made
		end
		assert(value ~= nil)
		if animation.Parent == nil then
			animation.Parent = value
		end
		value.Value = animation
	end
	folder:SetAttribute("Revision", ((folder:GetAttribute("Revision") :: number?) or 0) + 1)
end

-- Replaces the graph for every character; nil restores the default. A
-- ModuleScript returning the node replicates to predicting clients; a node
-- table stays in this runtime.
function Animate.SetGraph(graph: (AnimationGraph.Node | ModuleScript)?)
	if typeof(graph) == "Instance" then
		local module = graph :: ModuleScript
		definition = graphOf(module)
		definitionModule = module
	else
		definition = graph :: AnimationGraph.Node?
		definitionModule = nil
	end
	planRevision += 1
	if RunService:IsServer() then
		publish()
	end
end

-- Replaces one clip by name for every character; nil restores the default.
function Animate.SetClip(name: string, animation: Instance?)
	overrides[name] = animation
	planRevision += 1
	if RunService:IsServer() then
		publish()
	end
end

-- On a predicting client: reads ReplicatedStorage.AnimateGraph when its
-- Revision changed since the last read. A graph module that fails to require
-- leaves the revision unread, so the next Step tries again.
local function readReplicated()
	local folder = ReplicatedStorage:FindFirstChild(Animate.ReplicatedName)
	if folder == nil then
		return
	end
	local revision = (folder:GetAttribute("Revision") :: number?) or 0
	if revision == replicatedRevision then
		return
	end
	local graph = folder:FindFirstChild("Graph") :: ObjectValue?
	local module = if graph ~= nil then graph.Value else nil
	local node: AnimationGraph.Node? = nil
	if module ~= nil and module:IsA("ModuleScript") then
		local ok, result = pcall(graphOf, module :: ModuleScript)
		if not ok then
			warn(`Animate: replicated graph {module:GetFullName()} failed: {result}`)
			return
		end
		node = result
	end
	local clips: { [string]: Instance } = {}
	local held = folder:FindFirstChild("Clips")
	if held ~= nil then
		for _, value in held:GetChildren() do
			local animation = if value:IsA("ObjectValue") then (value :: ObjectValue).Value else nil
			if animation ~= nil then
				clips[value.Name] = animation
			end
		end
	end
	replicatedDefinition = node
	replicatedOverrides = clips
	replicatedRevision = revision
	planRevision += 1
end

local clips: { [string]: Instance } = {}

local function currentPlan(): AnimationGraph.Plan
	local revision = planRevision + Animations.Revision * 65536
	local compiled = plan
	if compiled ~= nil and compiledAt == revision then
		return compiled
	end
	clips = table.clone(Animations.Get())
	for name, animation in replicatedOverrides do
		clips[name] = animation
	end
	for name, animation in overrides do
		clips[name] = animation
	end
	compiled = AnimationGraph.Compile(definition or replicatedDefinition or Animate.DefaultGraph(), clips)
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

export type ActionOptions = {
	Slot: string?,
	FadeTime: number?,
	Looped: boolean?,
	Speed: number?,
	Weight: number?,
	Cancel: boolean?,
}

-- Plays a clip (by name among the default clips and `SetClip` overrides, or
-- an Animation) in a slot of a character's graph: "Action" (upper body) by
-- default, or "FullBody", which also stops every other slot's action unless
-- options.Cancel is false. Returns the track, or nil before the character's
-- first Step.
function Animate.PlayAction(character: Instance, clip: string | Instance, options: ActionOptions?): AnimationTrack?
	local runtime = Animate.GetRuntime(character)
	if runtime == nil then
		return nil
	end
	local given: ActionOptions = options or {}
	local slot = given.Slot or "Action"
	local cancel = given.Cancel
	if cancel == nil then
		cancel = slot == "FullBody"
	end
	local animation = if type(clip) == "string" then clips[clip] else clip
	assert(animation ~= nil, `Animate: no clip named '{clip}'`)
	return AnimationGraph.PlayAction(runtime, slot, animation, {
		FadeTime = given.FadeTime,
		Looped = given.Looped,
		Speed = given.Speed,
		Weight = given.Weight,
		Cancel = cancel,
	})
end

-- Stops a character's action in `slot` ("Action" by default).
function Animate.StopAction(character: Instance, slot: string?, fade: number?)
	local runtime = Animate.GetRuntime(character)
	if runtime ~= nil then
		AnimationGraph.StopAction(runtime, slot or "Action", fade)
	end
end

-- The way the character faces, flat: ctx.CFrame's look direction, else
-- ctx.Intent.FacingDirection, else the Humanoid's RootPart, else nil
-- (movement counts as forward).
local function facing(ctx: any): Vector3?
	local look: Vector3? = nil
	if ctx.CFrame ~= nil then
		look = ctx.CFrame.LookVector
	elseif ctx.Intent ~= nil and ctx.Intent.FacingDirection ~= nil then
		look = ctx.Intent.FacingDirection
	elseif ctx.Character ~= nil then
		local humanoid = (ctx.Character :: Instance):FindFirstChildWhichIsA("Humanoid") :: Humanoid?
		local root = if humanoid ~= nil then humanoid.RootPart else nil
		if root ~= nil and root:IsA("BasePart") then
			look = (root :: BasePart).CFrame.LookVector
		end
	end
	if look == nil then
		return nil
	end
	local flat = Vector3.new(look.X, 0, look.Z)
	return if flat.Magnitude > 1e-3 then flat.Unit else nil
end

-- The parameters the default graph reads, from one Animate context.
function Animate.Parameters(ctx: any, into: AnimationGraph.Parameters?): AnimationGraph.Parameters
	local parameters = into or {}
	local velocity: Vector3 = ctx.Velocity or Vector3.zero
	local flat = Vector3.new(velocity.X, 0, velocity.Z)
	local forward = facing(ctx)
	parameters.State = ctx.State or "Idle"
	parameters.Speed = flat.Magnitude
	if forward ~= nil then
		parameters.MoveX = flat:Dot(forward:Cross(Vector3.yAxis))
		parameters.MoveZ = flat:Dot(forward)
	else
		parameters.MoveX = 0
		parameters.MoveZ = flat.Magnitude
	end
	parameters.ClimbSpeed = math.abs(velocity.Y)
	parameters.VerticalSpeed = velocity.Y
	if ctx.State == "Swimming" then
		local speed = velocity.Magnitude
		parameters.Stroke = if ctx.MoveDirection ~= nil then ctx.MoveDirection.Magnitude else flat.Magnitude
		parameters.SwimSpeed = math.max(speed, 0.5 * REFERENCE_SWIM)
		parameters.SwimPitch = if speed > 0.1 then velocity.Y / speed else 0
	end
	parameters.Grounded = ctx.Grounded == true
	parameters.Tier = ctx.Tier or "Full"
	return parameters
end

-- Updates one character's tracks from its committed or predicted state.
function Animate.Step(ctx: any)
	local animator = animatorOf(ctx)
	if animator == nil then
		return
	end
	-- A predicting client plays the authority's clips, so it waits for them
	-- to arrive rather than building its own.
	if ctx.Predicting then
		if not Animations.Ready() then
			return
		end
		readReplicated()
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
		-- A body on another rig keeps the poses its own scripts give it.
		if holder.Refused == current then
			return
		end
		local fits, made = pcall(AnimationGraph.New, current, animator)
		if not fits then
			if string.find(tostring(made), "RigId", 1, true) == nil then
				error(made, 0)
			end
			holder.Refused = current
			holder.Runtime = nil
			return
		end
		runtime = made :: AnimationGraph.Runtime
		holder.Runtime = runtime
	end
	assert(runtime ~= nil)
	local parameters = Animate.Parameters(ctx, holder.Parameters)
	holder.Parameters = parameters
	AnimationGraph.Update(runtime, parameters, ctx.DeltaTime or 0)
end

return Animate
