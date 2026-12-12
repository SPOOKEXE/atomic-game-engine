--!strict
-- The engine's default player module: the camera, the controls and the
-- character controller a world gets when `StarterPlayer.LoadDefaultPlayerScripts`
-- is on. Games require it to reach the camera and control modules, edit it in
-- place, or replace it.
--
--   local PlayerModule = require(Players.LocalPlayer.PlayerScripts.PlayerModule)
--   PlayerModule:GetControls():Disable()
local CameraController = require(script.CameraController)
local ControlModule = require(script.ControlModule)

local PlayerModule = {}

local started = false

-- Enables the camera and the controls. `PlayerScriptsLoader` calls it once;
-- later calls do nothing.
function PlayerModule:Start()
	if started then
		return
	end
	started = true
	CameraController:Enable()
	ControlModule:Enable()
end

-- The camera module, for a game that takes the camera over.
function PlayerModule:GetCameras(): typeof(CameraController)
	return CameraController
end

-- The control module, for a game that takes input over.
function PlayerModule:GetControls(): typeof(ControlModule)
	return ControlModule
end

return PlayerModule
