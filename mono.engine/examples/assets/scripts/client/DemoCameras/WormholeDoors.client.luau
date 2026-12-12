--!strict
-- Client half of WormholeDoors.luau: E cycles fixed views. The three doors
-- from the hub, each door close up, the shed from outside, the hall from its
-- door, and the hallway's third leg looking at its door.

local UserInputService = game:GetService("UserInputService")

local VIEWS = {
	CFrame.lookAt(Vector3.new(0, 10, 40), Vector3.new(0, 3.75, 0)),
	CFrame.lookAt(Vector3.new(-20, 4.25, 12.5), Vector3.new(-20, 3.75, 0)),
	CFrame.lookAt(Vector3.new(0, 4.25, 12.5), Vector3.new(0, 3.75, 0)),
	CFrame.lookAt(Vector3.new(20, 4.25, 12.5), Vector3.new(20, 3.25, 0)),
	CFrame.lookAt(Vector3.new(-60, 5, 65), Vector3.new(-60, 3.75, 45)),
	CFrame.lookAt(Vector3.new(5000, 15, -5), Vector3.new(5000, 7.5, -75)),
	CFrame.lookAt(Vector3.new(87.5, 4.25, 60), Vector3.new(75, 3.75, 60)),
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
