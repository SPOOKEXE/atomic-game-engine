--!strict
-- The view into the pit for a player who joined a server, over the front wall. A body
-- in there is buried under the blocks.

-- A client on its own already circles the scene with its camera.
if game:GetService("RunService"):IsServer() then
	return
end

local camera = Instance.new("Camera")
camera.Name = "PitCamera"
camera.CFrame = CFrame.lookAt(Vector3.new(0, 74, 44), Vector3.new(0, 8, 0))
camera.FieldOfView = 60
camera.CameraSubject = nil
camera.Parent = workspace
workspace.CurrentCamera = camera
camera.CameraType = Enum.CameraType.Scriptable
