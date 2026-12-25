--!strict
-- Node graphs drawn with the built-in NodeCanvas classes, from script.
-- In Studio, add it through World > New Scene from Example > NodeGraph.luau.
--
-- The top canvas is a NodeGraph.View of a graph that runs: each node draws its
-- own header, icon and ports, its params are widgets on the node, and each wire
-- shows the value the last run sent down it. Drag nodes, pull and drop wires,
-- press a wire's + to splice a node in, Alt and a press on a wire to add a
-- waypoint, right-click a waypoint to remove it.
--
-- The bottom canvas is built by client/DemoCameras/NodeGraph.client.luau with
-- NodeGraph.Manager: node templates, plain NodeCanvas instances and no graph
-- runtime, animated like an agent pipeline.
--
-- The server publishes the graph on a Folder. Each player edits their own copy
-- of the canvas; the client half follows the published graph and runs it again
-- as it is edited.

local NG = NodeGraph

local NUMBER = Color3.fromRGB(96, 165, 250)
local TEXT = Color3.fromRGB(240, 180, 70)

local registry = NG.Registry.new()
registry:DefineType("number", { Wire = NUMBER, Shape = "Circle" })
registry:DefineType("text", { Wire = TEXT, Shape = "Diamond" })
registry:DefineNode({
	Id = "value.number",
	Label = "Number",
	Category = "Value",
	Icon = "number",
	Color = NUMBER,
	Params = { { Name = "value", Type = "number", Default = 1, Minimum = 0, Maximum = 10 } },
	Outputs = { { Name = "value", Type = "number" } },
	Evaluate = function(ctx, _)
		return { value = ctx.Params.value }
	end,
})
registry:DefineNode({
	Id = "math.add",
	Label = "Add",
	Category = "Math",
	Icon = "math",
	Inputs = { { Name = "a", Type = "number", Default = 0 }, { Name = "b", Type = "number", Default = 0 } },
	Outputs = { { Name = "sum", Type = "number" } },
	Evaluate = function(_, inputs)
		return { sum = inputs.a + inputs.b }
	end,
})
registry:DefineNode({
	Id = "math.scale",
	Label = "Scale",
	Category = "Math",
	Icon = "wave",
	Inputs = { { Name = "value", Type = "number", Default = 0 } },
	Params = { { Name = "factor", Type = "number", Default = 2, Minimum = 0, Maximum = 4 } },
	Outputs = { { Name = "value", Type = "number" } },
	Evaluate = function(ctx, inputs)
		return { value = inputs.value * ctx.Params.factor }
	end,
})
registry:DefineNode({
	Id = "math.divide",
	Label = "Divide",
	Category = "Math",
	Icon = "filter",
	Inputs = { { Name = "a", Type = "number", Default = 0 }, { Name = "b", Type = "number", Default = 0 } },
	Outputs = { { Name = "quotient", Type = "number" } },
	Evaluate = function(_, inputs)
		if inputs.b == 0 then
			error("divide by zero")
		end
		return { quotient = inputs.a / inputs.b }
	end,
})
registry:DefineNode({
	Id = "text.format",
	Label = "Format",
	Category = "Text",
	Icon = "text",
	Color = TEXT,
	Inputs = { { Name = "value", Type = "number", Default = 0 } },
	Params = {
		{ Name = "prefix", Type = "string", Default = "= " },
		{ Name = "style", Type = "string", Default = "plain", Choices = { "plain", "brackets", "shout" } },
	},
	Outputs = { { Name = "text", Type = "text" } },
	Evaluate = function(ctx, inputs)
		local text = `{ctx.Params.prefix}{inputs.value}`
		if ctx.Params.style == "brackets" then
			text = `[{text}]`
		elseif ctx.Params.style == "shout" then
			text = string.upper(text) .. "!"
		end
		return { text = text }
	end,
})
registry:DefineNode({
	Id = "work.bake",
	Label = "Bake",
	Category = "Work",
	Icon = "clock",
	Color = Color3.fromRGB(250, 140, 90),
	Subtitle = "a job over several runs",
	Inputs = { { Name = "value", Type = "number", Default = 0 } },
	Outputs = { { Name = "value", Type = "number" } },
	Evaluate = function(_, inputs)
		return { value = inputs.value }
	end,
})

