--!strict
-- Client half of MeshSoftBodies.luau: a fixed camera that frames the row of soft parts.

local view = Instance.new("Camera")
view.Name = "Viewer"
view.FieldOfView = 60
view.CFrame = CFrame.lookAt(Vector3.new(0, 10, 30), Vector3.new(0, 2, 0))
view.Parent = workspace
workspace.CurrentCamera = view
view.CameraType = Enum.CameraType.Scriptable
