--!strict

local tour = script:FindFirstChild("DemoTour")
if tour ~= nil then
	local v = Vector3.new
	local DemoTour = require(tour) :: any
	DemoTour.Show(script, {
		{
			Name = "The fair",
			Seconds = 12,
			Eye = { v(-7, 9, 48), v(0, 10, 44), v(7, 8, 41) },
			Aim = { v(0, 7, -4) },
			FieldOfView = 66,
		},
		{
			Name = "The foxes",
			Seconds = 9,
			Eye = { v(-26, 5, 18), v(0, 6, 20), v(26, 5, 18) },
			Aim = { v(-22, 4, 0), v(0, 4, 0), v(22, 4, 0) },
			FieldOfView = 58,
		},
		{
			Name = "To the winter",
			Seconds = 9,
			Eye = { v(-13, 5, 40), v(-18, 5, 29) },
			Aim = { v(-21, 4.8, 21) },
			FieldOfView = 58,
		},
		{
			Name = "To the embers",
			Seconds = 9,
			Eye = { v(13, 5, 40), v(18, 5, 29) },
			Aim = { v(21, 4.8, 21), v(21, 5.6, 21) },
			FieldOfView = 58,
		},
		{
			Name = "The wheel",
			Seconds = 10,
			Eye = { v(-2, 6, 4), v(8, 16, -2) },
			Aim = { v(-24, 15, -24), v(-18, 14, -26) },
			FieldOfView = 70,
		},
		{
			Name = "The fireflies",
			Seconds = 10,
			Eye = { v(16, 12, -98), v(-14, 9, -92) },
			Aim = { v(4, 6, -20), v(0, 6, -20) },
			FieldOfView = 66,
		},
	}, { Name = "FairCamera", FarPlaneZ = 1000 })
	return
end

local frame = script:GetAttribute("CFrame")
if typeof(frame) ~= "CFrame" then
	return
end

local camera = Instance.new("Camera")
local name = script:GetAttribute("Name")
camera.Name = if typeof(name) == "string" then name else "Camera"
camera.CFrame = frame

local fieldOfView = script:GetAttribute("FieldOfView")
if typeof(fieldOfView) == "number" then
	camera.FieldOfView = fieldOfView
end
local nearPlaneZ = script:GetAttribute("NearPlaneZ")
if typeof(nearPlaneZ) == "number" then
	camera.NearPlaneZ = nearPlaneZ
end
local farPlaneZ = script:GetAttribute("FarPlaneZ")
if typeof(farPlaneZ) == "number" then
	camera.FarPlaneZ = farPlaneZ
end
local imageWidth = script:GetAttribute("ImageWidth")
if typeof(imageWidth) == "number" then
	camera.ImageWidth = imageWidth
end
local imageHeight = script:GetAttribute("ImageHeight")
if typeof(imageHeight) == "number" then
	camera.ImageHeight = imageHeight
end

camera.CameraSubject = nil
camera.Parent = workspace
workspace.CurrentCamera = camera

local published = Instance.new("ObjectValue")
published.Name = "PublishedCamera"
published.Value = camera
published.Parent = script
