--!strict
-- Client half of the Image Composer scene: the finished picture over the whole
-- screen, and a list of the graphs behind it. Click a graph to open its nodes over
-- the picture (drag to pan, wheel to zoom) and click it again to go back. H hides the list.

local Players = game:GetService("Players")
local UserInputService = game:GetService("UserInputService")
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

local scene = waitFor(workspace, "ImageComposer")
while scene:GetAttribute("Picture") == nil do
	task.wait(0.1)
end

local BLACK, WHITE = Color3.new(0, 0, 0), Color3.new(1, 1, 1)
local screen = Instance.new("ScreenGui")
screen.Name = "ImageComposerView"
screen.IgnoreGuiInset = true

local picture = Instance.new("ImageLabel")
picture.Name = "Picture"
picture.Size = UDim2.fromScale(1, 1)
picture.BackgroundColor3 = BLACK
picture.BorderSizePixel = 0
picture.ScaleType = Enum.ScaleType.Fit
picture.Image = scene:GetAttribute("Picture") :: string
picture.Parent = screen

local list = Instance.new("Frame")
list.Name = "Graphs"
list.AnchorPoint = Vector2.new(1, 0)
list.Position = UDim2.new(1, -12, 0, 12)
list.BackgroundTransparency = 1
list.ZIndex = 10
list.Parent = screen

local canvas: NodeCanvas? = nil
local opened: ImageGraph? = nil
local view: NodeGraphView? = nil

local function close()
	if view ~= nil then
		view:Destroy()
	end
	if canvas ~= nil then
		canvas:Destroy()
	end
	canvas, opened, view = nil, nil, nil
	picture.Visible = true
end

-- Draws one graph's nodes on a fresh canvas: all of them when they fit at a zoom that
-- still shows their text, otherwise the end the result comes out of.
local function open(graph: ImageGraph)
	close()
	local document = NodeGraph.Graph.fromImageGraph(graph)
	local low, high = Vector2.new(math.huge, math.huge), Vector2.new(-math.huge, -math.huge)
	local last = 0
	for _, node in document:GetNodes() do
		if node.X + 240 > high.X then
			last = node.Y
		end
		low = Vector2.new(math.min(low.X, node.X), math.min(low.Y, node.Y))
		high = Vector2.new(math.max(high.X, node.X + 240), math.max(high.Y, node.Y + 330))
	end
	local room = picture.AbsoluteSize
	local made = Instance.new("NodeCanvas")
	made.Name = "Nodes"
	made.Size = UDim2.fromScale(1, 1)
	made.BackgroundColor3 = BLACK
	made.GridVisible = false
	made.MinimumZoom = 0.02
	local zoom = math.clamp(math.min(room.X / (high.X - low.X), room.Y / (high.Y - low.Y)), 0.4, 1)
	made.Zoom = zoom
	made.CanvasPosition = Vector2.new(
		math.max(low.X, high.X - room.X / zoom),
		(if high.Y - low.Y > room.Y / zoom then last else (low.Y + high.Y) / 2) - room.Y / zoom / 2
	)
	made.Parent = screen
	local drawn = NodeGraph.View.new(document, { Theme = "Dark" })
	drawn.Parent = made
	canvas, opened, view = made, graph, drawn
	picture.Visible = false
end

local graphs: { ImageGraph } = {}
for _, child in scene:GetChildren() do
	if child:IsA("ImageGraph") then
		table.insert(graphs, child :: ImageGraph)
	end
end
table.sort(graphs, function(a, b)
	return (a:GetAttribute("Order") :: number) < (b:GetAttribute("Order") :: number)
end)

local ROW = 18
local function row(index: number, text: string): TextButton
	local button = Instance.new("TextButton")
	button.Position = UDim2.fromOffset(0, index * ROW)
	button.Size = UDim2.fromOffset(250, ROW)
	button.BackgroundColor3 = BLACK
	button.BackgroundTransparency = 0.35
	button.BorderSizePixel = 0
	button.AutoButtonColor = false
	button.Font = Enum.Font.Code
	button.TextSize = 13
	button.TextColor3 = WHITE
	button.TextXAlignment = Enum.TextXAlignment.Left
	button.Text = text
	button.ZIndex = 10
	button.Parent = list
	return button
end
for index, graph in graphs do
	local button = row(
		index - 1,
		string.format(
			" %-8s %4d nodes %5dx%d",
			graph.Name,
			graph:GetAttribute("Nodes") :: number,
			graph:GetAttribute("Width") :: number,
			graph:GetAttribute("Height") :: number
		)
	)
	button.Name = graph.Name
	button.Activated:Connect(function()
		if opened == graph then
			close()
		else
			open(graph)
		end
	end)
end
row(#graphs, string.format(" %-8s %4d nodes", "total", scene:GetAttribute("Nodes") :: number)).Name = "Total"
list.Size = UDim2.fromOffset(250, (#graphs + 1) * ROW)
screen.Parent = waitFor(player, "PlayerGui")

UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if not processed and input.KeyCode == Enum.KeyCode.H then
		list.Visible = not list.Visible
	end
end)
