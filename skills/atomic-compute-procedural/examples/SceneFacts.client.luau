--!strict
-- The client half: what a camera sees of the identified parts, and the capture defaults.
local DataSceneService = game:GetService("DataSceneService")
workspace:WaitForChild("Crate3", 5)

local camera = Instance.new("Camera")
camera.CFrame = CFrame.lookAt(Vector3.new(6, 4, 12), Vector3.new(6, 1, 0))
camera:SetAttribute("DataFactoryId", "skill/camera")
camera.ImageWidth = 320
camera.ImageHeight = 180
camera.Parent = workspace

local data = DataSceneService:GetCameraRenderingData(camera, 16)
for _, observation in data.object_observations do
	print("observed", observation.id)
end
local options = DataSceneService:CreateOptions()
print("capture defaults", options.CameraId, options.Pipeline, options.StorageProfile)
