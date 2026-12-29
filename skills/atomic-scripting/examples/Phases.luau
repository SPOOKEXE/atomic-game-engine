--!strict
-- The order of work inside a tick, the three clocks, and one Scope that ends
-- everything a feature started.

local RunService = game:GetService("RunService")

print(`server={RunService:IsServer()} client={RunService:IsClient()} replica={RunService:IsReplica()}`)

local order: { string } = {}
task.spawn(function()
	table.insert(order, "spawn")
end)
task.defer(function()
	table.insert(order, "defer")
end)
table.insert(order, "after")

local scope = Scope.new()
local beats = 0
local connection = RunService.Heartbeat:Connect(function()
	beats += 1
end)
-- A function, not the connection: `Scope:Add(connection)` raises when cleaned.
scope:Add(function()
	connection:Disconnect()
end)
scope:Add(task.delay(10, function()
	print("never printed: the scope cancels this thread")
end))
scope:Add(function()
	print("cleanup callback ran")
end)

local waited = task.wait(0.01)
print(table.concat(order, ", "))
print(`wait(0.01) took {string.format("%.4f", waited)} s, always whole ticks`)

task.wait(0.5)
scope:Clean()
local stopped = beats
task.wait(0.1)
print(`beats while connected: {stopped}, after Clean: {beats - stopped}`)
print(`tick {tick()}, time {string.format("%.2f", time())}, os.time {os.time()}`)