local graph = NG.Graph.new(registry)
local a = graph:AddNode("value.number", { value = 3 }, Vector2.new(24, 24), "a")
local b = graph:AddNode("value.number", { value = 4 }, Vector2.new(24, 190), "b")
local add = graph:AddNode("math.add", nil, Vector2.new(320, 110), "add")
local scale = graph:AddNode("math.scale", nil, Vector2.new(620, 24), "scale")
-- Nothing feeds its `b`, so it divides by zero: this is how a node that failed looks.
local divide = graph:AddNode("math.divide", nil, Vector2.new(620, 190), "divide")
local format = graph:AddNode("text.format", nil, Vector2.new(960, 24), "format")
local bake = graph:AddNode("work.bake", nil, Vector2.new(620, 350), "bake")
graph:Link(a, "value", add, "a")
graph:Link(b, "value", add, "b")
graph:Link(add, "sum", scale, "value")
graph:Link(add, "sum", divide, "a")
graph:Link(scale, "value", format, "value")
graph:Link(add, "sum", bake, "value")

local published = Instance.new("Folder")
published.Name = "PublishedGraph"
published.Parent = workspace
graph:PublishTo(published)

local runner = NG.Runner.new(graph, "Tick")

local screen = Instance.new("ScreenGui")
screen.Name = "NodeGraphExample"
screen.Parent = game:GetService("StarterGui")

local canvas = Instance.new("NodeCanvas")
canvas.Name = "ScriptGraph"
canvas.Position = UDim2.new(0, 16, 0, 16)
canvas.Size = UDim2.new(1, -32, 0.5, -24)
canvas.Zoom = 0.8
canvas.Parent = screen
local corner = Instance.new("UICorner")
corner.CornerRadius = UDim.new(0, 12)
corner.Parent = canvas

local view = NG.View.new(graph, { Theme = "Dark" })
view.Parent = canvas

-- The client half builds the agent pipeline on this one.
local agents = Instance.new("NodeCanvas")
agents.Name = "AgentGraph"
agents.Position = UDim2.new(0, 16, 0.5, 0)
agents.Size = UDim2.new(1, -32, 0.5, -40)
agents.Zoom = 0.8
agents.Parent = screen
local agentCorner = Instance.new("UICorner")
agentCorner.CornerRadius = UDim.new(0, 12)
agentCorner.Parent = agents

-- The agent pipeline, built from templates by a node manager: plain canvas
-- instances with no graph runtime. Each player's copy is animated by the
-- client half.
local GREEN = Color3.fromRGB(74, 222, 128)
local manager = NG.Manager.new(agents)
manager:DefineType("task", { Color = Color3.fromRGB(150, 156, 166) })
manager:DefineType("diff", { Color = GREEN })
manager:DefineType("note", { Color = Color3.fromRGB(242, 120, 100), Shape = "Diamond" })
manager:DefineNode({
	Id = "agent.implement",
	Title = "Implement UI",
	Category = "Agent",
	Icon = "robot",
	Color = GREEN,
	Width = 260,
	Inputs = { { Name = "task", Type = "task" } },
	Outputs = { { Name = "diff", Type = "diff" }, { Name = "notes", Type = "note", Edge = "Bottom" } },
	Widgets = {
		{ Kind = "Dropdown", Key = "model", Caption = "Model", Options = { "fast", "balanced", "deep" }, Value = "balanced" },
		{ Kind = "Slider", Key = "effort", Caption = "Effort", Min = 0, Max = 1, Value = 0.6 },
	},
})
manager:DefineNode({
	Id = "agent.review",
	Title = "Code Review",
	Category = "Agent",
	Icon = "robot",
	Color = GREEN,
	Width = 260,
	Inputs = { { Name = "diff", Type = "diff" } },
	Outputs = { { Name = "diff", Type = "diff" } },
	Widgets = { { Kind = "Toggle", Key = "strict", Caption = "Strict", Checked = true } },
})
manager:DefineNode({
	Id = "agent.judge",
	Title = "Visual Judge",
	Category = "Agent",
	Icon = "eye",
	Color = GREEN,
	Width = 260,
	Inputs = { { Name = "diff", Type = "diff" } },
	Outputs = { { Name = "diff", Type = "diff" } },
})
manager:DefineNode({
	Id = "agent.merge",
	Title = "Merge",
	Category = "Agent",
	Icon = "branch",
	Color = GREEN,
	Width = 220,
	Inputs = { { Name = "a", Type = "diff", Label = "review" }, { Name = "b", Type = "diff", Label = "visual" } },
	Outputs = { { Name = "done", Type = "diff" } },
})
manager:DefineNode({
	Id = "agent.notes",
	Title = "Notes",
	Category = "Log",
	Icon = "flag",
	Color = Color3.fromRGB(242, 120, 100),
	Width = 220,
	Inputs = { { Name = "notes", Type = "note" } },
	Widgets = {
		{ Kind = "Text", Key = "file", Caption = "File", Text = "notes.md" },
		{ Kind = "Color", Key = "tint", Caption = "Tint", Color = Color3.fromRGB(242, 120, 100) },
		{ Kind = "Image", Key = "preview", Text = "engine.Checker", Caption = "64²", Value = 64 },
	},
})

