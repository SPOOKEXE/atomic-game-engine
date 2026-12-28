--!strict
-- The client half of Tuft.luau, which is all of the film: each player's own is made and played on that player's
-- screen. First come its cameras, then the film itself, at the end of this script.
--
-- The film says in the attributes of `workspace.TuftEye` where the eye will be on the next tick. The cameras listen
-- to the tick before the film does, so one is put there on the very tick on which the film moves Tuft. This also
-- keeps the chat window out of the picture.
--
-- There are two cameras, and a cut goes to the other one. A picture made from the frames before it starts
-- over when another camera is on the screen; one camera that jumps does so only over ten metres or 45
-- degrees, and many cuts are smaller.
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

local cameras: { Camera } = {}
for index = 1, 2 do
	local camera = Instance.new("Camera")
	camera.Name = `TuftCamera{index}`
	camera.CameraType = Enum.CameraType.Scriptable
	camera.CameraSubject = nil
	-- Into the empty sky until the film has an eye, so that what is being made costs no time to draw.
	camera.CFrame = CFrame.new(0, 3000, 0) * CFrame.Angles(math.pi / 2, 0, 0)
	camera.Parent = workspace
	cameras[index] = camera
	-- What a demo that is loaded again takes away first.
	local published = Instance.new("ObjectValue")
	published.Name = "PublishedCamera"
	published.Value = camera
	published.Parent = script
end
workspace.CurrentCamera = cameras[1]

-- The engine draws every part between the last tick and this one, and a camera where it was put. So the eye is a
-- part too, one that nobody sees, and for each picture the camera goes to where that part would be drawn.
local mount = Instance.new("Part")
mount.Name = "TuftMount"
mount.Anchored = true
mount.CanCollide = false
mount.CanQuery = false
mount.CanTouch = false
mount.Transparency = 1
mount.Size = Vector3.one * 0.1
mount.Parent = script

local side = 1
local shown: any = nil
-- On the tick of a cut there is nothing to come from.
local cutting = true
local function follow()
	local eye = workspace:FindFirstChild("TuftEye")
	local frame = eye and eye:GetAttribute("Frame")
	if eye == nil or typeof(frame) ~= "CFrame" then
		return
	end
	local cut = eye:GetAttribute("Cut")
	if cut ~= shown then
		side = 3 - side
	end
	local camera = cameras[side]
	camera.FieldOfView = eye:GetAttribute("Fov") :: number
	mount.CFrame = frame :: CFrame
	cutting = cut ~= shown
	if not cutting then
		return
	end
	shown = cut
	camera.NearPlaneZ = eye:GetAttribute("Near") :: number
	camera.FarPlaneZ = eye:GetAttribute("Far") :: number
	camera:CutTo(frame :: CFrame)
	workspace.CurrentCamera = camera
end
follow()
RunService.RenderStepped:Connect(function()
	if not cutting then
		cameras[side].CFrame = (mount :: any):GetRenderCFrame()
	end
end)

-- What this player sees on the screen. `PlayerGui` is a name and no class, so only its name finds it.
local function screenOf(): Instance?
	local player = Players.LocalPlayer
	return player and player:FindFirstChild("PlayerGui")
end

-- Black over the first pictures, until the film says that everything is there. A few more ticks, for a film
-- that is held says so at once and before its light and shaders are made.
local COVERED = 20
local cover: ScreenGui? = Instance.new("ScreenGui")

-- No chat window in the film. The client makes it after this script has run, and again when a player joins, so
-- it is closed in the moment it comes and looked for on every tick.
local watchedGui: Instance? = nil
local function close(window: Instance)
	if window.Name ~= "Chat" then
		return
	end
	local chat = window :: any
	if chat:IsA("ScreenGui") and chat.Enabled then
		chat.Enabled = false
	end
end
local function closeChat()
	local playerGui = screenOf()
	if playerGui == nil then
		return
	end
	if playerGui ~= watchedGui then
		watchedGui = playerGui
		playerGui.ChildAdded:Connect(close)
	end
	local window = playerGui:FindFirstChild("Chat")
	if window ~= nil then
		close(window)
	end
end
closeChat()

local ticks = 0
local function uncover()
	local screen = cover
	if screen == nil then
		return
	end
	local eye = workspace:FindFirstChild("TuftEye")
	local open = eye and eye:GetAttribute("Open")
	if open ~= nil then
		ticks += 1
	end
	if ticks > COVERED and open == true then
		cover = nil
		screen:Destroy()
	elseif screen.Parent == nil then
		screen.Parent = screenOf()
	end
end

do
	local screen = cover :: ScreenGui
	screen.Name = "TuftCover"
	screen.IgnoreGuiInset = true
	screen.DisplayOrder = 1000
	local black = Instance.new("Frame")
	black.Size = UDim2.fromScale(1, 1)
	black.BackgroundColor3 = Color3.new()
	black.BorderSizePixel = 0
	black.Parent = screen
end
uncover()

RunService.Heartbeat:Connect(function()
	follow()
	uncover()
	closeChat()
end)

local libraries = assert(ReplicatedStorage:WaitForChild("TuftLibraries", 60), "the film's libraries did not arrive")
local modules = libraries:GetAttribute("Modules") :: number
while #libraries:GetDescendants() < modules do
	task.wait()
end
local show = libraries:FindFirstChild("TuftShow") :: Instance
local Film = (require :: any)(show:FindFirstChild("Film"))
local time = script:GetAttribute("Time") :: number?
Film.Run(libraries, {
	Shot = script:GetAttribute("Shot") or 1,
	At = time or 0,
	Hold = time ~= nil,
	MakeFirst = script:GetAttribute("MakeFirst") == true,
})
