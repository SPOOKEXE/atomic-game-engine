--!strict
-- The valley's framed view, for a viewer with no character yet. It reads
-- the `DemoCamera` attributes BlockValley.luau sets, and the moment the local
-- player has a character it follows that character instead, so play is never
-- stuck behind a fixed camera.
local Players = game:GetService("Players")
local RunService = game:GetService("RunService")

-- One button a look. The scene script owns the light, so a click sends it the name.
task.spawn(function()
	local remote = game:GetService("ReplicatedStorage"):WaitForChild("BlockLook", 10)
	local player = Players.LocalPlayer
	local playerGui = if player ~= nil then player:WaitForChild("PlayerGui", 10) else nil
	local names = if remote ~= nil then remote:GetAttribute("Names") else nil
	if remote == nil or playerGui == nil or type(names) ~= "string" then
		return
	end
	local screen = Instance.new("ScreenGui")
	screen.Name = "BlockLooks"
	screen.ResetOnSpawn = false
	for index, look in string.split(names, " ") do
		local button = Instance.new("TextButton")
		button.Name = look
		button.Size = UDim2.fromOffset(84, 26)
		button.Position = UDim2.new(0, 12 + (index - 1) * 88, 1, -38)
		button.BackgroundColor3 = Color3.fromRGB(12, 12, 12)
		button.TextColor3 = Color3.new(1, 1, 1)
		button.TextSize = 14
		button.Text = look
		button.Activated:Connect(function()
			(remote :: RemoteEvent):FireServer(look)
		end)
		button.Parent = screen
	end
	screen.Parent = playerGui
end)

-- The shafts of light need the way to the sun as this camera sees it, so each viewer has a
-- pass of its own. The sun is where the engine puts it for the hour and the latitude.
task.spawn(function()
	local Lighting = game:GetService("Lighting")
	local look = Lighting:WaitForChild("BlockLightPass", 10)
	if look == nil then
		return
	end
	local shafts = Instance.new("RenderPass")
	shafts.Name = "BlockShaftsPass"
	shafts.Shader = "BlockShafts"
	shafts.Stage = Enum.PassStage.Transparent
	shafts.Composite = false
	shafts.Scale = 0.5
	shafts.Enabled = false
	shafts.Parent = Lighting
	RunService.RenderStepped:Connect(function()
		local current = workspace.CurrentCamera :: Camera?
		shafts.Enabled = current ~= nil and look:GetAttribute("Shafts") == true
		if current == nil or not shafts.Enabled then
			return
		end
		local hour = math.rad((Lighting.ClockTime - 12) * 15)
		local latitude = math.rad(Lighting.GeographicLatitude)
		local noon = math.cos(hour)
		local sun = Vector3.new(math.sin(hour), math.cos(latitude) * noon, math.sin(latitude) * noon)
		shafts:SetMaterialParameter("sun", current.CFrame:VectorToObjectSpace(sun))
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
