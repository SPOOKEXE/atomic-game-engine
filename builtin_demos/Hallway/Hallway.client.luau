--!strict
-- The viewer crosses independently of the server-driven hallway walker. It is fixed or
-- flies until the player has a body to walk the corridors with.
local frame = script:GetAttribute("InitialFrame")
if frame == nil then
	return
end

assert(typeof(frame) == "CFrame", "hallway view must be a CFrame")

local view = Instance.new("Camera", workspace)
view.Name = "Viewer"
view.FieldOfView = 70
view.CFrame = frame :: CFrame
view.CameraSubject = nil
workspace.CurrentCamera = view
view.CameraType = Enum.CameraType.Scriptable
local owned = Instance.new("ObjectValue", script)
owned.Name = "PublishedCamera"
owned.Value = view

local following = false
if script:GetAttribute("View") == "fly" then
	local RunService = game:GetService("RunService")
	local longLength = script:GetAttribute("LongLength")
	local cameraSpeed = script:GetAttribute("CameraSpeed")
	assert(type(longLength) == "number" and type(cameraSpeed) == "number", "hallway camera lengths must be numbers")
	local cameraHeading = -1
	RunService.Heartbeat:Connect(function(deltaTime: number)
		if following then
			return
		end
		local current = view.CFrame
		if current.Position.Z <= -(longLength / 2 + 8) then
			cameraHeading = 1
		elseif current.Position.Z >= longLength / 2 + 8 then
			cameraHeading = -1
		end
		local forward = Vector3.new(0, 0, cameraHeading)
		local eye = current.Position + forward * cameraSpeed * deltaTime
		view.CFrame = CFrame.lookAt(eye, eye + forward)
	end)
end

game:GetService("RunService").Heartbeat:Connect(function()
	local player = game:GetService("Players").LocalPlayer :: Player?
	local character = if player ~= nil then player.Character else nil
	local humanoid = if character ~= nil then character:FindFirstChild("Humanoid") else nil
	if following or humanoid == nil then
		return
	end
	following = true
	local current = workspace.CurrentCamera :: Camera?
	if current ~= nil and current:Equals(view) then
		view.CameraSubject = humanoid
		view.CameraType = Enum.CameraType.Custom
	end
end)
