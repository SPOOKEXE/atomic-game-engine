--!strict
-- Client half of SoftTissues.luau: a fixed camera that frames the three tracks.

local view = Instance.new("Camera")
view.Name = "Viewer"
view.FieldOfView = 60
view.CFrame = CFrame.lookAt(Vector3.new(0, 8, 20), Vector3.new(0, 2, 0))
view.Parent = workspace
workspace.CurrentCamera = view
view.CameraType = Enum.CameraType.Scriptable
