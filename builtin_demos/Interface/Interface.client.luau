--!strict
-- Client half of Signal Station (Interface.luau). The scene builds the place,
-- the HUD and the player list; this script owns the camera, every handler on
-- the player's own HUD copy, and the world interface (surface, billboard and
-- viewport collectors), which each player builds and clicks locally.

local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local player = Players.LocalPlayer
if player == nil then
	return
end
local playerGui = player:WaitForChild("PlayerGui", 10)
assert(playerGui ~= nil, "PlayerGui did not arrive")

local function child(parent: Instance, name: string): Instance
	local found = parent:WaitForChild(name, 10)
	assert(found ~= nil, name .. " did not arrive")
	return found :: Instance
end

-- Source replacement releases what this script published, including trees
-- parented under shared parts.
local function publish(name: string, value: Instance)
	local marker = Instance.new("ObjectValue")
	marker.Name = name
	marker.Value = value
	marker.Parent = script
end

-- --- the camera ---------------------------------------------------------------

local frame = script:GetAttribute("CFrame")
if typeof(frame) == "CFrame" then
	local camera = Instance.new("Camera")
	local name = script:GetAttribute("Name")
	camera.Name = if type(name) == "string" then name else "Camera"
	camera.CFrame = frame
	local fieldOfView = script:GetAttribute("FieldOfView")
	if type(fieldOfView) == "number" then
		camera.FieldOfView = fieldOfView
	end
	camera.CameraSubject = nil
	camera.Parent = workspace
	workspace.CurrentCamera = camera
	camera.CameraType = Enum.CameraType.Scriptable
	publish("PublishedCamera", camera)
end

-- --- the HUD card ---------------------------------------------------------------

local screen = child(playerGui, "InterfaceExample") :: ScreenGui
local card = child(screen, "Card") :: Frame
local header = child(card, "Header")
local palette = child(card, "Palette")
local actions = child(card, "Actions")
local field = child(card, "Field")
local clock = child(header, "Clock") :: TextLabel
local close = child(header, "Close") :: TextButton
local hint = child(actions, "Hint") :: TextLabel
local confirm = child(actions, "Confirm") :: TextButton
local cancel = child(actions, "Cancel") :: TextButton
local box = child(field, "Entry") :: TextBox
local entryStatus = child(field, "EntryStatus") :: TextLabel

-- The swatches are made in a loop by the scene; connecting each proves a
-- generated element is indistinguishable from a named one.
local swatches: { TextButton } = {}
for index = 1, 6 do
	table.insert(swatches, child(palette, "Swatch" .. tostring(index)) :: TextButton)
end
local accent = confirm.BackgroundColor3
local resting = card.BackgroundColor3

local picked = resting
local clicks = 0

local function refreshCard()
	hint.Text = string.format("%d click%s", clicks, clicks == 1 and "" or "s")
	card.BackgroundColor3 = picked
end

for index, swatch in swatches do
	swatch.Activated:Connect(function()
		-- The line `just client-smoke` reads back to prove a click landed.
		print("interface: swatch " .. tostring(index) .. " activated")
		picked = swatch.BackgroundColor3
		clicks += 1
		refreshCard()
	end)
end

confirm.Activated:Connect(function()
	clicks += 1
	-- The card takes the accent, the one colour nothing else sets it to.
	picked = accent
	refreshCard()
end)

cancel.Activated:Connect(function()
	clicks = 0
	picked = resting
	refreshCard()
end)

-- `GetFocusedTextBox()` is the same fact as the signal, asked for rather than
-- listened to: a focus that fires and stores nothing reads `nil` here.
box.Focused:Connect(function()
	local held = UserInputService:GetFocusedTextBox()
	entryStatus.Text = string.format("focused · service says %s", held and held.Name or "nil")
end)

-- `enterPressed` is true when Return released the box, false when a press
-- somewhere else did.
box.FocusLost:Connect(function(enterPressed: boolean)
	entryStatus.Text = string.format("released · enterPressed=%s · text %q", tostring(enterPressed), box.Text)
end)

close.Activated:Connect(function()
	screen.Enabled = false
end)

