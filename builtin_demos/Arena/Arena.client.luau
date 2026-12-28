--!strict
-- A click carries only the camera ray. Arena.luau decides what it strikes.
--
-- Without a server there is nothing to fire at, so a standalone preview gets
-- the framed view from the `DemoCamera` attributes Arena.luau sets instead,
-- handed to the character as soon as one exists.
local UserInputService = game:GetService("UserInputService")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local HttpService = game:GetService("HttpService")
local RunService = game:GetService("RunService")
local Players = game:GetService("Players")

-- The preview camera: published once, then given to the local character.
local function preview()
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
end

if not RunService:IsReplica() then
	preview()
	warn("arena: connect to a server hosting Arena.luau to fire at the targets")
	return
end
local remote = ReplicatedStorage:WaitForChild("ArenaFire", 10)
if remote == nil then
	warn("arena: connect to a server hosting Arena.luau to fire at the targets")
	return
end
local fire = remote :: RemoteEvent

UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if processed then return end
	if input.UserInputType ~= Enum.UserInputType.MouseButton1 and input.KeyCode ~= Enum.KeyCode.ButtonR2 then
		return
	end
	local camera = workspace.CurrentCamera :: Camera?
	if camera == nil then return end
	local frame = camera.CFrame
	local origin = frame.Position
	local direction = frame.LookVector
	fire:FireServer(HttpService:JSONEncode({
		x = origin.X, y = origin.Y, z = origin.Z,
		dx = direction.X, dy = direction.Y, dz = direction.Z,
	}))
end)
