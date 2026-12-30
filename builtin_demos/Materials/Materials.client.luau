--!strict
-- The hall's client half: its camera, and the two moving image graphs, which every client
-- makes from the text the server sent once and moves by the server's time.

local v = Vector3.new
local tour = script:FindFirstChild("DemoTour")
local frame = script:GetAttribute("CFrame")
if tour ~= nil then
	-- The rooms behind the doorways: glass, and levels of detail.
	local GLASS, LEVELS = v(-500, -200, 0), v(500, -200, 0)
	local DemoTour = require(tour) :: any
	DemoTour.Show(script, {
		{
			Name = "The hall",
			Seconds = 12,
			Eye = { v(0, 8.5, 22), v(-5, 7, 20), v(-9, 5, 14) },
			Aim = { v(0, 3.5, -2), v(-1, 3.4, -2), v(-2, 3, -2) },
			FieldOfView = 55,
		},
		{
			Name = "Glass",
			Seconds = 14,
			Eye = { GLASS + v(-9, 3.8, -2.6), GLASS + v(0, 3.4, -1.6), GLASS + v(9, 3.8, -2.6) },
			Aim = { GLASS + v(-6, 2.6, -13), GLASS + v(0, 2.6, -13), GLASS + v(6, 2.6, -13) },
			FieldOfView = 62,
		},
		{
			Name = "Levels of detail",
			Seconds = 14,
			Eye = { LEVELS + v(-7.5, 3.6, -1.6), LEVELS + v(0, 4, -0.8), LEVELS + v(7.5, 3.6, -1.6) },
			Aim = { LEVELS + v(-6, 4, -10), LEVELS + v(0, 4, -11), LEVELS + v(6, 4, -10) },
			FieldOfView = 66,
		},
		{
			Name = "A doorway to glass",
			Seconds = 8,
			Eye = { v(-10, 4.6, 17), v(-13.4, 3.8, 8) },
			Aim = { v(-15.5, 3.4, -1) },
			FieldOfView = 58,
		},
		{
			Name = "A doorway to levels",
			Seconds = 8,
			Eye = { v(10, 4.6, 17), v(13.4, 3.8, 8) },
			Aim = { v(15.5, 3.4, -1) },
			FieldOfView = 58,
		},
	}, { Name = "MaterialsCamera" })
elseif typeof(frame) == "CFrame" then
	local camera = Instance.new("Camera")
	local name = script:GetAttribute("Name")
	camera.Name = if type(name) == "string" then name else "Camera"
	camera.CFrame = frame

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

	local imageWidth = script:GetAttribute("ImageWidth")
	if type(imageWidth) == "number" then
		camera.ImageWidth = imageWidth
	end

	local imageHeight = script:GetAttribute("ImageHeight")
	if type(imageHeight) == "number" then
		camera.ImageHeight = imageHeight
	end

	camera.CameraSubject = nil
	camera.Parent = workspace
	workspace.CurrentCamera = camera

	local marker = Instance.new("ObjectValue", script)
	marker.Name = "PublishedCamera"
	marker.Value = camera
else
	return
end

local RunService = game:GetService("RunService")

-- Keep waiting: a slow join is not an error.
local function waitFor(parent: Instance, name: string): Instance
	local found = parent:WaitForChild(name, 10)
	while found == nil do
		found = parent:WaitForChild(name, 10)
	end
	return found :: Instance
end

local library = waitFor(game:GetService("ReplicatedStorage"), "MaterialsMotion")
local Motion = (require :: any)(library)
while Motion.Now() == nil do
	task.wait()
end
-- Nil in a world that is server and client at once: the server's graph has the key already, and
-- the server moves it.
local function make(name: string, key: string): ImageGraph?
	local text = waitFor(library, name) :: StringValue
	while text.Value == "" do
		task.wait()
	end
	local graph = Instance.new("ImageGraph")
	graph.Name = name
	local free = pcall(function()
		graph.InstanceKey = key
	end)
	if not free then
		graph:Destroy()
		return nil
	end
	graph:SetGraphDocument(text.Value)
	graph.Parent = workspace
	return graph
end
local galaxy, rune = make("Galaxy", "galaxy"), make("RuneTabletGraph", "rune-tablet")
if galaxy == nil or rune == nil then
	return
end
Motion.Pose(galaxy, rune, Motion.Now())
RunService.Heartbeat:Connect(function()
	Motion.Pose(galaxy, rune, Motion.Now())
end)
