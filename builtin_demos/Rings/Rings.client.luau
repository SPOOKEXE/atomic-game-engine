--!strict
-- The view of the rings for a player who joined a server. The scene has no floor, so
-- the player's own body falls out of it and is no place to look from.

-- A client on its own already circles the scene with its camera.
if not game:GetService("RunService"):IsReplica() then
	return
end

local camera = Instance.new("Camera")
camera.Name = "RingsCamera"
camera.CFrame = CFrame.lookAt(Vector3.new(0, 11, 24), Vector3.new(0, -1, 0))
camera.FieldOfView = 60
camera.CameraSubject = nil
camera.Parent = workspace
workspace.CurrentCamera = camera
camera.CameraType = Enum.CameraType.Scriptable