manager:DefineNode({
	Id = "agent.lint",
	Title = "Lint",
	Category = "Preflight",
	Icon = "check",
	Color = GREEN,
	Width = 200,
	Outputs = { { Name = "task", Type = "task" } },
})
manager:DefineNode({
	Id = "agent.scope",
	Title = "Scope",
	Category = "Preflight",
	Icon = "filter",
	Color = GREEN,
	Width = 200,
	Inputs = { { Name = "task", Type = "task" } },
	Outputs = { { Name = "task", Type = "task" } },
	Widgets = { { Kind = "Dropdown", Key = "depth", Caption = "Depth", Options = { "quick", "full" }, Value = "full" } },
})

local lint = manager:AddNode("agent.lint", Vector2.new(20, 90), "lint")
local scope = manager:AddNode("agent.scope", Vector2.new(20, 250), "scope")
local implement = manager:AddNode("agent.implement", Vector2.new(330, 130), "implement")
local review = manager:AddNode("agent.review", Vector2.new(720, 70), "review")
local judge = manager:AddNode("agent.judge", Vector2.new(720, 250), "judge")
local merge = manager:AddNode("agent.merge", Vector2.new(1080, 130), "merge")
local notes = manager:AddNode("agent.notes", Vector2.new(1080, 390), "notes")
manager:Connect(lint, "task", scope, "task")
manager:Connect(scope, "task", implement, "task")
manager:Connect(implement, "diff", review, "diff")
manager:Connect(implement, "diff", judge, "diff")
manager:Connect(review, "diff", merge, "a")
manager:Connect(judge, "diff", merge, "b")
local log = manager:Connect(implement, "notes", notes, "notes")
manager:StyleLink(log, { Dashed = true, Color = Color3.fromRGB(242, 120, 100), Route = "Orthogonal" })
manager:AddWaypoint(log, Vector2.new(460, 430), false)
manager:AddWaypoint(log, Vector2.new(900, 470), true)
-- The two preflight nodes fold into one custom node, and the reviewers share a frame.
manager:Compress({ lint, scope }, "Preflight", "preflight")
manager:Group({ review, judge }, "Checks")


local controls = Instance.new("TextLabel")
controls.Name = "Controls"
controls.Position = UDim2.new(0, 16, 1, -32)
controls.Size = UDim2.new(1, -32, 0, 18)
controls.BackgroundTransparency = 1
controls.TextColor3 = Color3.new(0.6, 0.6, 0.6)
controls.TextSize = 12
controls.TextXAlignment = Enum.TextXAlignment.Left
controls.Text =
	"drag: move / pan   shift-drag: select   wheel: zoom   tab, right-click, drop a wire or press +: add   alt-click a wire: waypoint   right-click a waypoint: remove   ctrl+z/y, ctrl+c/v/d, backspace, f"
