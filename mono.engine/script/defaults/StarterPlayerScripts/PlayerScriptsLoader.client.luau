--!strict
-- Starts the engine's default player scripts on the local player's client.
-- The engine copies this from `StarterPlayerScripts` into `Player.PlayerScripts`
-- on join, beside `PlayerModule`.
local PlayerModule = require(script.Parent.PlayerModule)

PlayerModule:Start()
