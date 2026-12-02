--!strict
-- Client half of the node graph scene. It follows the graph the server
-- published, draws it on this player's own canvas and runs it as it is edited.
-- Each run colours every node by how it went; the Bake node shows a job that
-- takes several runs as a progress bar.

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
local published = waitFor(workspace, "PublishedGraph")

-- Both sides define the same node types; only the document travels.
local NG = NodeGraph
local registry = NG.Registry.new()
registry:DefineType("text", { Wire = Color3.fromRGB(230, 170, 60) })
registry:DefineNode({
	Id = "value.number",
	Label = "Number",
	Category = "Value",
	Params = { { Name = "value", Type = "number", Default = 1 } },
	Outputs = { { Name = "value", Type = "number" } },
	Evaluate = function(ctx, _)
		return { value = ctx.Params.value }
	end,
})
registry:DefineNode({
	Id = "math.add",
	Label = "Add",
	Category = "Math",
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
	Inputs = { { Name = "value", Type = "number", Default = 0 }, { Name = "factor", Type = "number", Default = 2 } },
	Outputs = { { Name = "value", Type = "number" } },
	Evaluate = function(_, inputs)
		return { value = inputs.value * inputs.factor }
	end,
})
registry:DefineNode({
	Id = "math.divide",
	Label = "Divide",
	Category = "Math",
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
	Inputs = { { Name = "value", Type = "number", Default = 0 } },
	Outputs = { { Name = "text", Type = "text" } },
	Evaluate = function(_, inputs)
		return { text = `= {inputs.value}` }
	end,
})
registry:DefineNode({
	Id = "work.bake",
	Label = "Bake",
	Category = "Work",
	Inputs = { { Name = "value", Type = "number", Default = 0 } },
	Outputs = { { Name = "value", Type = "number" } },
	Evaluate = function(_, inputs)
		return { value = inputs.value }
	end,
})

local graph = NG.Graph.subscribe(registry, published)
local view = NG.View.new(graph, { Theme = "Dark" })
view.Parent = canvas

local result = Instance.new("TextLabel")
result.Name = "Result"
result.Position = UDim2.new(0, 24, 0, 474)
result.Size = UDim2.new(0, 780, 0, 18)
result.BackgroundTransparency = 1
result.TextColor3 = Color3.new(1, 1, 1)
result.TextSize = 12
result.TextXAlignment = Enum.TextXAlignment.Left
result.Parent = screen

-- A run reads the canvas edits made since the last one. The Bake node's job
-- advances one step of ten per run, so its bar fills over a few seconds and
-- repaints only when the value changes.
local runner = NG.Runner.new(graph, "Tick")
local baked = 0
while canvas.Parent ~= nil do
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
