--!strict
-- A panel laid out by a list layout with a flex item and modifiers, with its
-- input raised from script. Prints the sizes layout produced.

local screen = Instance.new("ScreenGui")
screen.Name = "Menu"
local player = game:GetService("Players").LocalPlayer
screen.Parent = if player then player:WaitForChild("PlayerGui", 10) :: Instance else game:GetService("StarterGui")

local panel = Instance.new("Frame")
panel.Size = UDim2.fromOffset(300, 200)
panel.BackgroundColor3 = Color3.fromRGB(10, 10, 10)
panel.Parent = screen
local padding = Instance.new("UIPadding")
padding.PaddingTop = UDim.new(0, 8)
padding.PaddingBottom = UDim.new(0, 8)
padding.Parent = panel
local list = Instance.new("UIListLayout")
list.Padding = UDim.new(0, 4)
list.SortOrder = Enum.SortOrder.LayoutOrder
list.Parent = panel

local header = Instance.new("TextLabel")
header.Size = UDim2.new(1, 0, 0, 32)
header.RichText = true
header.Text = "<b>Pause</b> menu"
header.LayoutOrder = 1
header.Parent = panel

local body = Instance.new("TextButton")
body.Size = UDim2.new(1, 0, 0, 0)
body.Text = "Resume"
body.LayoutOrder = 2
body.Parent = panel
local flex = Instance.new("UIFlexItem")
flex.FlexMode = Enum.UIFlexMode.Fill
flex.Parent = body
local corner = Instance.new("UICorner")
corner.CornerRadius = UDim.new(0, 4)
corner.Parent = body
local gradient = Instance.new("UIGradient")
gradient.Rotation = 90
gradient.Color = ColorSequence.new(Color3.new(1, 1, 1), Color3.fromRGB(120, 120, 120))
gradient.Parent = body
local outline = Instance.new("UIStroke")
outline.ApplyStrokeMode = Enum.ApplyStrokeMode.Border
outline.Color = Color3.fromRGB(75, 210, 230)
outline.Parent = body

local drag = Instance.new("UIDragDetector")
drag.DragStyle = Enum.UIDragDetectorDragStyle.TranslateLine
drag.DragAxis = Vector2.new(1, 0)
drag.Parent = panel

body.Activated:Connect(function()
	print("Activated")
end)
drag.DragContinue:Connect(function(x: number, y: number)
	print("DragContinue at", x, y)
end)

task.wait(0.2)
print("header", header.AbsoluteSize, "fits", header.TextFits, "shown as", header.ContentText)
print("flexed button", body.AbsoluteSize)

-- The Virtual* methods raise the signals without moving a pointer or a frame.
body:VirtualLeftClick()
drag:VirtualDragContinue(40, 30, 40, 30)
