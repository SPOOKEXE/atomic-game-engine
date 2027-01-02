--!strict
-- A script's own ECS component, read and written in bulk, beside an engine
-- component reached by name.

World:DefineComponent("demo.Health", { Current = "number", Max = "number" })
World:SetComponentTags("demo.Health", { "replicated" })

for i = 1, 3 do
	local part = Instance.new("Part")
	part.Name = `Target{i}`
	part.Anchored = true
	part.Position = Vector3.new(i * 4, 3, -10)
	part.Parent = workspace
	part:SetComponent("demo.Health", { Current = i * 10, Max = 30 })
end

World:ForEach("demo.Health", EngineComponents.Visual, function(entity: Instance, health: any, visual: any)
	entity:SetComponent("demo.Health", { Current = health.Current - 10 })
	if health.Current - 10 <= 0 then
		-- An engine component is written through its scriptable properties.
		entity:SetComponent(EngineComponents.Visual, { Transparency = 0.5 })
	end
	print(`{entity.Name} was {health.Current}, transparency was {visual.Transparency}`)
end)

local total = 0
World:ForEachParallel("demo.Health", function(_: Instance, health: any)
	total += health.Current -- reads only here
end)
print(`health left {total}, rows {World:Count("demo.Health")}`)

local ok, message = pcall(function()
	World:DefineComponent("demo.Health", { Current = "string" })
end)
print(`redeclare refused: {not ok}`, message)
print(`Target1 transparency now {(workspace:FindFirstChild("Target1") :: Part).Transparency}`)
