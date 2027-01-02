--!strict

local orbitCentre = script:GetAttribute("OrbitCentre")
local orbitRadius = script:GetAttribute("OrbitRadius")
local orbitPeriod = script:GetAttribute("OrbitPeriod")
local eyeHeight = script:GetAttribute("EyeHeight")
if typeof(orbitCentre) ~= "Vector3" or type(orbitRadius) ~= "number" or
	type(orbitPeriod) ~= "number" or type(eyeHeight) ~= "number" then
	return
end

local tour = script:FindFirstChild("DemoTour")
if tour ~= nil then
	-- Every place is told from the middle of the arena.
	local function near(x: number, y: number, z: number): Vector3
		return orbitCentre + Vector3.new(x, y, z)
	end
	local DemoTour = require(tour) :: any
	DemoTour.Show(script, {
		{
			Name = "Round the arena",
			Seconds = 18,
			Eye = { near(88, 40, 20), near(62, 36, 74), near(-8, 40, 92), near(-74, 44, 56) },
			Aim = { near(0, 4, 0) },
			FieldOfView = 66,
		},
		{
			Name = "In the line of fire",
			Seconds = 12,
			Eye = { near(34, 17, -46), near(50, 20, -30) },
			Aim = { near(0, 8, 0) },
			FieldOfView = 72,
		},
		{
			Name = "The overlook gate",
			Seconds = 12,
			Eye = { near(96, 13, 84), near(82, 10, 82) },
			Aim = { near(66, 7, 66) },
			FieldOfView = 62,
		},
		{
			Name = "From the air",
			Seconds = 12,
			Eye = { near(-52, 68, -52), near(-20, 74, -60) },
			Aim = { near(4, 0, 4) },
			FieldOfView = 66,
		},
	}, { Name = if type(script:GetAttribute("Name")) == "string" then script:GetAttribute("Name") else "Camera", FarPlaneZ = script:GetAttribute("FarPlaneZ") })
	return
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

local imageWidth = script:GetAttribute("ImageWidth")
if type(imageWidth) == "number" then
	camera.ImageWidth = imageWidth
end

local imageHeight = script:GetAttribute("ImageHeight")
if type(imageHeight) == "number" then
	camera.ImageHeight = imageHeight
end

local function poseAt(seconds: number): CFrame
	local angle = seconds * (math.pi * 2 / orbitPeriod)
	local offset = Vector3.new(math.cos(angle) * orbitRadius, eyeHeight, math.sin(angle) * orbitRadius)
	return CFrame.lookAt(orbitCentre + offset, orbitCentre)
end

local elapsed = 0
camera.CFrame = poseAt(elapsed)
camera.CameraSubject = nil
camera.Parent = workspace
workspace.CurrentCamera = camera
local published = Instance.new("ObjectValue")
published.Name = "PublishedCamera"
published.Value = camera
published.Parent = script
camera.CameraType = Enum.CameraType.Scriptable

game:GetService("RunService").Heartbeat:Connect(function(deltaTime: number)
	elapsed += deltaTime
	camera.CFrame = poseAt(elapsed)
end)
