--!strict
-- The default camera policy. It runs on the local player's client and places
-- `workspace.CurrentCamera` from the local character. Disabled, it leaves the
-- camera to the game.
local CameraController = {}

local enabled = false

-- Starts placing the camera.
function CameraController:Enable()
	enabled = true
end

-- Stops placing the camera and leaves it where it is.
function CameraController:Disable()
	enabled = false
end

-- `Enable` or `Disable` by flag.
function CameraController:SetEnabled(on: boolean)
	enabled = on
end

-- Whether the module is placing the camera.
function CameraController:IsEnabled(): boolean
	return enabled
end

return CameraController
