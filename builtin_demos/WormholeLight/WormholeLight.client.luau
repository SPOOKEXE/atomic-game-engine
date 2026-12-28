--!strict
-- Client half of WormholeLight.luau: E cycles the near room's floor around
-- the doorway, the far room around its lamp, and a view through the doorway.

local UserInputService = game:GetService("UserInputService")

local FAR = Vector3.new(120, 0, 0)
local VIEWS = {
	CFrame.lookAt(Vector3.new(-6, 5, 9), Vector3.new(0, 0, 2)),
	CFrame.lookAt(FAR + Vector3.new(-6, 5, -9), FAR + Vector3.new(0, 0, -2)),
	CFrame.lookAt(Vector3.new(0, 2.5, 8), Vector3.new(0, 2.5, 0)),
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
