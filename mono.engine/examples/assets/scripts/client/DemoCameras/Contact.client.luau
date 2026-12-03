--!strict
-- Client half of Contact.luau: a fixed camera that frames the bow tie, ribbon, pile, tear and spinner.

local view = Instance.new("Camera")
view.Name = "Viewer"
view.FieldOfView = 60
view.CFrame = CFrame.lookAt(Vector3.new(2, 22, 62), Vector3.new(2, 4, 0))
view.Parent = workspace
workspace.CurrentCamera = view
view.CameraType = Enum.CameraType.Scriptable
