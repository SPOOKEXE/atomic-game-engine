--!strict
-- The camera of Derelict.luau and what lies over its picture: bars, black, the title and
-- film grain. The scene writes on the `DerelictFilm` folder where the camera is and how much
-- of each thing shows, and nobody who watches steers it. A few keys step and stop the film.
--
-- The attribute `Bars` of this script is the shape of the picture the bars leave, width
-- over height, 2.2 unless given. 0 is none.
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local GRAIN_SIDE = 256

local player = Players.LocalPlayer :: Player?
if player == nil then
	return
end
local found = player:WaitForChild("PlayerGui", 10)
assert(found ~= nil, "PlayerGui did not arrive")
local playerGui: Instance = found
local arrived = ReplicatedStorage:WaitForChild("DerelictFilm", 30)
assert(arrived ~= nil, "the film did not arrive")
local film: Instance = arrived

-- Chat and any other interface of the engine is no part of a film.
local function quiet(screen: Instance)
	if screen:IsA("ScreenGui") and screen.Name ~= "DerelictOverlay" then
		(screen :: ScreenGui).Enabled = false
	end
end
for _, screen in playerGui:GetChildren() do
	quiet(screen)
end
playerGui.ChildAdded:Connect(quiet)

local overlay = Instance.new("ScreenGui")
overlay.Name = "DerelictOverlay"
overlay.IgnoreGuiInset = true
overlay.ResetOnSpawn = false
overlay.DisplayOrder = 100

local function sheet(name: string, order: number): Frame
	local frame = Instance.new("Frame")
	frame.Name = name
	frame.BackgroundColor3 = Color3.new()
	frame.BorderSizePixel = 0
	frame.Size = UDim2.fromScale(1, 1)
	frame.ZIndex = order
	frame.Parent = overlay
	return frame
end

-- Grain as thin black and white specks. The picture is laid over and over, and moved by a
-- different step each film frame, so one small image is enough.
local noise = Instance.new("EditableImage")
noise.Name = "DerelictGrain"
noise.Parent = overlay
noise:Resize(GRAIN_SIDE, GRAIN_SIDE)
local dice = Random.new(209)
local pixels = buffer.create(GRAIN_SIDE * GRAIN_SIDE * 4)
for offset = 0, buffer.len(pixels) - 4, 4 do
	-- The sum of three throws is near enough a bell, as grain is.
	local speck = (dice:NextNumber() + dice:NextNumber() + dice:NextNumber()) / 1.5 - 1
	local shade = if speck > 0 then 0xFFFFFF else 0
	buffer.writeu32(pixels, offset, bit32.bor(shade, bit32.lshift(math.floor(math.abs(speck) * 255), 24)))
end
noise:FromBuffer(pixels)
local grain = Instance.new("ImageLabel")
grain.Name = "Grain"
grain.BackgroundTransparency = 1
grain.Image = noise.ContentId
grain.ScaleType = Enum.ScaleType.Tile
grain.TileSize = UDim2.fromOffset(GRAIN_SIDE, GRAIN_SIDE)
grain.Size = UDim2.new(1, GRAIN_SIDE, 1, GRAIN_SIDE)
grain.ImageTransparency = 1
grain.ZIndex = 1
grain.Parent = overlay

local black = sheet("Black", 2)
local top, bottom = sheet("TopBar", 4), sheet("BottomBar", 4)
bottom.AnchorPoint = Vector2.new(0, 1)
bottom.Position = UDim2.fromScale(0, 1)

-- A line of type, wide set with thin spaces between the letters. It stands to the right, where shot
-- 14 has empty sky under the head of the station, clear of the broken ring and above the aurora.
local function lettering(name: string, attribute: string, y: number, height: number, gap: string, colour: Color3): TextLabel
	local label = Instance.new("TextLabel")
	label.Name = name
	label.BackgroundTransparency = 1
	label.AnchorPoint = Vector2.new(0.5, 0.5)
	label.Position = UDim2.fromScale(0.8, y)
	label.Size = UDim2.fromScale(0.4, height)
	label.TextColor3 = colour
	label.TextTransparency = 1
	label.TextStrokeTransparency = 1
	label.ZIndex = 3
	local text = film:GetAttribute(attribute)
	label.Text = table.concat(string.split(if type(text) == "string" then text else "", ""), gap)
	label.Parent = overlay
	return label
end
local title = lettering("Title", "TitleText", 0.41, 0.12, "  ", Color3.fromRGB(226, 228, 230))
local line = lettering("Line", "LineText", 0.49, 0.05, " ", Color3.fromRGB(242, 190, 126))
overlay.Parent = playerGui

local wanted = script:GetAttribute("Bars")
local shape = if type(wanted) == "number" then wanted else 2.2

local function read(name: string): number
	local value = film:GetAttribute(name)
	return if type(value) == "number" then value else 0
end

