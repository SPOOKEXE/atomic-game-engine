--!strict
-- Rays, a swept ball, an overlap and a batch against a floor and a crate.

local RunService = game:GetService("RunService")

local function block(name: string, size: Vector3, at: Vector3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.Position = at
	part.Parent = workspace
	return part
end

local floor = block("Floor", Vector3.new(40, 1, 40), Vector3.new(0, -0.5, 0))
block("Crate", Vector3.new(2, 2, 2), Vector3.new(0, 1, 0))

local params = RaycastParams.new()
params.FilterType = "Exclude"
params.FilterDescendantsInstances = { floor }
params.MaxParts = 8

local done = false
-- A part is in the physics index from the first step after it is parented.
RunService.Heartbeat:Connect(function()
	if done then
		return
	end
	done = true
	-- The direction's length is how far the query looks.
	local down = Vector3.new(0, -20, 0)
	local hit = workspace:Raycast(Vector3.new(0, 10, 0), down)
	if hit then
		print(`ray hit {hit.Instance.Name} after {hit.Distance} m`)
	end
	local ball = workspace:Spherecast(Vector3.new(1.3, 10, 0), 0.5, down)
	if ball then
		print(`ball hit {ball.Instance.Name} after {ball.Distance} m`)
	end
	print(`parts near origin without the floor: {#workspace:OverlapSphere(Vector3.zero, 3, params)}`)
	local batch = workspace:RaycastBatch({ Vector3.new(0, 10, 0), Vector3.new(100, 10, 0) }, { down, down })
	print(`batch: first {batch[1] ~= false}, second {batch[2] ~= false}`)
end)
