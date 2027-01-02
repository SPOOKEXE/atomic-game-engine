--!strict
-- A node graph built and run by a script, then an image graph baked on the CPU.
local registry = NodeGraph.Registry.new()
registry:DefineType("number", { Label = "Number" })
registry:DefineNode({
	Id = "value",
	Params = { { Name = "n", Type = "number", Default = 1 } },
	Outputs = { { Name = "out", Type = "number" } },
	Evaluate = function(context)
		return { out = context.Params.n }
	end,
})
registry:DefineNode({
	Id = "add",
	Inputs = { { Name = "a", Type = "number", Default = 0 }, { Name = "b", Type = "number", Default = 0 } },
	Outputs = { { Name = "sum", Type = "number" } },
	Evaluate = function(_, inputs)
		return { sum = inputs.a + inputs.b }
	end,
})

local graph = NodeGraph.Graph.new(registry)
local two = graph:AddNode("value", { n = 2 })
local five = graph:AddNode("value", { n = 5 })
local sum = graph:AddNode("add")
graph:Link(two, "out", sum, "a")
graph:Link(five, "out", sum, "b")

local runner = NodeGraph.Runner.new(graph, "Tool")
local report = runner:Run()
print("sum", runner:Output(sum, "sum"), "ran", report.Ran, "failed", report.Failed)
graph:SetParam(two, "n", 10)
report = runner:Run()
print("sum", runner:Output(sum, "sum"), "ran", report.Ran, "cached", report.Cached)

local image = NodeGraph.Graph.newImage()
local noise = image:AddNode("image.noise", { width = 32, height = 32 })
local blur = image:AddNode("image.blur")
image:Link(noise, "Image", blur, "Image")
image:SetOutput("result", blur, { Format = "rgba8" })
local pixels, width, height = image:ReadImage("result")
print("image", width, height, buffer.len(pixels), "kinds", #NodeGraph.ImageKinds())
