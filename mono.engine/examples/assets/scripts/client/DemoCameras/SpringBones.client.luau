--!strict
-- Client half of SpringBones.luau: a fixed camera that frames the ponytail, the antenna and the tail.

local view = Instance.new("Camera")
view.Name = "Viewer"
view.FieldOfView = 60
view.CFrame = CFrame.lookAt(Vector3.new(0, 9, 26), Vector3.new(0, 4, 0))
view.Parent = workspace
workspace.CurrentCamera = view
view.CameraType = Enum.CameraType.Scriptable
