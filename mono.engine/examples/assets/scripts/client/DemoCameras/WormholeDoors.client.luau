--!strict
-- Client half of WormholeDoors.luau: E cycles fixed views. The three doors
-- from the hub, each door close up, the shed from outside, the hall from its
-- door, and the hallway's third leg looking at its door.

local UserInputService = game:GetService("UserInputService")

local VIEWS = {
	CFrame.lookAt(Vector3.new(0, 4, 16), Vector3.new(0, 1.5, 0)),
	CFrame.lookAt(Vector3.new(-8, 1.7, 5), Vector3.new(-8, 1.5, 0)),
	CFrame.lookAt(Vector3.new(0, 1.7, 5), Vector3.new(0, 1.5, 0)),
	CFrame.lookAt(Vector3.new(8, 1.7, 5), Vector3.new(8, 1.3, 0)),
	CFrame.lookAt(Vector3.new(-24, 2, 26), Vector3.new(-24, 1.5, 18)),
	CFrame.lookAt(Vector3.new(2000, 6, -2), Vector3.new(2000, 3, -30)),
	CFrame.lookAt(Vector3.new(35, 1.7, 24), Vector3.new(30, 1.5, 24)),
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
