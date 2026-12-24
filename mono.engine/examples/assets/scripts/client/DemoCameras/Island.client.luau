--!strict
-- The views and the flight of Island.luau, to look at the island and to measure it.
--
-- Keys 1 to 9 go to a view and hold it. F flies the same way over the land in the same
-- time, whatever the machine. 0 goes back to your character, or without one to the first
-- view. Every change is printed, so a table of frame times can be read beside the log.
--
-- Attributes of this script choose what a run without a keyboard shows: `View` is the
-- name of a view, or "Flight". `Labels` set to false hides the line of names.
local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")
local WorldStreamingService = game:GetService("WorldStreamingService")

-- Where the eye is and what it looks at, in metres from the world's zero. The height of
-- an eye is over the ground or the sea under it, that of an aim is over the sea.
type View = { Name: string, Eye: Vector3, Aim: Vector3 }
local VIEWS: { View } = {
	{ Name = "Pond", Eye = Vector3.new(3266, 1.7, -18566), Aim = Vector3.new(3294, 384, -18423) },
	{ Name = "Fall", Eye = Vector3.new(3312, 1.7, -18452), Aim = Vector3.new(3296, 392, -18423) },
	{ Name = "Meadow", Eye = Vector3.new(9765, 1.7, -17170), Aim = Vector3.new(9830, 163, -17250) },
	{ Name = "Deep wood", Eye = Vector3.new(9842, 1.7, -17092), Aim = Vector3.new(9950, 157, -17150) },
	{ Name = "River", Eye = Vector3.new(9805, 1.7, -17070), Aim = Vector3.new(9880, 154, -17136) },
	{ Name = "Coast", Eye = Vector3.new(47110, 1.7, -43400), Aim = Vector3.new(47343, 12, -42944) },
	{ Name = "Ridge", Eye = Vector3.new(-10500, 30, 13500), Aim = Vector3.new(-9550, 840, 13850) },
	{ Name = "From above", Eye = Vector3.new(26000, 5200, 46000), Aim = Vector3.new(21000, 3600, 37400) },
	{ Name = "Creek", Eye = Vector3.new(3322, 1.7, -18470), Aim = Vector3.new(3290, 386, -18425) },
}
local KEYS = {
	Enum.KeyCode.One,
	Enum.KeyCode.Two,
	Enum.KeyCode.Three,
	Enum.KeyCode.Four,
	Enum.KeyCode.Five,
	Enum.KeyCode.Six,
	Enum.KeyCode.Seven,
	Enum.KeyCode.Eight,
	Enum.KeyCode.Nine,
}

-- The flight: places it goes over, in the same measure, each reached in the same time.
-- Low along the creek, over the wood, along the mountain and down to the river.
local FLIGHT = {
	Vector3.new(3240, 4, -18640),
	Vector3.new(3290, 12, -18480),
	Vector3.new(3330, 30, -18330),
	Vector3.new(3420, 35, -18050),
	Vector3.new(3640, 45, -17650),
	Vector3.new(4300, 90, -17300),
	Vector3.new(5300, 160, -17000),
	Vector3.new(6500, 200, -16850),
	Vector3.new(7800, 160, -16850),
	Vector3.new(8900, 90, -16950),
	Vector3.new(9600, 40, -17020),
	Vector3.new(9850, 12, -17110),
}
local SECONDS_BETWEEN = 5

-- The world's zero in the numbers of now: it moves after whoever looks.
local zero = Vector3.zero
WorldStreamingService.OriginMoved:Connect(function(moved: Vector3)
	zero += moved
end)

local ground = workspace.Terrain

-- Such a place in the numbers of now, its height taken from the ground or the sea.
local function overGround(place: Vector3): Vector3
	local above = zero + Vector3.new(place.X, 4000, place.Z)
	local found = ground:FindGround(above, Vector3.new(0, -8000, 0))
	local height = if found ~= nil then math.max(found.Y, zero.Y) else zero.Y
	return Vector3.new(above.X, height + place.Y, above.Z)
end

local camera = Instance.new("Camera")
local name = script:GetAttribute("Name")
camera.Name = if type(name) == "string" then name else "Camera"
local fieldOfView = script:GetAttribute("FieldOfView")
if type(fieldOfView) == "number" then
	camera.FieldOfView = fieldOfView
end
local nearPlaneZ = script:GetAttribute("NearPlaneZ")
if type(nearPlaneZ) == "number" then
	camera.NearPlaneZ = nearPlaneZ
end
local farPlaneZ = script:GetAttribute("FarPlaneZ")
if type(farPlaneZ) == "number" then
	camera.FarPlaneZ = farPlaneZ
