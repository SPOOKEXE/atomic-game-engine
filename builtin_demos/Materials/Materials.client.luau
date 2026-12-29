--!strict
-- The hall's client half: its camera, and the two moving image graphs, which every client
-- makes from the text the server sent once and moves by the server's time.

local frame = script:GetAttribute("CFrame")
if typeof(frame) ~= "CFrame" then
	return
end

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
