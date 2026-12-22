--!strict
-- Starts the engine's default player scripts on the local player's client.
-- The engine copies this from `StarterPlayerScripts` into `Player.PlayerScripts`
-- on join, beside `PlayerModule`.
--
-- On a networked client the module and its source can arrive a few frames after
-- this script, so both are retried for a while before the error is raised.
local ATTEMPTS = 300

local function load(): any
	local failure: any = nil
	for _ = 1, ATTEMPTS do
		local ok, result = pcall(function(): any
			return require(script.Parent.PlayerModule)
		end)
		if ok then
			return result
		end
		failure = result
		task.wait()
	end
	error(failure)
end

local PlayerModule = load()
PlayerModule:Start()