end
camera.CameraSubject = nil
camera.Parent = workspace

local published = Instance.new("ObjectValue")
published.Name = "PublishedCamera"
published.Value = camera
published.Parent = script

local label = Instance.new("TextLabel")
label.Position = UDim2.fromOffset(12, 12)
label.Size = UDim2.fromOffset(900, 24)
label.BackgroundColor3 = Color3.fromRGB(0, 0, 0)
label.BorderSizePixel = 0
label.TextColor3 = Color3.fromRGB(255, 255, 255)
label.TextSize = 14

local function say(what: string)
	local names = {}
	for index, view in VIEWS do
		table.insert(names, if view.Name == what then `[{index} {view.Name}]` else `{index} {view.Name}`)
	end
	table.insert(names, if what == "Flight" then "[F Flight]" else "F Flight")
	label.Text = table.concat(names, "   ")
	print(`Island: {what}`)
end

-- Seconds into the flight, or nil while a view or a character is followed.
local flown: number? = nil
-- The way of the flight from its first place on, whatever the zero is by now.
local way: { Vector3 } = {}
-- Whether somebody chose, so a character that arrives does not take the camera away.
local chosen = false

local function follow(cameraFrame: CFrame)
	camera.CameraSubject = nil
	camera.CameraType = Enum.CameraType.Scriptable
	camera.CFrame = cameraFrame
	workspace.CurrentCamera = camera
end

local function show(view: View)
	flown = nil
	follow(CFrame.lookAt(overGround(view.Eye), zero + view.Aim))
	say(view.Name)
end

local function fly()
	table.clear(way)
	for _, place in FLIGHT do
		table.insert(way, overGround(place) - zero)
	end
	flown = 0
	say("Flight")
end

-- Where the flight is after so many seconds.
local function along(seconds: number): Vector3
	local at = math.clamp(seconds / SECONDS_BETWEEN, 0, #way - 1.001)
	local index = math.floor(at)
	local t = at - index
	local a, b = way[math.max(index, 1)], way[index + 1]
	local c, d = way[math.min(index + 2, #way)], way[math.min(index + 3, #way)]
	return ((b * 2) + (c - a) * t + (a * 2 - b * 5 + c * 4 - d) * t ^ 2 + (b * 3 - a - c * 3 + d) * t ^ 3) * 0.5
end

local function human(): Humanoid?
	local player = Players.LocalPlayer :: Player?
	local character = if player ~= nil then player.Character else nil
	return if character ~= nil then character:FindFirstChildOfClass("Humanoid") :: Humanoid? else nil
end

local function walk()
	local body = human()
	if body == nil then
		return show(VIEWS[1])
	end
	flown = nil
	chosen = true
	camera.CameraSubject = body
	camera.CameraType = Enum.CameraType.Custom
	say("on foot")
end

local start = script:GetAttribute("View")
if start == "Flight" then
	chosen = true
	fly()
else
	local first = VIEWS[1]
	for _, view in VIEWS do
		if view.Name == start then
			first = view
			chosen = true
		end
	end
	show(first)
end

if script:GetAttribute("Labels") ~= false then
	task.spawn(function()
		local player = Players.LocalPlayer :: Player?
		local playerGui = if player ~= nil then player:WaitForChild("PlayerGui", 10) else nil
		if playerGui == nil then
			return
		end
		local screen = Instance.new("ScreenGui")
		screen.Name = "IslandViews"
		screen.Parent = playerGui
		label.Parent = screen
	end)
end

UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if processed then
		return
	end
	local index = table.find(KEYS, input.KeyCode)
	if index ~= nil then
		chosen = true
		show(VIEWS[index])
	elseif input.KeyCode == Enum.KeyCode.F then
		chosen = true
		fly()
	elseif input.KeyCode == Enum.KeyCode.Zero then
		walk()
	end
end)

RunService.Heartbeat:Connect(function(deltaTime: number)
	if not chosen and human() ~= nil then
		walk()
	end
	local seconds = flown
	if seconds == nil then
		return
	end
	local last = (#way - 1) * SECONDS_BETWEEN
	-- It looks where it will be in a second and a half, a little down.
	local eye, ahead = along(seconds), along(math.min(seconds + 1.5, last))
	local level = (ahead - eye) * Vector3.new(1, 0.6, 1)
	if level.Magnitude > 0.5 then
		follow(CFrame.lookAt(zero + eye, zero + eye + level.Unit - Vector3.new(0, 0.08, 0)))
	end
	flown = seconds + deltaTime
	if seconds >= last then
		flown = nil
		print("Island: the flight is over")
	end
end)
