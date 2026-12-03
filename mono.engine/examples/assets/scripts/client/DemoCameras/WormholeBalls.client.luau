--!strict
-- Client half of WormholeBalls.luau: E cycles between room A's launch row,
-- room B's arrival row, and a low view along the mouths.

local UserInputService = game:GetService("UserInputService")

local ROOM_B_OFFSET = Vector3.new(400, 0, 0)
local ROW = Vector3.new(20, 4, 0)
local VIEWS = {
	CFrame.lookAt(ROW + Vector3.new(-6, 9, -22), ROW),
	CFrame.lookAt(ROW + ROOM_B_OFFSET + Vector3.new(6, 9, 22), ROW + ROOM_B_OFFSET),
	CFrame.lookAt(ROW + Vector3.new(-32, 0.5, -3), ROW + Vector3.new(0, 0, -3)),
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
