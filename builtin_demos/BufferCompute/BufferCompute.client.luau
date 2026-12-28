--!strict
-- The view of the green block that appears once every result was right, for a player who
-- joined a server. There is no floor, so a body falls past it.

-- A client on its own already circles the scene with its camera.
if not game:GetService("RunService"):IsReplica() then
	return
end

local camera = Instance.new("Camera")
camera.Name = "MarkerCamera"
camera.CFrame = CFrame.lookAt(Vector3.new(4, 6, 10), Vector3.new(0, 3, 0))
camera.FieldOfView = 60
camera.CameraSubject = nil
camera.Parent = workspace
workspace.CurrentCamera = camera
camera.CameraType = Enum.CameraType.Scriptable
