--!strict
-- Client half of WormholeLab.luau: views of mouth A. E cycles the view
-- (outside, grazing the rim, inside the lens bounds).

local UserInputService = game:GetService("UserInputService")

local mouth = workspace:WaitForChild("MouthA") :: Wormhole
local centre = mouth.CFrame.Position

local VIEWS = {
	CFrame.lookAt(centre + Vector3.new(3, 1.5, 16), centre),
	CFrame.lookAt(centre + Vector3.new(6, 0.5, 14), centre + Vector3.new(2.6, 0, 0)),
	CFrame.lookAt(centre + Vector3.new(0.5, 0.6, 4.5), centre),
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
