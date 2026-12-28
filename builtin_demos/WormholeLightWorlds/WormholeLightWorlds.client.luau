--!strict
-- Client half of WormholeLightWorlds.luau: E cycles a view down through the
-- near doorway at the far floor around the far mouth, and the near room's
-- floor around the doorway.

local UserInputService = game:GetService("UserInputService")

local VIEWS = {
	CFrame.lookAt(Vector3.new(0, 5.5, 7), Vector3.new(0, 1, -3)),
	CFrame.lookAt(Vector3.new(-6, 5, 9), Vector3.new(0, 0, 2)),
}

local view = Instance.new("Camera")
view.Name = "Viewer"
view.FieldOfView = 70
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
