--!strict
-- The biomes' framed view, for a viewer with no character yet. It reads
-- the `DemoCamera` attributes Biomes.luau sets, and the moment the local
-- player has a character it follows that character instead, so play is never
-- stuck behind a fixed camera.
local Players = game:GetService("Players")
local RunService = game:GetService("RunService")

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
local farPlaneZ = script:GetAttribute("FarPlaneZ")
if type(farPlaneZ) == "number" then
	camera.FarPlaneZ = farPlaneZ
end
camera.CameraSubject = nil
camera.Parent = workspace
workspace.CurrentCamera = camera
camera.CameraType = Enum.CameraType.Scriptable

local published = Instance.new("ObjectValue")
published.Name = "PublishedCamera"
published.Value = camera
published.Parent = script

-- Stand before one thing instead, once it is there.
local view = script:GetAttribute("View")
if type(view) == "string" then
	task.spawn(function()
		local shown = workspace:WaitForChild(view, 20)
		if shown == nil or not shown:IsA("BasePart") then
			return
		end
		local part = shown :: BasePart
		-- What lies flat is seen from higher up.
		local flat = part.Size.Y < math.min(part.Size.X, part.Size.Z) * 0.3
		local away = Vector3.new(0.35, if flat then 0.75 else 0.3, 1).Unit * part.Size.Magnitude * 1.25
		camera.CFrame = CFrame.lookAt(part.Position + away, part.Position)
	end)
end

local following = false
RunService.Heartbeat:Connect(function()
	if following then
		return
	end
	local player = Players.LocalPlayer :: Player?
	local character = if player ~= nil then player.Character else nil
	local humanoid = if character ~= nil then character:FindFirstChild("Humanoid") else nil
	if humanoid == nil then
		return
	end
	following = true
	local current = workspace.CurrentCamera :: Camera?
	if current ~= nil and current:Equals(camera) then
		camera.CameraSubject = humanoid
		camera.CameraType = Enum.CameraType.Custom
	end
end)
