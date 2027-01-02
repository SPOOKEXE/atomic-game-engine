--!strict
-- A node editor drawn by the NodeCanvas classes, built through a NodeGraph.Manager.
local screen = Instance.new("ScreenGui")
local player = game:GetService("Players").LocalPlayer :: Player
screen.Parent = player:WaitForChild("PlayerGui", 5) :: Instance

local canvas = Instance.new("NodeCanvas")
canvas.Size = UDim2.fromScale(1, 1)
canvas.BackgroundColor3 = Color3.new(0, 0, 0)
canvas.SnapToGrid = true
canvas.Parent = screen

local manager = NodeGraph.Manager.new(canvas)
manager:DefineType("number", { Wire = Color3.fromRGB(96, 165, 250), Shape = "Circle" })
manager:DefineNode({
	Id = "value",
	Label = "Value",
	Outputs = { { Name = "out", Type = "number" } },
})
manager:DefineNode({
	Id = "show",
	Label = "Show",
	Inputs = { { Name = "in", Type = "number" } },
})
local from = manager:AddNode("value", Vector2.new(40, 40), "a")
local to = manager:AddNode("show", Vector2.new(260, 40), "b")
local link = manager:Connect(from, "out", to, "in")
manager:SetLinkValue(link, 7)
to.State = Enum.NodeState.Succeeded
manager:Group({ from, to }, "Pair")
print("nodes", #manager:GetNodes(), "links", #manager:GetLinks(), "groups", #manager:GetGroups())
print("link", link.FromNode, link.ToNode, link.ValueText)
