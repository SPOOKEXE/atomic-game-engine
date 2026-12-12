--!strict
-- Client half of WormholeLab.luau: views of mouth A, and the lab's controls.
-- E cycles the view (outside, grazing the rim, inside the lens bounds), Q
-- cycles the shape, and the panel's sliders set Depth, Squash, Softness and
-- size: click a track to set it there, or its - and + to step it. The mouth is
-- the server's, so every control goes through the `WormholeLabControl` remote,
-- and the panel shows the values the server publishes back.

local Players = game:GetService("Players")
local UserInputService = game:GetService("UserInputService")

local mouth = workspace:WaitForChild("MouthA", 10) :: Wormhole
local centre = mouth.CFrame.Position

local VIEWS = {
	CFrame.lookAt(centre + Vector3.new(3, 1.5, 16), centre),
	CFrame.lookAt(centre + Vector3.new(6, 0.5, 14), centre + Vector3.new(2.6, 0, 0)),
	CFrame.lookAt(centre + Vector3.new(0.5, 0.6, 4.5), centre),
}

local view = Instance.new("Camera")
view.Name = "Viewer"
view.FieldOfView = 60
view.Parent = workspace
workspace.CurrentCamera = view
view.CameraType = Enum.CameraType.Scriptable

local viewIndex = 1
view.CFrame = VIEWS[viewIndex]

-- The same ranges the server clamps to, so a track maps its width onto them.
type Range = {Name: string, Minimum: number, Maximum: number}
local RANGES: {Range} = {
	{Name = "Depth", Minimum = 0.01, Maximum = 1.5},
	{Name = "Squash", Minimum = 0.25, Maximum = 3},
	{Name = "Softness", Minimum = 0.01, Maximum = 1},
	{Name = "Size", Minimum = 0.5, Maximum = 2},
}

local remote = game:GetService("ReplicatedStorage"):WaitForChild("WormholeLabControl", 10) :: RemoteEvent?
local function send(payload: string)
	if remote ~= nil then
		remote:FireServer(payload)
	end
end

UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if processed then
		return
	end
	if input.KeyCode == Enum.KeyCode.E then
		viewIndex = viewIndex % #VIEWS + 1
		view.CFrame = VIEWS[viewIndex]
	elseif input.KeyCode == Enum.KeyCode.Q then
		send("Shape")
	end
end)

-- The panel: a row per slider with its value, a track whose fill shows where
-- the value sits in its range, and step buttons.
local player = Players.LocalPlayer
local playerGui = if player ~= nil then player:WaitForChild("PlayerGui", 10) else nil
if playerGui == nil then
	return
end
local screen = Instance.new("ScreenGui")
screen.Name = "Wormhole Lab"
screen.Parent = playerGui
local panel = Instance.new("Frame")
panel.BackgroundColor3 = Color3.new(0, 0, 0)
panel.BorderSizePixel = 0
panel.Position = UDim2.new(0, 12, 0, 12)
panel.Size = UDim2.new(0, 300, 0, 28 + #RANGES * 26)
panel.Parent = screen

local shapeLabel = Instance.new("TextLabel")
shapeLabel.BackgroundTransparency = 1
shapeLabel.Position = UDim2.new(0, 8, 0, 4)
shapeLabel.Size = UDim2.new(1, -16, 0, 20)
shapeLabel.TextColor3 = Color3.new(1, 1, 1)
shapeLabel.TextSize = 12
shapeLabel.TextXAlignment = Enum.TextXAlignment.Left
shapeLabel.Parent = panel

local function stepButton(text: string, x: number, y: number, payload: string)
	local button = Instance.new("TextButton")
	button.BackgroundColor3 = Color3.fromRGB(40, 40, 40)
	button.BorderSizePixel = 0
	button.Position = UDim2.new(0, x, 0, y)
	button.Size = UDim2.new(0, 22, 0, 20)
	button.Text = text
	button.TextColor3 = Color3.new(1, 1, 1)
	button.TextSize = 12
	button.Parent = panel
	button.Activated:Connect(function()
		send(payload)
	end)
end

type Row = {Range: Range, Label: TextLabel, Fill: Frame}
local rows: {Row} = {}
for index, range in RANGES do
	local y = 28 + (index - 1) * 26
	local label = Instance.new("TextLabel")
	label.BackgroundTransparency = 1
	label.Position = UDim2.new(0, 8, 0, y)
	label.Size = UDim2.new(0, 110, 0, 20)
	label.TextColor3 = Color3.new(1, 1, 1)
	label.TextSize = 12
	label.TextXAlignment = Enum.TextXAlignment.Left
	label.Parent = panel
	stepButton("-", 120, y, range.Name .. "-")
	local track = Instance.new("TextButton")
	track.BackgroundColor3 = Color3.fromRGB(30, 30, 30)
	track.BorderSizePixel = 0
	track.Position = UDim2.new(0, 146, 0, y)
	track.Size = UDim2.new(0, 120, 0, 20)
	track.Text = ""
	track.Parent = panel
	local fill = Instance.new("Frame")
	fill.BackgroundColor3 = Color3.fromRGB(120, 160, 255)
	fill.BorderSizePixel = 0
	fill.Size = UDim2.new(0, 0, 1, 0)
	fill.Parent = track
	track.Activated:Connect(function()
		local mouse = UserInputService:GetMouseLocation()
		local width = math.max(track.AbsoluteSize.X, 1)
		local fraction = math.clamp((mouse.X - track.AbsolutePosition.X) / width, 0, 1)
		send(string.format("%s=%.3f", range.Name, range.Minimum + fraction * (range.Maximum - range.Minimum)))
	end)
	stepButton("+", 270, y, range.Name .. "+")
	table.insert(rows, {Range = range, Label = label, Fill = fill})
end

-- Shows the values the server last published.
local function refresh()
	local shape = workspace:GetAttribute("WormholeLabShape")
	shapeLabel.Text = `Shape {if typeof(shape) == "string" then shape else "?"}  (Q next, E view)`
	for _, row in rows do
		local value = workspace:GetAttribute(`WormholeLab{row.Range.Name}`)
		local number = if typeof(value) == "number" then value else row.Range.Minimum
		row.Label.Text = string.format("%s %.2f", row.Range.Name, number)
		local fraction = (number - row.Range.Minimum) / (row.Range.Maximum - row.Range.Minimum)
		row.Fill.Size = UDim2.new(math.clamp(fraction, 0, 1), 0, 1, 0)
	end
end
refresh()
for _, name in {"Shape", "Depth", "Squash", "Softness", "Size"} do
	workspace:GetAttributeChangedSignal(`WormholeLab{name}`):Connect(refresh)
end
