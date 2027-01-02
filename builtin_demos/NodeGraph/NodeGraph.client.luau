--!strict
-- Client half of the node graph scene.
--
-- The top canvas follows the graph the server published, draws it on this
-- player's own canvas and runs it as it is edited: each run colours every node
-- by how it went and labels every wire with its value.
--
-- The bottom canvas is the agent pipeline the server built and steps. This
-- half adopts the player's copy with a NodeGraph.Manager, which gives it the
-- insert palette and reports the widgets a player changes.

local Players = game:GetService("Players")
local player = Players.LocalPlayer
if player == nil then
	return
end

-- Keep waiting: a slow join is not an error.
local function waitFor(parent: Instance, name: string): Instance
	local found = parent:WaitForChild(name, 10)
	while found == nil do
		found = parent:WaitForChild(name, 10)
	end
	return found :: Instance
end

local screen = waitFor(waitFor(player, "PlayerGui"), "NodeGraphExample")
local canvas = waitFor(screen, "ScriptGraph")
local agentCanvas = waitFor(screen, "AgentGraph") :: NodeCanvas
local published = waitFor(workspace, "PublishedGraph")

-- Both sides define the same node types; only the document travels.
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

local graph = NG.Graph.subscribe(registry, published)
local view = NG.View.new(graph, { Theme = "Dark" })
view.Parent = canvas

-- --- the agent pipeline: the same templates, for this player's insert palette ---

local GREEN = Color3.fromRGB(74, 222, 128)
local manager = NG.Manager.new(agentCanvas)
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

-- The server built the pipeline on the template canvas; this manager adopts
-- the player's copy of it, nodes and wires included.
-- The copy's nodes arrive over a few frames.
while manager:GetNode("merge") == nil do
	task.wait()
end

manager.ValueChanged:Connect(function(node, key, value)
	print(`NodeGraph example: {node.NodeId}.{key} = {value}`)
end)

-- --- the graph, run as it is edited ---------------------------------------------

local result = Instance.new("TextLabel")
result.Name = "Result"
result.Position = UDim2.new(0, 16, 1, -50)
result.Size = UDim2.new(1, -32, 0, 18)
result.BackgroundTransparency = 1
result.TextColor3 = Color3.new(1, 1, 1)
result.TextSize = 12
result.TextXAlignment = Enum.TextXAlignment.Left
result.Parent = screen

local runner = NG.Runner.new(graph, "Tick")
local baked = 0
while canvas.Parent ~= nil do
	-- The graph: a run reads the canvas edits made since the last one.
	runner:Run()
	local shown = {}
	for _, node in graph:GetNodes() do
		if node.Def == "text.format" then
			local text = runner:Output(node.Id, "text")
			if text ~= nil then
				table.insert(shown, `{node.Id} {text}`)
			end
		end
	end
	result.Text = table.concat(shown, "   ")
	local drawn = view.Canvas
	local found = if drawn ~= nil then drawn:FindFirstChild("bake") else nil
	if found ~= nil and found:IsA("NodeCanvasNode") then
		local bake = found :: NodeCanvasNode
		baked = math.min(baked + 1, 10)
		bake.Progress = baked / 10
		bake.State = if baked < 10 then Enum.NodeState.Running else Enum.NodeState.Succeeded
		bake.StatusText = if baked < 10 then `baking {baked * 10}%` else "baked"
	end

	task.wait(0.25)
end
