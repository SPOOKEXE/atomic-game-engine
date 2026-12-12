--!strict
-- Signal Station: a hilltop plaza at dusk with a game HUD over it. Every
-- interface path this engine has is on screen in one frame.
--
-- Features:
-- - Screen HUD card (`InterfaceExample`): anchored panel, list layout with
--   `LayoutOrder` and `AutomaticSize`, grid of swatches, a clipped strip,
--   corner radii and strokes, left and right text alignment, a close button
--   that disables its collector, a `UIDragDetector` and a `TextBox` with
--   focus and typing.
-- - Controls panel (`ControlsHud`): TextLabel, ImageLabel, TextButton,
--   ImageButton and TextBox, with both buttons activated once by
--   `EmulateClick` before anybody clicks.
-- - Player list (`PlayerList`): one panel per player, written into each
--   player's own `PlayerGui` and kept in step with `Players`.
-- - World interface, built by the companion: a `SurfaceGui` kiosk with a
--   `CanvasGroup`, gradients and a scrolling list of rows, a `BillboardGui`
--   over a moving beacon, and a `ViewportFrame` kiosk with a nested scene.
-- - Procedural sky, atmosphere and clouds; the beacon bobs and turns on
--   Heartbeat, and the HUD clock ticks at ten hertz.
--
-- Run it with `client --script Interface.luau`, or with several players:
--
--     SCENE=Interface.luau scripts/demos/run-local-server.sh 4
--
-- Every handler lives in client/DemoCameras/Interface.client.luau, because
-- player GUI input only reaches the client.
--
-- ## Why the HUD does not animate
--
-- The compiled GUI list is kept until its signature moves (`gui/Compile.hpp`),
-- so a HUD that changed every frame would rebuild every frame and prove nothing
-- about the cache. The HUD clock writes at ten hertz; the 3D world moves freely.

local Lighting = game:GetService("Lighting")
local Players = game:GetService("Players")
local RunService = game:GetService("RunService")

-- The palette, in one place: a literal colour at a point of use is one that
-- cannot be changed without finding every copy.
local INK = Color3.fromRGB(24, 28, 38)
local PANEL = Color3.fromRGB(38, 44, 58)
local RAISED = Color3.fromRGB(52, 60, 78)
local ACCENT = Color3.fromRGB(96, 176, 232)
local PAPER = Color3.fromRGB(232, 236, 244)
local MUTED = Color3.fromRGB(150, 160, 178)

-- The controls panel keeps its own darker palette. `scripts/demos/
-- ui-visual-report.py` reads these exact fills from captured pixels.
local CONTROL_PANEL = Color3.fromRGB(13, 16, 22)
local CONTROL_BORDER = Color3.fromRGB(76, 92, 115)
local CONTROL_CYAN = Color3.fromRGB(92, 224, 232)
local CONTROL_GREEN = Color3.fromRGB(86, 226, 154)
local BLACK = Color3.new(0, 0, 0)
local WHITE = Color3.new(1, 1, 1)

local SWATCHES = {
	Color3.fromRGB(196, 84, 72),
	Color3.fromRGB(214, 158, 74),
	Color3.fromRGB(126, 178, 96),
	Color3.fromRGB(96, 152, 196),
	Color3.fromRGB(150, 118, 190),
	Color3.fromRGB(216, 132, 168),
}

-- --- the place ---------------------------------------------------------------

Lighting.ClockTime = 17.4
Lighting.GeographicLatitude = 38
Lighting.Brightness = 1.8
Lighting.Ambient = Color3.fromRGB(26, 28, 40)
Lighting.OutdoorAmbient = Color3.fromRGB(96, 104, 140)

local sky = Instance.new("SkyboxCompute")
sky.Name = "Station Sun"
sky.SunSize = 0.07
sky.Seed = 23
sky.Parent = Lighting

local atmosphere = Instance.new("AtmosphereProcedural")
atmosphere.Name = "Station Atmosphere"
atmosphere.Density = 0.22
atmosphere.Haze = 1.1
atmosphere.Glare = 0.5
atmosphere.Samples = 12
atmosphere.Parent = Lighting

local clouds = Instance.new("CloudCompute")
clouds.Name = "Station Clouds"
clouds.Cover = 0.4
clouds.Density = 0.6
clouds.WindSpeed = 6
clouds.Parent = Lighting

