--!strict
-- The view into the pit, over the front wall. A body in there is buried under the blocks.

local camera = Instance.new("Camera")
camera.Name = "PitCamera"
camera.CFrame = CFrame.lookAt(Vector3.new(0, 74, 44), Vector3.new(0, 8, 0))
camera.FieldOfView = 60
camera.CameraSubject = nil
camera.Parent = workspace
workspace.CurrentCamera = camera
camera.CameraType = Enum.CameraType.Scriptable