controls.Parent = screen

local report = runner:Run()
print(`NodeGraph example: {report.Ran} nodes ran, {report.Failed} failed, scale = {runner:Output(scale, "value")}`)

-- Each agent steps through its work; the wires carry what it produced.
local STEPS = {
	implement = { "read_file  src/App.tsx", "patch  src/theme.css -> tokens", "run  npm test", "diff ready" },
	review = { "read_file  engineering-rules.md", "check  naming", "2 nits (non-blocking)" },
	judge = { "browser_navigate  localhost:5173", "screenshot  1280x720", "layout ok" },
	merge = { "rebase  main", "merged" },
}
local ORDER = { { "implement" }, { "review", "judge" }, { "merge" } }

-- One stage's work at a time; `cycle` counts quarter seconds.
local function step(stepped: NodeGraphManager, cycle: number)
	local stage = math.min(math.floor(cycle / 6) + 1, #ORDER + 1)
	for index, ids in ORDER do
		for _, id in ids do
			local steps = STEPS[id]
			if index < stage then
				stepped:SetStatus(id, {
					State = "Succeeded",
					Progress = -1,
					Subtitle = steps[#steps],
					Footer = string.format("%d/%d  ·  %.1fk tok  ·  %.1fs", #steps, #steps, index * 2.1, index * 1.7),
				})
			elseif index == stage then
				local at = math.clamp(cycle % 6 + 1, 1, #steps)
				stepped:SetStatus(id, {
					State = "Running",
					Progress = at / #steps,
					Subtitle = steps[at],
					Footer = string.format("%d/%d  ·  %.1fk tok", at, #steps, at * 0.9),
				})
			else
				stepped:SetStatus(id, { State = "Idle", Progress = -1, Subtitle = "", Footer = "" })
			end
		end
	end
	-- Merge lists its own steps, each with its state.
	local mergeState = if stage > 3 then "Done" elseif stage == 3 then "Running" else "Pending"
	stepped:SetSteps("merge", {
		{ Label = "rebase main", State = if stage >= 3 then "Done" else "Pending", Note = if stage >= 3 then "0.4s" else "" },
		{ Label = "run tests", State = if stage > 3 or (stage == 3 and cycle % 6 >= 3) then "Done" else mergeState, Note = "" },
		{ Label = "push", State = mergeState, Note = if stage > 3 then "main" else "" },
	})
	stepped:SetOutputValue("implement", "diff", if stage > 1 then "diff +468 -0" else nil)
	stepped:SetOutputValue("implement", "notes", if stage > 1 then "8 files" else nil)
	stepped:SetOutputValue("review", "diff", if stage > 2 then "2 nits" else nil)
	stepped:SetOutputValue("judge", "diff", if stage > 2 then "ok" else nil)
end

-- The template seeds each player's PlayerGui when they spawn, so the server
-- steps every player's own copy of the canvas as well as the template, with a
-- manager adopting each one.
local Players = game:GetService("Players")
local managers: { [Instance]: NodeGraphManager } = {}
task.spawn(function()
	local tick = 0
	while agents.Parent ~= nil do
		tick += 1
		for _, player in Players:GetPlayers() do
			local playerGui = player:FindFirstChild("PlayerGui")
			local copy = if playerGui ~= nil then playerGui:FindFirstChild("NodeGraphExample") else nil
			local canvasCopy = if copy ~= nil then copy:FindFirstChild("AgentGraph") else nil
			if canvasCopy ~= nil and canvasCopy:IsA("NodeCanvas") and managers[canvasCopy] == nil then
				managers[canvasCopy] = NG.Manager.new(canvasCopy :: NodeCanvas, { Palette = false })
			end
		end
		step(manager, tick % 24)
		for canvasCopy, stepped in managers do
			if canvasCopy.Parent == nil then
				stepped:Destroy()
				managers[canvasCopy] = nil
			elseif stepped:GetNode("merge") ~= nil then
				step(stepped, tick % 24)
			end
		end
		task.wait(0.25)
	end
end)
