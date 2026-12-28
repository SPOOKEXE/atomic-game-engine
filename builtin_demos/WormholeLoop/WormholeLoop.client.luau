--!strict
-- The view down the path at the way out, from the `DemoCamera` attributes
-- WormholeLoop.luau sets, until the player has a body to walk the loop with.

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
camera.CameraType = Enum.CameraType.Scriptable

local published = Instance.new("ObjectValue")
published.Name = "PublishedCamera"
published.Value = camera
published.Parent = script

local following = false
game:GetService("RunService").Heartbeat:Connect(function()
	local player = game:GetService("Players").LocalPlayer :: Player?
	local character = if player ~= nil then player.Character else nil
	local humanoid = if character ~= nil then character:FindFirstChild("Humanoid") else nil
	if following or humanoid == nil then
		return
	end
	following = true
	local current = workspace.CurrentCamera :: Camera?
	if current ~= nil and current:Equals(camera) then
		camera.CameraSubject = humanoid
		camera.CameraType = Enum.CameraType.Custom
	end
end)
