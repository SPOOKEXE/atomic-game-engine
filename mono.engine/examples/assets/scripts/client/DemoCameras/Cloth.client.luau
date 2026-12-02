--!strict
-- Client half of Cloth.luau: a fixed camera that frames the flag, curtain, drape and banner.

local view = Instance.new("Camera")
view.Name = "Viewer"
view.FieldOfView = 60
view.CFrame = CFrame.lookAt(Vector3.new(0, 12, 34), Vector3.new(0, 5, 0))
view.Parent = workspace
workspace.CurrentCamera = view
view.CameraType = Enum.CameraType.Scriptable
