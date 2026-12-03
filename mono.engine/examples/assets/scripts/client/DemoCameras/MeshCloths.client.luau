--!strict
-- Client half of MeshCloths.luau: a fixed camera that frames the flag, the sheet and the sleeve.

local view = Instance.new("Camera")
view.Name = "Viewer"
view.FieldOfView = 60
view.CFrame = CFrame.lookAt(Vector3.new(0, 11, 28), Vector3.new(0, 4, 0))
view.Parent = workspace
workspace.CurrentCamera = view
view.CameraType = Enum.CameraType.Scriptable
