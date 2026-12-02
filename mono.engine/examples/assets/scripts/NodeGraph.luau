--!strict
-- A node graph built, run and drawn entirely from script with NodeGraph.
-- In Studio, add it through World > New Scene from Example > NodeGraph.luau.
--
-- The left canvas is a NodeGraph.View on a NodeCanvas: drag nodes, pull and
-- drop wires, select, delete, copy and undo. The right panel is the same graph
-- painted by the script itself from the view's draw commands.
--
-- The server publishes the graph on a Folder. Each player edits their own copy
-- of the canvas; client/DemoCameras/NodeGraph.client.luau follows the published
-- graph there and runs it again as it is edited, showing each node's state.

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

local graph = NG.Graph.new(registry)
local a = graph:AddNode("value.number", { value = 3 }, Vector2.new(24, 32), "a")
local b = graph:AddNode("value.number", { value = 4 }, Vector2.new(24, 152), "b")
local add = graph:AddNode("math.add", nil, Vector2.new(214, 80), "add")
local scale = graph:AddNode("math.scale", nil, Vector2.new(404, 32), "scale")
local divide = graph:AddNode("math.divide", nil, Vector2.new(404, 168), "divide")
local format = graph:AddNode("text.format", nil, Vector2.new(594, 32), "format")
local bake = graph:AddNode("work.bake", nil, Vector2.new(214, 272), "bake")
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
canvas.Position = UDim2.new(0, 24, 0, 24)
canvas.Size = UDim2.new(0, 780, 0, 420)
canvas.Parent = screen

local view = NG.View.new(graph, { Theme = "Dark" })
view.Parent = canvas

local controls = Instance.new("TextLabel")
controls.Name = "Controls"
controls.Position = UDim2.new(0, 24, 0, 452)
controls.Size = UDim2.new(0, 780, 0, 18)
controls.BackgroundTransparency = 1
controls.TextColor3 = Color3.new(0.6, 0.6, 0.6)
controls.TextSize = 12
controls.TextXAlignment = Enum.TextXAlignment.Left
controls.Text =
	"drag: move / pan   shift-drag: select   right-drag: pan   wheel: zoom   tab, right-click, drop a wire: add   ctrl+z/y, ctrl+c/v/d, backspace, f"
controls.Parent = screen

-- The same graph painted by hand: one Frame per rectangle and a TextLabel per
-- text command.
local painted = Instance.new("Frame")
painted.Name = "PaintedGraph"
painted.Position = UDim2.new(0, 828, 0, 24)
painted.Size = UDim2.new(0, 428, 0, 420)
painted.BackgroundColor3 = Color3.new(0, 0, 0)
painted.ClipsDescendants = true
painted.Parent = screen

local custom = NG.View.new(graph, { Theme = "Minimal", ShowTimings = false })
custom.Size = Vector2.new(428, 420)
custom.Paint = function(commands: { NodeGraphDrawCommand }, _)
	painted:ClearAllChildren()
	for _, command in commands do
		if command.Kind == "Rect" and command.FillAlpha > 0 then
			local box = Instance.new("Frame")
			box.Position = UDim2.new(0, command.Ax * 0.55, 0, command.Ay * 0.55)
			box.Size = UDim2.new(0, (command.Bx - command.Ax) * 0.55, 0, (command.By - command.Ay) * 0.55)
			box.BackgroundColor3 = command.Fill
			box.BackgroundTransparency = 1 - command.FillAlpha
			box.BorderSizePixel = 0
			box.Parent = painted
		elseif command.Kind == "Text" then
			local label = Instance.new("TextLabel")
			label.Position = UDim2.new(0, command.Ax * 0.55, 0, command.Ay * 0.55)
			label.Size = UDim2.new(0, 120, 0, 10)
			label.BackgroundTransparency = 1
			label.TextColor3 = Color3.new(1, 1, 1)
			label.TextSize = 9
			label.TextXAlignment = Enum.TextXAlignment.Left
			label.Text = command.Text
			label.Parent = painted
		end
	end
end

local report = runner:Run()
print(`NodeGraph example: {report.Ran} nodes ran, {report.Failed} failed, scale = {runner:Output(scale, "value")}`)
