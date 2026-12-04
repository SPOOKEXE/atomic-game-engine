--!strict
-- Client half of ClothLab.luau: a fixed camera that frames the five stress benches.

local view = Instance.new("Camera")
view.Name = "Viewer"
view.FieldOfView = 60
view.CFrame = CFrame.lookAt(Vector3.new(0, 7, 22), Vector3.new(0, 4, 0))
view.Parent = workspace
workspace.CurrentCamera = view
view.CameraType = Enum.CameraType.Scriptable
