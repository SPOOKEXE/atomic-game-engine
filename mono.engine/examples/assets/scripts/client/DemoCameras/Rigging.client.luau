--!strict
-- Client half of Rigging.luau: a fixed camera that frames the arm, track and tracker.

local view = Instance.new("Camera")
view.Name = "Viewer"
view.FieldOfView = 60
view.CFrame = CFrame.lookAt(Vector3.new(0, 16, 38), Vector3.new(0, 3, 0))
view.Parent = workspace
workspace.CurrentCamera = view
view.CameraType = Enum.CameraType.Scriptable