-- `MouseEnter` carries `(x, y)` in canvas pixels, which is the Roblox signature.
confirm.MouseEnter:Connect(function(x: number, y: number)
	hint.Text = string.format("confirm @ %d, %d", x, y)
end)

confirm.MouseLeave:Connect(function()
	refreshCard()
end)

refreshCard()

-- A tenth of a second, not a frame: the compiled list is kept while its
-- signature holds, so writing every frame would rebuild every frame.
local elapsed = 0
local shown = -1
RunService.Heartbeat:Connect(function(delta: number)
	elapsed += delta
	local tenths = math.floor(elapsed * 10)
	if tenths ~= shown then
		shown = tenths
		clock.Text = string.format("%.1f s", tenths / 10)
	end
end)

-- --- the controls panel ---------------------------------------------------------

local controls = child(playerGui, "ControlsHud")
local panel = child(controls, "InteractionPanel")
local textButton = child(panel, "TextButton") :: TextButton
local imageButton = child(panel, "ImageButton") :: ImageButton
local textBox = child(panel, "TextBox") :: TextBox
local status = child(panel, "InteractionStatus") :: TextLabel
local eventStatus = child(panel, "EventStatus") :: TextLabel

local textClicks = 0
local imageClicks = 0

local function refreshStatus()
	status.Text = string.format("PASS  TextButton %d   ImageButton %d", textClicks, imageClicks)
end

local function showEvent(name: string)
	eventStatus.Text = name
end

textButton.Activated:Connect(function()
	textClicks += 1
	refreshStatus()
	showEvent("TextButton activated")
end)

imageButton.Activated:Connect(function()
	imageClicks += 1
	refreshStatus()
	showEvent("ImageButton activated")
end)

textButton.MouseEnter:Connect(function()
	showEvent("TextButton hover")
end)

textButton.MouseButton1Down:Connect(function()
	showEvent("TextButton down")
end)

textButton.MouseButton1Up:Connect(function()
	showEvent("TextButton up")
end)

textBox.Focused:Connect(function()
	showEvent("TextBox focused")
end)

textBox.FocusLost:Connect(function()
	showEvent("TextBox focus lost")
end)

-- Both programmatic routes first, so the status reads PASS before anybody
-- clicks and the counters are the visible proof they fired.
textButton:EmulateClick()
imageButton:EmulateClick()
assert(textClicks == 1 and imageClicks == 1, "a button did not emulate its click")
showEvent("READY")

-- --- the world interface ---------------------------------------------------------

local pane = child(workspace, "SurfacePanel") :: Part
local marker = child(workspace, "BillboardMarker") :: Part
local previewPane = child(workspace, "ViewportPanel") :: Part

-- The kiosk: a lit, rounded, gradient card with a scrolling list of rows.
local surface = Instance.new("SurfaceGui")
surface.Name = "WorldControls"
surface.Adornee = pane
surface.Face = Enum.NormalId.Back
surface.SizingMode = Enum.SurfaceSizingMode.PixelsPerStud
surface.PixelsPerStud = 64
surface.LightInfluence = 0.55
surface.Brightness = 1.15

-- **A surface gui takes no pointer unless it says so**, Roblox's default: an
-- interactive surface intercepts every click crossing its plane, so it is
-- opt-in, and it is why the rows below are clickable.
surface.Active = true
surface.MaxDistance = 220
surface.ZOffset = 0.02
surface.Parent = pane
publish("PublishedRoot", surface)

local surfaceCard = Instance.new("CanvasGroup")
surfaceCard.Name = "TintedGroup"
surfaceCard.Size = UDim2.new(1, -32, 1, -32)
surfaceCard.Position = UDim2.new(0, 16, 0, 16)
surfaceCard.BackgroundColor3 = Color3.fromRGB(34, 48, 70)
surfaceCard.BorderSizePixel = 0
surfaceCard.GroupColor3 = Color3.fromRGB(220, 238, 255)
surfaceCard.GroupTransparency = 0.05
surfaceCard.Parent = surface

local surfaceCorner = Instance.new("UICorner")
surfaceCorner.CornerRadius = UDim.new(0, 20)
surfaceCorner.Parent = surfaceCard