-- Two cameras take turns, a shot each. A view that is given another camera forgets the
-- frames before, so no ghost of the last shot is left even where two shots stand close.
local cameras: { Camera } = {}
for index = 1, 2 do
	local camera = Instance.new("Camera")
	camera.Name = "FilmCamera" .. index
	camera.CameraSubject = nil
	camera.Parent = workspace
	cameras[index] = camera
	local published = Instance.new("ObjectValue")
	published.Name = "PublishedCamera"
	published.Value = camera
	published.Parent = script
end
workspace.CurrentCamera = cameras[1]
cameras[1].CameraType, cameras[2].CameraType = Enum.CameraType.Scriptable, Enum.CameraType.Scriptable

local control = film:WaitForChild("Control", 10) :: RemoteEvent?

-- The engine draws a part on its way from the last tick to this one and a camera where it was put.
-- An eye that flies along with a cockpit has to go the same way, or the cockpit shakes. How far on
-- its way a frame is nobody says, so a part no one sees steps a metre to and fro, once a tick,
-- and is asked where it is drawn.
local pace = Instance.new("Part")
pace.Name = "DerelictPace"
pace.Anchored, pace.Visible, pace.CastShadow = true, false, false
pace.CanCollide, pace.CanQuery, pace.CanTouch = false, false, false
pace.CFrame = CFrame.new(0, -900, 9000)
pace.Parent = workspace
RunService.Heartbeat:Connect(function()
	pace.CFrame = CFrame.new(if pace.CFrame.X > 0.5 then 0 else 1, -900, 9000)
end)

-- How much of its way from the last tick to this one a part has gone in this frame, 0 to 1.
local function gone(): number
	return 1 - math.clamp(math.abs(pace:GetRenderCFrame().X - pace.CFrame.X), 0, 1)
end

local lastCut = 0
local framesSinceCut = 0
local turn = 1
-- After the tick that moved the scene and before the frame that shows it, so camera and
-- scene are of one moment.
RunService:BindToRenderStep("DerelictCamera", Enum.RenderPriority.Camera, function()
	local cut = read("Cut")
	local view = film:GetAttribute("View")
	if cut == 0 or typeof(view) ~= "CFrame" then
		return
	end
	-- By turns and not by the number of the cut, as there may be two cuts between two frames.
	if cut ~= lastCut then
		turn = 3 - turn
	end
	local camera = cameras[turn]
	framesSinceCut += 1
	if cut ~= lastCut then
		lastCut = cut
		framesSinceCut = 0
		camera.NearPlaneZ, camera.FarPlaneZ = read("Near"), read("Far")
		local hide = film:GetAttribute("Hide")
		camera.HideTags = if type(hide) == "string" then hide else ""
		workspace.CurrentCamera = camera
	end
	-- The eye goes with the parts and turns by whole ticks: the planet is drawn by a pass that
	-- knows only the turn of the tick and would swim against a blend.
	local from = film:GetAttribute("From")
	local eye = if typeof(from) == "Vector3" then from:Lerp(view.Position, gone()) else view.Position
	camera.CFrame = view.Rotation + eye
	camera.FieldOfView = read("Fov")
	-- `client --capture-sequence` writes these beside each frame, which says what it is of.
	camera:SetAttribute("Shot", read("Shot"))
	camera:SetAttribute("Seconds", read("Seconds"))
	camera:SetAttribute("Held", film:GetAttribute("Held") == true)
	-- The film waits behind black until each shot has been drawn so many times.
	if control ~= nil and film:GetAttribute("Warm") == true then
		control:FireServer("Drawn", framesSinceCut, cut)
	end
end)

local lastTick, lastHeight = -1, 0
RunService.RenderStepped:Connect(function()
	local size = overlay.AbsoluteSize
	if size.X > 0 and size.Y > 0 then
		local bar = if shape > 0 then math.max((1 - size.X / size.Y / shape) / 2, 0) else 0
		top.Size, bottom.Size = UDim2.fromScale(1, bar), UDim2.fromScale(1, bar)
		title.TextSize = math.round(size.Y * 0.075)
		line.TextSize = math.round(size.Y * 0.032)
		if size.Y ~= lastHeight and control ~= nil then
			lastHeight = size.Y
			control:FireServer("Height", size.Y)
		end
	end
	black.BackgroundTransparency = 1 - read("Black")
	title.TextTransparency = 1 - read("Title")
	line.TextTransparency = 1 - read("Line")
	grain.ImageTransparency = 1 - read("Grain") * 0.16
	local tick = read("Tick")
	if tick ~= lastTick then
		lastTick = tick
		local throw = Random.new(tick)
		grain.Position = UDim2.fromOffset(
			-throw:NextInteger(0, GRAIN_SIDE - 1),
			-throw:NextInteger(0, GRAIN_SIDE - 1)
		)
	end
end)

local KEYS = {
	[Enum.KeyCode.Right] = "Next",
	[Enum.KeyCode.Left] = "Back",
	[Enum.KeyCode.Space] = "Hold",
	[Enum.KeyCode.L] = "Loop",
}
UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	local what = KEYS[input.KeyCode]
	if not processed and what ~= nil and control ~= nil then
		control:FireServer(what)
	end
end)
