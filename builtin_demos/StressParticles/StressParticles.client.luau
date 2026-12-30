--!strict

local tour = script:FindFirstChild("DemoTour")
if tour ~= nil then
	local v = Vector3.new
	local DemoTour = require(tour) :: any
	DemoTour.Show(script, {
		{
			Name = "The bays",
			Seconds = 12,
			Eye = { v(-46, 9, -22), v(0, 10, -14), v(46, 9, -22) },
			Aim = { v(-40, 5, -50), v(0, 6, -50), v(40, 5, -50) },
			FieldOfView = 70,
		},
		{
			Name = "Doorways",
			Seconds = 10,
			Eye = { v(-26, 8, -30), v(0, 8, -26), v(26, 8, -30) },
			Aim = { v(-25, 7, -58), v(25, 7, -58) },
			FieldOfView = 66,
		},
		{
			Name = "Over the field",
			Seconds = 14,
			Eye = { v(-96, 34, 60), v(-60, 46, 96), v(30, 40, 104) },
			Aim = { v(0, 14, -40) },
			FieldOfView = 66,
		},
		{
			Name = "In the colours",
			Seconds = 12,
			Eye = { v(3, 13, 92), v(3, 11, 48), v(3, 12, 4) },
			Aim = { v(0, 12, 0), v(0, 18, -40), v(0, 34, -74) },
			FieldOfView = 76,
		},
		{
			Name = "The ring",
			Seconds = 12,
			Eye = { v(30, 14, -46), v(0, 18, -40), v(-30, 22, -40) },
			Aim = { v(0, 46, -80) },
			FieldOfView = 78,
		},
	}, { Name = "Camera", FarPlaneZ = 4000 })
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
