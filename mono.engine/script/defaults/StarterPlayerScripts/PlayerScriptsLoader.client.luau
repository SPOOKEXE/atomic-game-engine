--!strict
-- Starts the engine's default player scripts on the local player's client.
-- The engine copies this from `StarterPlayerScripts` into `Player.PlayerScripts`
-- on join, beside `PlayerModule`.
--
-- On a networked client a module's source can arrive a few frames after this
-- script's, so the require is retried for a while before its error is raised.
local ATTEMPTS = 300

local function load(): any
	local module = script.Parent.PlayerModule
	local failure: any = nil
	for _ = 1, ATTEMPTS do
		local ok, result = pcall(require, module)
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
