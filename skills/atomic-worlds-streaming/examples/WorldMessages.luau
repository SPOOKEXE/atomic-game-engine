--!strict
-- Messages between worlds, by name and channel. This world writes to itself and to a world that is not there.
local CrossWorldService = game:GetService("CrossWorldService")

local here = game.JobId
CrossWorldService:OpenChannel("score"):Connect(function(message: any, fromWorld: string)
	print(`got {message.points} points from {fromWorld}`)
end)
task.wait(0.2) -- a channel opens at the next barrier

local _, status = CrossWorldService:SendAsync(here, "score", { points = 7 })
print(`to {here}: {status}`)
local _, missing = CrossWorldService:SendAsync("nowhere", "score", {})
print(`to a missing world: {missing}`)
local _, closed = CrossWorldService:SendAsync(here, "unopened", {})
print(`to a channel nobody opened: {closed}`)
