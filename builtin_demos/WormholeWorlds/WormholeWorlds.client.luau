--!strict
-- Client half of WormholeWorlds.luau: E cycles between watching near's doorway
-- from the side as a body goes in, looking through it head on, and watching
-- far's doorway where the body comes out.

local UserInputService = game:GetService("UserInputService")

local NEAR_MOUTH = Vector3.new(-10, 3.51, 0)
local FAR_MOUTH = Vector3.new(10, 3.51, 0)
local VIEWS = {
	CFrame.lookAt(NEAR_MOUTH + Vector3.new(-7, 3, -4), NEAR_MOUTH),
	CFrame.lookAt(NEAR_MOUTH + Vector3.new(0, 0.6, -6), NEAR_MOUTH),
	CFrame.lookAt(FAR_MOUTH + Vector3.new(7, 3, 5), FAR_MOUTH),
}

local view = Instance.new("Camera")
view.Name = "Viewer"
view.FieldOfView = 60
view.Parent = workspace
workspace.CurrentCamera = view
view.CameraType = Enum.CameraType.Scriptable

local viewIndex = 1
view.CFrame = VIEWS[viewIndex]

UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if processed or input.KeyCode ~= Enum.KeyCode.E then
		return
	end
	viewIndex = viewIndex % #VIEWS + 1
	view.CFrame = VIEWS[viewIndex]
end)
