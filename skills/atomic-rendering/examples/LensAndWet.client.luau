--!strict
-- Splashes are each machine's own, so a client script makes them.

local floor = workspace:WaitForChild("Floor", 5) :: Part
local wet = floor:WaitForChild("SurfaceWetness", 5) :: SurfaceWetness

local point = floor.Position + Vector3.new(0, 0.05, 0)
wet:Splash(point, 2)
task.delay(0.5, function()
	print(`splashed, film {wet:GetWetness(Vector2.new(0.5, 0.5)).Film}`)
end)
