--!strict
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local Lighting = game:GetService("Lighting")
local libraries = assert(ReplicatedStorage:WaitForChild("OrreryLibraries", 60)) :: any
while #libraries:GetDescendants() < libraries:GetAttribute("Modules") do task.wait() end
local Mage = (require :: any)(libraries.OrreryMage)
local function Place(name: string, other: Vector3): Vector3
	local n = {}
	for word in string.gmatch(tostring(script:GetAttribute(name) or ""), "%-?[%d.]+") do table.insert(n, tonumber(word)) end
	return if #n == 3 then Vector3.new(n[1], n[2], n[3]) else other
end
local camera = Instance.new("Camera")
camera.CameraType = Enum.CameraType.Scriptable
camera.FieldOfView = script:GetAttribute("Lens") or 30
camera.CFrame = CFrame.lookAt(Place("Eye", Vector3.new(1.4, 1.5, 4.2)), Place("Look", Vector3.new(0, 0.95, 0)))
camera.Parent = workspace
workspace.CurrentCamera = camera
Lighting.ClockTime = 0
Lighting.Ambient = Color3.new(0.10, 0.12, 0.2)
Lighting.OutdoorAmbient = Color3.new(0.1, 0.12, 0.2)
local floor = Instance.new("Part") floor.Anchored = true floor.Size = Vector3.new(40, 1, 40) floor.Position = Vector3.new(0, -0.5, 0) floor.Color = Color3.new(0.2,0.2,0.22) floor.Parent = workspace
for _, l in { { Vector3.new(2, 3, 3), Color3.new(1, 0.85, 0.7), 14 }, { Vector3.new(-2.5, 3, -2.5), Color3.new(0.5, 0.7, 1), 16 }, { Vector3.new(-3, 2, 3), Color3.new(0.5, 0.6, 1), 4 } } do
	local p = Instance.new("Part") p.Transparency = 1 p.Anchored = true p.CanCollide = false p.Size = Vector3.one * 0.1 p.Position = l[1] :: Vector3 p.Parent = workspace
	local light = Instance.new("PointLight") light.Color = l[2] :: any light.Brightness = l[3] :: any light.Range = 14 light.Shadows = true light.Parent = p
end
local mage = Mage.new(workspace)
mage.Gaze = Place("Gaze", camera.CFrame.Position)
RunService.Heartbeat:Connect(function(dt) mage:Step(dt, Vector3.new(1, 0, 0.4)) end)
print("ready")