local function block(name: string, size: Vector3, frame: CFrame, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.CFrame = frame
	part.Color = colour
	part.Anchored = true
	part.Parent = workspace
	return part
end

-- Clear of a baseplate's top face at y = 0: coplanar surfaces do not flicker in
-- this engine, they resolve stably to whichever one the draw order happens to
-- favour. `scripts/demos/zfight-scan.sh` holds the control for that.
local GROUND_LIFT = 0.01

block("Ground", Vector3.new(220, 4, 220), CFrame.new(0, -2 + GROUND_LIFT, 0), Color3.fromRGB(64, 74, 60))
block("Plaza", Vector3.new(30, 0.4, 22), CFrame.new(0, 0.2, -2), Color3.fromRGB(92, 94, 102))

-- The name is the contract: `scene::FindSpawn` looks for exactly this under
-- `Workspace`, and without it every character arrives at the origin inside the
-- floor. Networked players stand here, in front of the kiosks.
block("SpawnLocation", Vector3.new(5, 0.6, 3), CFrame.new(0, 0.5, 5), Color3.fromRGB(70, 96, 74))

-- The two kiosks. Their faces carry the companion's `SurfaceGui`s; `Back` is
-- the +Z face, the one the camera sees.
block("SurfacePanel", Vector3.new(8, 5, 0.4), CFrame.new(-3.6, 3.6, 0), Color3.fromRGB(28, 32, 42))
block("ViewportPanel", Vector3.new(6, 3.4, 0.4), CFrame.new(4, 3.4, 0), Color3.fromRGB(18, 22, 32))
for _, x in { -7.2, 0, 1.4, 6.6 } do
	block("KioskPost", Vector3.new(0.4, 6, 0.4), CFrame.new(x, 3, -0.2), Color3.fromRGB(60, 64, 76))
end

-- Lamp posts around the plaza, so a walking player can tell they have moved.
for index = 1, 4 do
	local x = if index <= 2 then -12 else 12
	local z = if index % 2 == 1 then -12 else -4
	block("Post" .. tostring(index), Vector3.new(0.6, 7, 0.6), CFrame.new(x, 3.5, z), Color3.fromRGB(52, 56, 66))
	local lamp = block("Lamp" .. tostring(index), Vector3.new(1.2, 1.2, 1.2), CFrame.new(x, 7.4, z), Color3.fromRGB(255, 196, 120))
	lamp.EmissiveStrength = 0.4
	local light = Instance.new("PointLight")
	light.Color = Color3.fromRGB(255, 196, 120)
	light.Range = 18
	light.Brightness = 1.5
	light.Parent = lamp
end

-- The beacon the companion's `BillboardGui` labels. It bobs and turns on
-- Heartbeat, so the billboard follows a moving adornee.
local BEACON_HOME = Vector3.new(0, 7.5, -6)
local beacon = block("BillboardMarker", Vector3.new(1.6, 1.6, 1.6), CFrame.new(BEACON_HOME), Color3.fromRGB(230, 120, 76))
beacon.EmissiveStrength = 0.2
block("BeaconMast", Vector3.new(0.5, 6, 0.5), CFrame.new(0, 3, -6), Color3.fromRGB(60, 64, 76))

local beaconTime = 0
RunService.Heartbeat:Connect(function(delta: number)
	beaconTime += delta
	local lift = math.sin(beaconTime * 1.5) * 0.4
	beacon.CFrame = CFrame.new(BEACON_HOME + Vector3.new(0, lift, 0)) * CFrame.Angles(0, beaconTime, 0)
end)

-- --- the HUD card -------------------------------------------------------------

-- **The editing template or this client's live copy, never both.** A
-- `ScreenGui` is only laid out under `StarterGui` or a player's `PlayerGui`
-- (`gui::Layout` enforces Roblox's containment rule). Studio edit mode has no
-- local player and authors the reusable template; a standalone client already
-- has its local player before this script starts, so the interactive
-- instances go straight into the only live tree that client compiles.
-- Connections are runtime state and cloning a template does not clone them.
local localPlayer = Players.LocalPlayer
local hudParent: Instance
if localPlayer then
	local playerGui = localPlayer:FindFirstChild("PlayerGui")
	assert(playerGui, "the local player has no PlayerGui")
	hudParent = playerGui
else
	hudParent = game:GetService("StarterGui")
end

local screen = Instance.new("ScreenGui")
screen.Name = "InterfaceExample"
screen.Parent = hudParent

-- A free panel. Dragging it proves the detector moves its parent without
-- turning the gesture into a button click.
local dragSelector = Instance.new("Frame")
dragSelector.Name = "DragSelector"
dragSelector.Position = UDim2.new(0, 16, 0, 16)
dragSelector.Size = UDim2.new(0, 180, 0, 40)
dragSelector.BackgroundColor3 = ACCENT
dragSelector.BorderSizePixel = 0
dragSelector.Parent = screen

local dragLabel = Instance.new("TextLabel")
dragLabel.Name = "DragLabel"
dragLabel.Size = UDim2.new(1, 0, 1, 0)
dragLabel.BackgroundTransparency = 1
dragLabel.Text = "drag selector"
dragLabel.TextColor3 = INK
dragLabel.TextSize = 18
dragLabel.Parent = dragSelector

local dragCorner = Instance.new("UICorner")
dragCorner.CornerRadius = UDim.new(0, 8)
dragCorner.Parent = dragSelector

local dragDetector = Instance.new("UIDragDetector")
dragDetector.Name = "DragDetector"
dragDetector.DragStyle = Enum.UIDragDetectorDragStyle.TranslatePlane
dragDetector.ResponseStyle = Enum.UIDragDetectorDragStyleResponse.Offset
dragDetector.Parent = dragSelector

-- The card, anchored at its own left centre and placed at the screen's left
-- edge, so it stays vertically centred at any window size. An anchor applied
-- in the wrong direction puts it half its own height out of place.
local card = Instance.new("Frame")
card.Name = "Card"
card.AnchorPoint = Vector2.new(0, 0.5)
card.Position = UDim2.new(0, 16, 0.5, 0)
-- The list owns the height: 44 + 96 + 56 + 52 + 74 of section, four 12-pixel
-- gaps and 16 of padding at each end resolves to 402 pixels.
card.Size = UDim2.new(0, 400, 0, 0)
card.AutomaticSize = Enum.AutomaticSize.Y
card.BackgroundColor3 = PANEL
card.BorderSizePixel = 0
card.Parent = screen

local cardCorner = Instance.new("UICorner")
cardCorner.CornerRadius = UDim.new(0, 12)
cardCorner.Parent = card

local cardStroke = Instance.new("UIStroke")
cardStroke.Color = INK
cardStroke.Thickness = 2
cardStroke.Parent = card

local cardPadding = Instance.new("UIPadding")
cardPadding.PaddingTop = UDim.new(0, 16)
cardPadding.PaddingBottom = UDim.new(0, 16)
cardPadding.PaddingLeft = UDim.new(0, 16)
cardPadding.PaddingRight = UDim.new(0, 16)
cardPadding.Parent = card

-- **The card runs a list layout, so nothing below sets a `Position`.** The
-- sections set only their sizes; a sort that ignored `LayoutOrder`, or a gap
-- applied once instead of between, shows up as a misplaced section.
local cardList = Instance.new("UIListLayout")
cardList.FillDirection = Enum.FillDirection.Vertical
cardList.Padding = UDim.new(0, 12)
cardList.SortOrder = Enum.SortOrder.LayoutOrder
cardList.Parent = card

local function section(name: string, order: number, height: number): Frame
	local frame = Instance.new("Frame")
	frame.Name = name
	frame.LayoutOrder = order
	frame.Size = UDim2.new(1, 0, 0, height)
	frame.BackgroundColor3 = RAISED
	frame.BorderSizePixel = 0
	frame.Parent = card

	local corner = Instance.new("UICorner")
	corner.CornerRadius = UDim.new(0, 8)
	corner.Parent = frame

	return frame
end

-- The title row. Left and Right, deliberately not both defaults: reading the
-- two alignment enums as each other swaps the title and the clock.
local header = section("Header", 1, 44)

local title = Instance.new("TextLabel")
title.Name = "Title"
title.Size = UDim2.new(1, -16, 1, 0)
title.Position = UDim2.new(0, 8, 0, 0)
title.BackgroundTransparency = 1
title.Text = "Signal Station"
title.TextColor3 = PAPER
title.TextSize = 20
title.Font = Enum.Font.Bold
title.TextXAlignment = Enum.TextXAlignment.Left
title.TextYAlignment = Enum.TextYAlignment.Center
title.Parent = header

local clock = Instance.new("TextLabel")
clock.Name = "Clock"
clock.AnchorPoint = Vector2.new(1, 0.5)
clock.Position = UDim2.new(1, -34, 0.5, 0)
clock.Size = UDim2.new(0, 100, 0, 24)
clock.BackgroundTransparency = 1
clock.Text = "0.0 s"
clock.TextColor3 = ACCENT
clock.TextSize = 16
clock.TextXAlignment = Enum.TextXAlignment.Right
clock.Parent = header

-- **`Enabled` on the collector, not `Visible` on the card.** A disabled
-- `ScreenGui` is not laid out at all, so a closed HUD costs nothing per frame.
-- Nothing under it receives input either, so it cannot reopen itself. The
-- controls panel and player list are separate collectors and stay up.
local close = Instance.new("TextButton")
close.Name = "Close"
close.AnchorPoint = Vector2.new(1, 0)
close.Position = UDim2.new(1, -4, 0, 4)
close.Size = UDim2.new(0, 22, 0, 22)
close.BackgroundColor3 = PANEL
close.BorderSizePixel = 0
close.Text = "X"
close.TextColor3 = MUTED
close.TextSize = 13
close.ZIndex = 2
close.Parent = header

local closeCorner = Instance.new("UICorner")
closeCorner.CornerRadius = UDim.new(0, 4)
closeCorner.Parent = close

-- The swatch grid. A wrap that counts cells without counting the padding puts
-- the last column off the panel.
local palette = section("Palette", 2, 96)

local grid = Instance.new("UIGridLayout")
grid.CellSize = UDim2.new(0, 50, 0, 36)
grid.CellPadding = UDim2.new(0, 8, 0, 8)
grid.FillDirectionMaxCells = 6
grid.Parent = palette

local gridPadding = Instance.new("UIPadding")
gridPadding.PaddingTop = UDim.new(0, 10)
gridPadding.PaddingLeft = UDim.new(0, 10)
gridPadding.Parent = palette

for index, colour in SWATCHES do
	local swatch = Instance.new("TextButton")
	swatch.Name = "Swatch" .. tostring(index)
	swatch.LayoutOrder = index

	-- Deliberately wrong and deliberately ignored: a grid decides both axes.
	swatch.Size = UDim2.new(0, 5, 0, 5)

	swatch.BackgroundColor3 = colour
	swatch.BorderSizePixel = 0
	swatch.Text = ""
	swatch.Parent = palette

	local corner = Instance.new("UICorner")
	corner.CornerRadius = UDim.new(0, 6)
	corner.Parent = swatch
end

-- The clipped strip holds content four times its width. A clip that is
-- replaced rather than intersected lets it draw over the card border.
local strip = section("Strip", 3, 56)
strip.ClipsDescendants = true

local wide = Instance.new("Frame")
wide.Name = "Wide"
wide.Position = UDim2.new(0, 12, 0, 12)
wide.Size = UDim2.new(4, 0, 0, 32)
wide.BackgroundColor3 = ACCENT
wide.BorderSizePixel = 0
wide.Parent = strip

local wideCorner = Instance.new("UICorner")
wideCorner.CornerRadius = UDim.new(0, 16)
wideCorner.Parent = wide

local wideLabel = Instance.new("TextLabel")
wideLabel.Name = "WideLabel"
wideLabel.Size = UDim2.new(0, 300, 1, 0)
wideLabel.Position = UDim2.new(0, 14, 0, 0)
wideLabel.BackgroundTransparency = 1
wideLabel.Text = "clipped to the strip, not to the card"
wideLabel.TextColor3 = INK
wideLabel.TextSize = 14
wideLabel.TextXAlignment = Enum.TextXAlignment.Left
wideLabel.Parent = wide

-- The button row, a horizontal list aligned right.
local actions = section("Actions", 4, 52)
actions.BackgroundTransparency = 1

local row = Instance.new("UIListLayout")
row.FillDirection = Enum.FillDirection.Horizontal
row.Padding = UDim.new(0, 10)
row.HorizontalAlignment = Enum.HorizontalAlignment.Right
row.VerticalAlignment = Enum.VerticalAlignment.Center
row.SortOrder = Enum.SortOrder.LayoutOrder
row.Parent = actions

local hint = Instance.new("TextLabel")
hint.Name = "Hint"
hint.LayoutOrder = 1
hint.Size = UDim2.new(0, 160, 0, 20)
hint.BackgroundTransparency = 1
hint.Text = "hover a button"
hint.TextColor3 = MUTED
hint.TextSize = 13
hint.TextXAlignment = Enum.TextXAlignment.Left
hint.Parent = actions

local function button(name: string, order: number, label: string, fill: Color3)
	local made = Instance.new("TextButton")
	made.Name = name
	made.LayoutOrder = order
	made.Size = UDim2.new(0, 84, 0, 32)
	made.BackgroundColor3 = fill
	made.BorderSizePixel = 0
	made.Text = label
	made.TextColor3 = PAPER
	made.TextSize = 15
	made.Parent = actions

	local corner = Instance.new("UICorner")
	corner.CornerRadius = UDim.new(0, 6)
	corner.Parent = made
end

button("Cancel", 2, "Cancel", RAISED)
button("Confirm", 3, "Confirm", ACCENT)

-- The text field. **A `TextBox` is the one element a press does more to than
-- fire an event: it takes the keyboard.** `gui::Router` sets the focused box
-- on a press and releases it on a press elsewhere; the client asks SDL for
-- text only while a box holds focus and `gui::Type` writes `Label::Text`.
-- The status line is a second element so a handler never rewrites the string
-- somebody is editing. The section is `Field`, the box is `Entry`: `--click
-- NAME` finds the first element of that name.
local field = section("Field", 5, 74)

local box = Instance.new("TextBox")
box.Name = "Entry"
box.Size = UDim2.new(1, -16, 0, 28)
box.Position = UDim2.new(0, 8, 0, 8)
box.BackgroundColor3 = PANEL
box.BorderSizePixel = 0
box.Text = ""
box.PlaceholderText = "click here and type"
box.ClearTextOnFocus = false
box.TextColor3 = PAPER
box.TextSize = 13
box.Parent = field

local boxCorner = Instance.new("UICorner")
boxCorner.CornerRadius = UDim.new(0, 6)
boxCorner.Parent = box

local entryStatus = Instance.new("TextLabel")
entryStatus.Name = "EntryStatus"
entryStatus.Size = UDim2.new(1, -16, 0, 20)
entryStatus.Position = UDim2.new(0, 8, 0, 42)
entryStatus.BackgroundTransparency = 1
entryStatus.Text = "not focused"
entryStatus.TextColor3 = MUTED
entryStatus.TextSize = 12
entryStatus.TextXAlignment = Enum.TextXAlignment.Left
entryStatus.Parent = field

-- --- the controls panel -------------------------------------------------------

-- Bottom right, in a collector of its own. Every basic control class once,
-- with a status line the companion writes after its programmatic clicks.
-- `scripts/demos/ui-visual-report.py` measures this panel's regions, so its
-- size and child offsets are fixed pixels.
local controls = Instance.new("ScreenGui")
controls.Name = "ControlsHud"
controls.Parent = hudParent

local panel = Instance.new("Frame")
panel.Name = "InteractionPanel"
panel.AnchorPoint = Vector2.new(1, 1)
panel.Position = UDim2.new(1, -16, 1, -16)
panel.Size = UDim2.new(0, 400, 0, 340)
panel.BackgroundColor3 = CONTROL_PANEL
panel.BorderSizePixel = 0
panel.Parent = controls

local panelStroke = Instance.new("UIStroke")
panelStroke.Color = CONTROL_BORDER
panelStroke.Thickness = 1
panelStroke.Parent = panel

local function controlLabel(name: string, position: UDim2, size: UDim2, text: string, colour: Color3, textSize: number): TextLabel
	local label = Instance.new("TextLabel")
	label.Name = name
	label.Position = position
	label.Size = size
	label.BackgroundTransparency = 1
	label.Text = text
	label.TextColor3 = colour
	label.TextSize = textSize
	label.TextXAlignment = Enum.TextXAlignment.Left
	label.Parent = panel
	return label
end

local function outline(target: Instance, colour: Color3)
	local stroke = Instance.new("UIStroke")
	stroke.Color = colour
	stroke.Thickness = 1
	stroke.Parent = target
end

local controlsTitle = controlLabel("ControlsTitle", UDim2.new(0, 16, 0, 10), UDim2.new(1, -32, 0, 28), "CONTROLS", WHITE, 20)
controlLabel(
	"LabelDetail",
	UDim2.new(0, 16, 0, 40),
	UDim2.new(1, -32, 0, 18),
	"TextLabel, ImageLabel, TextBox, TextButton, ImageButton",
	MUTED,
	12
)

local divider = Instance.new("Frame")
divider.Name = "Divider"
divider.Position = UDim2.new(0, 16, 0, 64)
divider.Size = UDim2.new(1, -32, 0, 1)
divider.BackgroundColor3 = CONTROL_BORDER
divider.BorderSizePixel = 0
divider.Parent = panel

local imageLabel = Instance.new("ImageLabel")
imageLabel.Name = "ImageLabel"
imageLabel.Position = UDim2.new(0, 16, 0, 76)
imageLabel.Size = UDim2.new(0, 104, 0, 104)
imageLabel.BackgroundColor3 = BLACK
imageLabel.BorderSizePixel = 0
imageLabel.Image = "engine.Checker"
imageLabel.Parent = panel
outline(imageLabel, CONTROL_BORDER)

local caption = controlLabel("ImageLabelCaption", UDim2.new(0, 16, 0, 182), UDim2.new(0, 104, 0, 16), "ImageLabel", MUTED, 11)
caption.TextXAlignment = Enum.TextXAlignment.Center

local textButton = Instance.new("TextButton")
textButton.Name = "TextButton"
textButton.Position = UDim2.new(0, 136, 0, 76)
textButton.Size = UDim2.new(0, 248, 0, 40)
textButton.BackgroundColor3 = Color3.fromRGB(28, 46, 62)
textButton.BorderSizePixel = 0
textButton.Text = "TEXT BUTTON"
textButton.TextColor3 = WHITE
textButton.TextSize = 17
textButton.Parent = panel
outline(textButton, CONTROL_CYAN)

local imageButton = Instance.new("ImageButton")
imageButton.Name = "ImageButton"
imageButton.Position = UDim2.new(0, 136, 0, 124)
imageButton.Size = UDim2.new(0, 120, 0, 44)
imageButton.BackgroundColor3 = BLACK
imageButton.BorderSizePixel = 0
imageButton.Image = "engine.Checker"
imageButton.Parent = panel
outline(imageButton, CONTROL_CYAN)

local textBox = Instance.new("TextBox")
textBox.Name = "TextBox"
textBox.Position = UDim2.new(0, 16, 0, 204)
textBox.Size = UDim2.new(1, -32, 0, 36)
textBox.BackgroundColor3 = BLACK
textBox.BorderSizePixel = 0
textBox.ClearTextOnFocus = false
textBox.PlaceholderText = "TextBox accepts input"
textBox.Text = "TextBox component"
textBox.TextColor3 = WHITE
textBox.TextSize = 15
textBox.TextXAlignment = Enum.TextXAlignment.Left
textBox.Parent = panel
outline(textBox, CONTROL_BORDER)

controlLabel("InteractionStatus", UDim2.new(0, 16, 0, 248), UDim2.new(1, -32, 0, 24), "WAITING FOR CLIENT", CONTROL_GREEN, 16)

local detail = controlLabel(
	"Detail",
	UDim2.new(0, 16, 0, 276),
	UDim2.new(1, -32, 0, 32),
	"Each button starts with one programmatic activation. Clicks add to its own count.",
	MUTED,
	12
)
detail.TextWrapped = true
detail.TextYAlignment = Enum.TextYAlignment.Top

controlLabel("EventStatus", UDim2.new(0, 16, 0, 310), UDim2.new(1, -32, 0, 22), "READY", CONTROL_CYAN, 14)

-- The scene fails loudly if a property reaches the wrong component.
assert(controlsTitle.Text == "CONTROLS", "TextLabel did not retain text")
assert(imageLabel.Image == "engine.Checker", "ImageLabel did not retain image")
assert(textButton.Text == "TEXT BUTTON", "TextButton did not retain text")
assert(imageButton.Image == "engine.Checker", "ImageButton did not retain image")
assert(textBox.Text == "TextBox component", "TextBox did not retain text")

-- --- the player list ----------------------------------------------------------

-- **Built into every player's own `PlayerGui`, not `StarterGui`.** `StarterGui`
-- is a template that `gui::ResetPlayerGui` clones at spawn, so a row added to
-- it after somebody joined never reaches their copy. A `PlayerGui` is private
-- to its player on the wire (`scene::PlayerOwning`), so writing each player's
-- copy is both live and correctly scoped. A dedicated server hosting this
-- scene keeps every client's list current and no client sees another's panel.

local ROW_HEIGHT = 28
local LIST_WIDTH = 260
local ROW = Color3.fromRGB(44, 50, 64)
local MINE = Color3.fromRGB(52, 78, 104)

-- Builds an empty panel into one player's own container and returns the
-- frame the rows go under.
local function buildPlayerPanel(container: Instance): Frame
	local list = Instance.new("ScreenGui")
	list.Name = "PlayerList"

	-- False, so the panel survives a respawn instead of being destroyed and
	-- re-cloned every life by `gui::ResetPlayerGui`.
	list.ResetOnSpawn = false
	list.Parent = container

	local listCard = Instance.new("Frame")
	listCard.Name = "PlayerCard"
	listCard.AnchorPoint = Vector2.new(1, 0)
	listCard.Position = UDim2.new(1, -16, 0, 16)
	listCard.Size = UDim2.new(0, LIST_WIDTH, 0, 44)
	listCard.BackgroundColor3 = PANEL
	listCard.BorderSizePixel = 0
	listCard.Parent = list

	local corner = Instance.new("UICorner")
	corner.CornerRadius = UDim.new(0, 10)
	corner.Parent = listCard

	local stroke = Instance.new("UIStroke")
	stroke.Color = INK
	stroke.Thickness = 2
	stroke.Parent = listCard

	local padding = Instance.new("UIPadding")
	padding.PaddingTop = UDim.new(0, 10)
	padding.PaddingBottom = UDim.new(0, 10)
	padding.PaddingLeft = UDim.new(0, 10)
	padding.PaddingRight = UDim.new(0, 10)
	padding.Parent = listCard

	-- `LayoutOrder`, not creation order: a player leaving destroys a row from
	-- the middle, and the list must not reshuffle when that happens.
	local layout = Instance.new("UIListLayout")
	layout.FillDirection = Enum.FillDirection.Vertical
	layout.Padding = UDim.new(0, 4)
	layout.SortOrder = Enum.SortOrder.LayoutOrder
	layout.Parent = listCard

	local heading = Instance.new("TextLabel")
	heading.Name = "PlayerHeading"
	heading.LayoutOrder = 0
	heading.Size = UDim2.new(1, 0, 0, 24)
	heading.BackgroundTransparency = 1
	heading.Text = "Players"
	heading.TextColor3 = ACCENT
	heading.TextSize = 18
	heading.Font = Enum.Font.Bold
	heading.TextXAlignment = Enum.TextXAlignment.Left
	heading.Parent = listCard

	local rows = Instance.new("Frame")
	rows.Name = "Rows"
	rows.LayoutOrder = 1
	rows.Size = UDim2.new(1, 0, 0, 0)
	rows.BackgroundTransparency = 1
	rows.Parent = listCard

	local rowList = Instance.new("UIListLayout")
	rowList.FillDirection = Enum.FillDirection.Vertical
	rowList.Padding = UDim.new(0, 4)
	rowList.SortOrder = Enum.SortOrder.LayoutOrder
	rowList.Parent = rows

	return rows
end

-- One name in the list. The viewing player's own row is tinted: with two
-- clients called `Player1` and `Player2` nothing else says which one you are.
local function buildRow(rows: Frame, order: number, name: string, mine: boolean)
	local entry = Instance.new("Frame")
	entry.Name = "Row" .. tostring(order)
	entry.LayoutOrder = order
	entry.Size = UDim2.new(1, 0, 0, ROW_HEIGHT)
	entry.BackgroundColor3 = if mine then MINE else ROW
	entry.BorderSizePixel = 0
	entry.Parent = rows

	local corner = Instance.new("UICorner")
	corner.CornerRadius = UDim.new(0, 6)
	corner.Parent = entry

	local label = Instance.new("TextLabel")
	label.Name = "Name"
	label.Position = UDim2.new(0, 8, 0, 0)
	label.Size = UDim2.new(1, -16, 1, 0)
	label.BackgroundTransparency = 1
	label.Text = name
	label.TextColor3 = if mine then PAPER else MUTED
	label.TextSize = 15
	label.TextXAlignment = Enum.TextXAlignment.Left
	label.TextYAlignment = Enum.TextYAlignment.Center
	label.Parent = entry
end

-- The rows frame each player is looking at, so a panel is built once.
local panels: { [Instance]: Frame } = {}

local function existingRows(container: Instance): Frame?
	local list = container:FindFirstChild("PlayerList")
	if list == nil or not list:IsA("ScreenGui") then
		return nil
	end
	local listCard = list:FindFirstChild("PlayerCard")
	if listCard == nil or not listCard:IsA("Frame") then
		return nil
	end
	local rows = listCard:FindFirstChild("Rows")
	if rows == nil or not rows:IsA("Frame") then
		return nil
	end
	return rows :: Frame
end

-- `GetPlayers` hands back `{ Instance }`, so each caller casts once at the
-- loop rather than at every member read.
local function panelFor(player: Player): Frame?
	local existing = panels[player]
	if existing and existing.Parent ~= nil then
		return existing
	end
	panels[player] = nil

	local container = player.PlayerGui
	if not container then
		return nil
	end

	local rows = existingRows(container)
	if rows == nil then
		local stale = container:FindFirstChild("PlayerList")
		if stale ~= nil then
			stale:Destroy()
		end
		rows = buildPlayerPanel(container)
	end
	panels[player] = rows
	return rows
end

-- Rebuilds one player's rows from the current list. Rebuilt whole rather than
-- diffed: a handful of rows changes only when somebody joins or leaves, and
-- `gui::Compiled` keeps the draw list until its signature moves.
local function refresh(player: Player)
	local rows = panelFor(player)
	if not rows then
		return
	end

	for _, child in rows:GetChildren() do
		-- The layout is a child too; only the row frames go.
		if child:IsA("Frame") then
			child:Destroy()
		end
	end

	local order = 0
	for _, entry in Players:GetPlayers() do
		local other = entry :: Player
		order += 1
		buildRow(rows, order, other.Name, other == player)
	end

	local listCard = rows.Parent :: Frame?
	if listCard then
		-- The header, the padding and one row height per player.
		listCard.Size = UDim2.new(0, LIST_WIDTH, 0, 44 + order * (ROW_HEIGHT + 4))
	end
end

local function refreshEverybody()
	for _, entry in Players:GetPlayers() do
		refresh(entry :: Player)
	end
end

-- Everybody's list changes when anybody joins or leaves.
Players.PlayerAdded:Connect(function(_player: Instance)
	refreshEverybody()
end)

Players.PlayerRemoving:Connect(function(player: Instance)
	-- Dropped first, so the departing player's panel is not rebuilt into a
	-- container that is about to be destroyed.
	panels[player] = nil
	refreshEverybody()
end)

-- Whoever is already here: a hosted world admits players before this loads.
refreshEverybody()

-- **Kept in step on a clock as well as on the signals.** A player's
-- `PlayerGui` may not exist on the tick `PlayerAdded` fires, so a rebuild that
-- only ran from the signal could leave the first player with no panel.
local sinceRefresh = 0.0
RunService.Heartbeat:Connect(function(delta: number)
	sinceRefresh += delta
	if sinceRefresh < 1.0 then
		return
	end
	sinceRefresh = 0.0

	for _, entry in Players:GetPlayers() do
		local rows = panels[entry]
		if not rows or rows.Parent == nil then
			refreshEverybody()
			return
		end
	end
end)

-- --- the camera ---------------------------------------------------------------

-- Framed so the kiosks and the beacon sit in the strip between the HUD's left
-- card and right column.
local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local demoCamera = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
demoCamera:SetAttribute("Name", "StationCamera")
demoCamera:SetAttribute("FieldOfView", 62)
demoCamera:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(-0.3, 7, 24), Vector3.new(-0.3, 4, 0)))