-- The card is a `CanvasGroup` with no text of its own, so the stroke outlines
-- the rectangle.
local surfaceStroke = Instance.new("UIStroke")
surfaceStroke.Color = Color3.fromRGB(90, 190, 255)
surfaceStroke.Thickness = 4
surfaceStroke.ApplyStrokeMode = Enum.ApplyStrokeMode.Border
surfaceStroke.Parent = surfaceCard

-- One gradient on the card and one on its outline: the same class parented one
-- level apart, so the outline fades along its length.
local cardRamp = Instance.new("UIGradient")
cardRamp.Color = ColorSequence.new(Color3.fromRGB(255, 255, 255), Color3.fromRGB(150, 190, 240))
cardRamp.Rotation = 90
cardRamp.Parent = surfaceCard

local strokeRamp = Instance.new("UIGradient")
strokeRamp.Transparency = NumberSequence.new(0, 0.85)
strokeRamp.Parent = surfaceStroke

local surfaceTitle = Instance.new("TextLabel")
surfaceTitle.Name = "SurfaceTitle"
surfaceTitle.Size = UDim2.new(1, -32, 0, 90)
surfaceTitle.Position = UDim2.new(0, 16, 0, 12)
surfaceTitle.BackgroundTransparency = 1
surfaceTitle.RichText = true
surfaceTitle.Text = '<b>STATION BOARD</b>\n<font color="#5ABEFF">rounded</font>, lit, <i>clipped</i>'
surfaceTitle.TextColor3 = Color3.new(1, 1, 1)
surfaceTitle.TextStrokeColor3 = Color3.new(0, 0, 0)
surfaceTitle.TextStrokeTransparency = 0.15
surfaceTitle.TextWrapped = true
surfaceTitle.TextSize = 28
surfaceTitle.Font = Enum.Font.Bold
surfaceTitle.Parent = surfaceCard

-- The canvas grows to the rows, and the bar reserves its strip so the list does
-- not shift sideways the first time it overflows.
local scroller = Instance.new("ScrollingFrame")
scroller.Name = "SurfaceScroller"
scroller.Size = UDim2.new(1, -32, 1, -126)
scroller.Position = UDim2.new(0, 16, 0, 106)
scroller.BackgroundColor3 = Color3.fromRGB(20, 26, 38)
scroller.BorderSizePixel = 0
scroller.CanvasPosition = Vector2.new(0, 70)
scroller.ScrollBarThickness = 12
scroller.ScrollBarImageColor3 = Color3.fromRGB(90, 190, 255)
scroller.AutomaticCanvasSize = Enum.AutomaticSize.Y
scroller.CanvasSize = UDim2.new()
scroller.VerticalScrollBarInset = Enum.ScrollBarInset.Always
scroller.Parent = surfaceCard

local scrollList = Instance.new("UIListLayout")
scrollList.Padding = UDim.new(0, 10)
scrollList.Parent = scroller

for index = 1, 7 do
	local rowButton = Instance.new("TextButton")
	rowButton.Name = "WorldButton" .. tostring(index)
	rowButton.Size = UDim2.new(1, -24, 0, 54)
	rowButton.BackgroundColor3 = if index % 2 == 0 then Color3.fromRGB(56, 80, 110) else Color3.fromRGB(46, 64, 90)
	rowButton.BorderSizePixel = 0
	rowButton.Text = "platform " .. tostring(index)
	rowButton.TextColor3 = Color3.new(1, 1, 1)
	rowButton.TextSize = 21
	rowButton.Parent = scroller

	local corner = Instance.new("UICorner")
	corner.CornerRadius = UDim.new(0, 12)
	corner.Parent = rowButton
end

-- The billboard over the beacon. Stepped, so the label stops re-fitting every
-- frame somebody walks: it changes size in visible jumps.
local billboard = Instance.new("BillboardGui")
billboard.Name = "MarkerLabel"
billboard.Adornee = marker
billboard.Size = UDim2.new(4, 0, 1.4, 0)
billboard.StudsOffset = Vector3.new(0, 2.2, 0)
billboard.MaxDistance = 80
billboard.LightInfluence = 0.25
billboard.AlwaysOnTop = false
billboard.DistanceStep = 4
billboard.Brightness = 1.1
billboard.SizeOffset = Vector2.new(0, -0.25)
billboard.Parent = marker
publish("PublishedRoot", billboard)

