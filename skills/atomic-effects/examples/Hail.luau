--!strict
-- Hail that bounces on an anchored floor and tells the script where.

local floor = Instance.new("Part")
floor.Name = "Floor"
floor.Anchored = true
floor.Size = Vector3.new(20, 1, 20)
floor.Position = Vector3.new(0, 0, 0)
floor.Parent = workspace

local hail = Instance.new("PhysicalParticleField")
hail.Position = Vector3.new(0, 4, 0)
hail.Bounds = Vector3.new(4, 1, 4) -- half size; stones start at the top face
hail.Velocity = Vector3.new(0, -12, 0)
hail.Rate = 60
hail.Lifetime = 2
hail.Radius = 0.08
hail.Response = Enum.ParticleResponse.Bounce
hail.MaxEventsPerStep = 4
hail.Parent = workspace

local hits = 0
-- Not in the type dump yet, so strict code reads the signal through `any`.
;(hail :: any).OnParticleCollision:Connect(function(hit)
	hits += 1
	if hits == 1 then
		print(`first hit on {hit.Instance.Name} at {hit.Speed} m/s, y = {hit.Position.Y}`)
	end
end)

task.delay(1.5, function()
	print(`{hits} hits reported`)
end)
