--!strict
-- What the player looks through: the cameras of the film, and what lies over the picture, which
-- is bars, black, the title and film grain. `Show` puts one picture up.
local Players = game:GetService("Players")

local Titles = require(script.Parent.Titles)
local Types = require(script.Parent.Types)

local GRAIN_SIDE = 256

local Picture = {}
Picture.__index = Picture

-- Chat and any other interface of the engine is no part of a film.
local function quiet(screen: Instance)
	if screen:IsA("ScreenGui") and screen.Name ~= "DerelictOverlay" then
		(screen :: ScreenGui).Enabled = false
	end
end

local function sheet(overlay: ScreenGui, name: string, order: number): Frame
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
local function specks(overlay: ScreenGui): ImageLabel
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
	return grain
end

-- A line of type, wide set with thin spaces between the letters. It stands to the right, where shot
-- 14 has empty sky under the head of the station, clear of the broken ring and above the aurora.
local function lettering(overlay: ScreenGui, name: string, text: string, y: number, height: number, gap: string, colour: Color3): TextLabel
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
	label.Text = table.concat(string.split(text, ""), gap)
	label.Parent = overlay
	return label
end

-- Makes all of it, black, and takes the player's view.
--
-- @param shape The picture the bars leave, width over height. 0 is no bars.
-- @param publisher The script to publish the cameras under, for tools that look for them there.
function Picture.new(shape: number, publisher: Instance)
	local player = Players.LocalPlayer :: Player
	local playerGui = assert(player:WaitForChild("PlayerGui", 30), "PlayerGui did not arrive")
	for _, screen in playerGui:GetChildren() do
		quiet(screen)
	end
	playerGui.ChildAdded:Connect(quiet)

	local overlay = Instance.new("ScreenGui")
	overlay.Name = "DerelictOverlay"
	overlay.IgnoreGuiInset = true
	overlay.ResetOnSpawn = false
	overlay.DisplayOrder = 100
	local grain = specks(overlay)
	local black = sheet(overlay, "Black", 2)
	local top, bottom = sheet(overlay, "TopBar", 4), sheet(overlay, "BottomBar", 4)
	bottom.AnchorPoint = Vector2.new(0, 1)
	bottom.Position = UDim2.fromScale(0, 1)
	local title = lettering(overlay, "Title", Titles.Title, 0.41, 0.12, "  ", Color3.fromRGB(226, 228, 230))
	local line = lettering(overlay, "Line", Titles.Line, 0.49, 0.05, " ", Color3.fromRGB(242, 190, 126))
	overlay.Parent = playerGui

	-- Two cameras take turns, a shot each. A view that is given another camera forgets the
	-- frames before, so no ghost of the last shot is left even where two shots stand close.
	local cameras: { Camera } = {}
	for index = 1, 2 do
		local camera = Instance.new("Camera")
		camera.Name = "FilmCamera" .. index
		camera.CameraSubject = nil
		camera.CameraType = Enum.CameraType.Scriptable
		camera.Parent = workspace
		cameras[index] = camera
		local published = Instance.new("ObjectValue")
		published.Name = "PublishedCamera"
		published.Value = camera
		published.Parent = publisher
	end
	workspace.CurrentCamera = cameras[1]

	return setmetatable({
		Overlay = overlay,
		Shape = shape,
		Grain = grain,
		Black = black,
		Top = top,
		Bottom = bottom,
		Title = title,
		Line = line,
		Cameras = cameras,
		Cut = 0,
		Dealt = -1,
	}, Picture)
end

export type Picture = typeof(Picture.new(0, (nil :: any) :: Instance))

-- How many lines high the picture is, or 0 before the interface was laid out.
function Picture.Height(self: Picture): number
	return self.Overlay.AbsoluteSize.Y
end

-- Puts one picture up.
--
-- @param grain How strong the grain is.
function Picture.Show(self: Picture, view: Types.View, card: Titles.Card, grain: number)
	local camera = self.Cameras[view.Cut % 2 + 1]
	if view.Cut ~= self.Cut then
		self.Cut = view.Cut
		camera.NearPlaneZ, camera.FarPlaneZ = view.Near, view.Far
		camera.HideTags = view.Hide
		workspace.CurrentCamera = camera
	end
	camera.CFrame = view.Frame
	camera.FieldOfView = view.Fov
	-- `client --capture-sequence` writes these beside each frame, which says what it is of.
	camera:SetAttribute("Shot", view.Shot)
	camera:SetAttribute("Seconds", view.Seconds)
	camera:SetAttribute("Held", view.Held)

	local size = self.Overlay.AbsoluteSize
	if size.X > 0 and size.Y > 0 then
		local bar = if self.Shape > 0 then math.max((1 - size.X / size.Y / self.Shape) / 2, 0) else 0
		self.Top.Size, self.Bottom.Size = UDim2.fromScale(1, bar), UDim2.fromScale(1, bar)
		self.Title.TextSize = math.round(size.Y * 0.075)
		self.Line.TextSize = math.round(size.Y * 0.032)
	end
	self.Black.BackgroundTransparency = 1 - card.Black
	self.Title.TextTransparency = 1 - card.Title
	self.Line.TextTransparency = 1 - card.Line
	self.Grain.ImageTransparency = 1 - grain * 0.16
	-- Dealt by the film's own clock, as many a second as film has, so a frame has the same
	-- grain each time it is made.
	local deal = math.floor(view.Seconds * 24)
	if deal ~= self.Dealt then
		self.Dealt = deal
		local throw = Random.new(deal)
		self.Grain.Position = UDim2.fromOffset(
			-throw:NextInteger(0, GRAIN_SIDE - 1),
			-throw:NextInteger(0, GRAIN_SIDE - 1)
		)
	end
end

return Picture