local bubble = Instance.new("TextLabel")
bubble.Name = "Bubble"
bubble.Size = UDim2.new(1, 0, 1, 0)
bubble.BackgroundColor3 = Color3.fromRGB(232, 238, 248)
bubble.BorderSizePixel = 0
bubble.Text = "BEACON"
bubble.TextColor3 = Color3.fromRGB(24, 30, 42)
bubble.TextScaled = true
bubble.Font = Enum.Font.Bold
bubble.Parent = billboard

local bubbleCorner = Instance.new("UICorner")
bubbleCorner.CornerRadius = UDim.new(0, 14)
bubbleCorner.Parent = bubble

-- The second kiosk: a `ViewportFrame` drawing a nested `WorldModel` with its
-- own camera and light.
local previewSurface = Instance.new("SurfaceGui")
previewSurface.Name = "ViewportSurface"
previewSurface.Adornee = previewPane
previewSurface.Face = Enum.NormalId.Back
previewSurface.CanvasSize = Vector2.new(640, 360)
previewSurface.Parent = previewPane
publish("PublishedRoot", previewSurface)

local viewport = Instance.new("ViewportFrame")
viewport.Name = "NestedScene"
viewport.Size = UDim2.new(1, 0, 1, 0)
viewport.BackgroundColor3 = Color3.fromRGB(14, 18, 28)
viewport.BorderSizePixel = 0
viewport.Ambient = Color3.fromRGB(120, 136, 166)
viewport.LightColor = Color3.fromRGB(255, 220, 180)
viewport.LightDirection = Vector3.new(-1, -1, -1)
viewport.Parent = previewSurface

local viewportCorner = Instance.new("UICorner")
viewportCorner.CornerRadius = UDim.new(0, 16)
viewportCorner.Parent = viewport

local viewportStroke = Instance.new("UIStroke")
viewportStroke.Color = Color3.fromRGB(100, 190, 255)
viewportStroke.Thickness = 2
viewportStroke.Parent = viewport

local previewWorld = Instance.new("WorldModel")
previewWorld.Name = "PreviewWorld"
previewWorld.Parent = viewport

local previewCamera = Instance.new("Camera")
previewCamera.Name = "PreviewCamera"
previewCamera.CFrame = CFrame.lookAt(Vector3.new(7, 5, 9), Vector3.new(0, 0, 0))
previewCamera.Parent = previewWorld
viewport.CurrentCamera = previewCamera

local previewFloor = Instance.new("Part")
previewFloor.Name = "PreviewFloor"
previewFloor.Anchored = true
previewFloor.Size = Vector3.new(9, 0.5, 7)
previewFloor.CFrame = CFrame.new(Vector3.new(0, -1.5, 0))
previewFloor.Color = Color3.fromRGB(54, 62, 82)
previewFloor.Parent = previewWorld

local previewCube = Instance.new("Part")
previewCube.Name = "PreviewCube"
previewCube.Anchored = true
previewCube.Size = Vector3.new(2.5, 2.5, 2.5)
previewCube.CFrame = CFrame.new(Vector3.new(0, 0, 0))
previewCube.Color = Color3.fromRGB(96, 190, 238)
previewCube.Parent = previewWorld

local viewportCaption = Instance.new("TextLabel")
viewportCaption.Name = "ViewportCaption"
viewportCaption.Size = UDim2.new(1, 0, 0, 30)
viewportCaption.Position = UDim2.new(0, 0, 1, -30)
viewportCaption.BackgroundColor3 = Color3.fromRGB(12, 16, 24)
viewportCaption.BackgroundTransparency = 0.2
viewportCaption.BorderSizePixel = 0
viewportCaption.Text = "VIEWPORT FRAME"
viewportCaption.TextColor3 = Color3.new(1, 1, 1)
viewportCaption.TextSize = 16
viewportCaption.Font = Enum.Font.Bold
viewportCaption.ZIndex = 2
viewportCaption.Parent = viewport
