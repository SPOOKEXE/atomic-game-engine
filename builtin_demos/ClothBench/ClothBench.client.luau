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

-- V steps to the next station's view, Shift+V back. The builder publishes
-- the names in order as `Views` and each view as `View1`, `View2` and on.
local views = script:GetAttribute("Views")
local names = if type(views) == "string" then string.split(views, ",") else {}
if #names == 0 then
	return
end
local current = 1
for k in names do
	if script:GetAttribute(`View{k}`) == frame then
		current = k
	end
end
local UserInputService = game:GetService("UserInputService")
UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if processed or input.KeyCode ~= Enum.KeyCode.V then
		return
	end
	local back = UserInputService:IsKeyDown(Enum.KeyCode.LeftShift) or UserInputService:IsKeyDown(Enum.KeyCode.RightShift)
	current = (current - 1 + (if back then -1 else 1)) % #names + 1
	local view = script:GetAttribute(`View{current}`)
	if typeof(view) == "CFrame" then
		camera.CFrame = view
		print(`ClothBench view: {names[current]}`)
	end
end)
