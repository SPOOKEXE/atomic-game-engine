--!strict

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
-- The last lander's selection box is interactive. Pointer input only reaches
-- the player's client, so its handlers live here rather than in the builder.
local scoreboard = workspace:WaitForChild("Scoreboard", 10)
if scoreboard == nil then
	return
end
local selection = scoreboard:WaitForChild("LanderSelection", 10) :: any
if selection == nil then
	return
end

selection.OnMouse1Down:Connect(function()
	print("slide: lander selection mouse 1 down")
end)
selection.OnMouse1Changed:Connect(function(x: number, y: number)
	print("slide: lander selection mouse 1 moved", x, y)
end)
selection.OnMouse1Up:Connect(function()
	print("slide: lander selection mouse 1 up")
end)
