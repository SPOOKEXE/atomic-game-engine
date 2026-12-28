--!strict
-- The demo's framed view, for a viewer with no character yet. It reads
-- the `DemoCamera` attributes PaintedMeadow.luau sets, and the moment the local
-- player has a character it follows that character instead, so play is never
-- stuck behind a fixed camera.
local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

-- A click paints the ground under the pointer, and Shift with it erases. The server
-- owns the plants, so it is sent the line of sight.
task.spawn(function()
	local remote = game:GetService("ReplicatedStorage"):WaitForChild("PaintMeadow", 10)
	if remote == nil then
		return
	end
	UserInputService.InputBegan:Connect(function(input: InputObject, handled: boolean)
		local eye = workspace.CurrentCamera :: Camera?
		if handled or eye == nil or input.UserInputType ~= Enum.UserInputType.MouseButton1 then
			return
		end
		local at = UserInputService:GetMouseLocation()
		local ray = eye:ViewportPointToRay(at.X, at.Y);
		(remote :: RemoteEvent):FireServer(ray.Origin, ray.Direction, UserInputService:IsKeyDown(Enum.KeyCode.LeftShift))
	end)
end)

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

local following = false
RunService.Heartbeat:Connect(function()
	if following then
		return
	end
	local player = Players.LocalPlayer :: Player?
	local character = if player ~= nil then player.Character else nil
	local humanoid = if character ~= nil then character:FindFirstChild("Humanoid") else nil
	local root = if character ~= nil then character:FindFirstChild("HumanoidRootPart") :: BasePart? else nil
	if humanoid == nil or root == nil then
		return
	end
	following = true
	local current = workspace.CurrentCamera :: Camera?
	if current ~= nil and current:Equals(camera) then
		-- The default camera goes on from this pose. The demo's view looks up at the
		-- crowns from far off, which would leave the eye in the ground.
		camera.CFrame = CFrame.lookAt(root.Position + Vector3.new(0, 4, 9), root.Position + Vector3.new(0, 1.5, 0))
		camera.CameraSubject = humanoid
		camera.CameraType = Enum.CameraType.Custom
	end
end)
