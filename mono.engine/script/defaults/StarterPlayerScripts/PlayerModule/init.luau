--!strict
-- The engine's default player module: the camera, the controls and the
-- character controller a world gets when `StarterPlayer.LoadDefaultPlayerScripts`
-- is on. Games require it to reach the camera and control modules, edit it in
-- place, or replace it.
--
--   local PlayerModule = require(Players.LocalPlayer.PlayerScripts.PlayerModule)
--   PlayerModule:GetControls():Disable()
local Players = game:GetService("Players")
local InputActionService = game:GetService("InputActionService")
local CameraController = require(script.CameraController)
local ControlModule = require(script.ControlModule)

local PlayerModule = {}

local started = false

-- Enables the camera and the controls, and has the `ToggleChat` action (Tab by
-- default) call `ToggleChat`. `PlayerScriptsLoader` calls it once; later calls do
-- nothing.
function PlayerModule:Start()
	if started then
		return
	end
	started = true
	CameraController:Enable()
	ControlModule:Enable()
	InputActionService:GetActionSignal("ToggleChat", "Performed"):Connect(function()
		PlayerModule:ToggleChat()
	end)
end

-- Shows or hides the default chat window, `PlayerGui.Chat.Window`. The ScreenGui's
-- `Enabled` is the game's to set, so a chat the game turned off stays off. Does
-- nothing without that window.
function PlayerModule:ToggleChat()
	local player = Players.LocalPlayer :: Player?
	local playerGui = if player then player:FindFirstChild("PlayerGui") else nil
	local chat = if playerGui then playerGui:FindFirstChild("Chat") else nil
	local window = if chat then chat:FindFirstChild("Window") else nil
	if window ~= nil and window:IsA("GuiObject") then
		local shown = window :: GuiObject
		shown.Visible = not shown.Visible
	end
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
