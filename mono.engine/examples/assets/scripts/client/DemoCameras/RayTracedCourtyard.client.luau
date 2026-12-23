--!strict

local Lighting = game:GetService("Lighting")
local UserInputService = game:GetService("UserInputService")

-- E steps through the engine's frames, cheapest first, Shift+E back.
local PROFILES = { "Default PBR", "Raster Upscaled", "Ray Traced Performance", "Ray Traced Quality", "Path Traced" }
UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if processed or input.KeyCode ~= Enum.KeyCode.E then
		return
	end
	local back = UserInputService:IsKeyDown(Enum.KeyCode.LeftShift) or UserInputService:IsKeyDown(Enum.KeyCode.RightShift)
	local current = table.find(PROFILES, Lighting.RenderingProfile) or 1
	Lighting.RenderingProfile = PROFILES[(current - 1 + (if back then -1 else 1)) % #PROFILES + 1]
	print(`rendering profile: {Lighting.RenderingProfile}`)
end)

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
local farPlaneZ = script:GetAttribute("FarPlaneZ")
if typeof(farPlaneZ) == "number" then
	camera.FarPlaneZ = farPlaneZ
end
camera.CameraSubject = nil
camera.Parent = workspace
workspace.CurrentCamera = camera

local published = Instance.new("ObjectValue")
published.Name = "PublishedCamera"
published.Value = camera
published.Parent = script
