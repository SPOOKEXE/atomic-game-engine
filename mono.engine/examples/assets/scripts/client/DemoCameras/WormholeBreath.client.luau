--!strict
-- Client half of WormholeBreath.luau: the default follow camera on the
-- player, so the eye rides the throat with them. E toggles a fixed side view
-- of the doorway from room A.

local UserInputService = game:GetService("UserInputService")

local camera = workspace.CurrentCamera :: Camera?
local side = CFrame.lookAt(Vector3.new(9, 5, -9), Vector3.new(0, 3.5, 0))
local fixed = false

UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if processed or input.KeyCode ~= Enum.KeyCode.E or camera == nil then
		return
	end
	fixed = not fixed
	local live = camera :: Camera
	live.CameraType = if fixed then Enum.CameraType.Scriptable else Enum.CameraType.Custom
	if fixed then
		live.CFrame = side
	end
end)
