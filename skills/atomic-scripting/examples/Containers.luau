--!strict
-- Where a script runs, and what a script says about instances: a copy of this
-- script runs only from a running container. Attributes, tags, a value object.

local CollectionService = game:GetService("CollectionService")

-- A copy of this script carries the attribute and only reports where it is.
if script:GetAttribute("Probe") then
	local at = assert(script.Parent)
	print(`runs in {at.Name}`)
	CollectionService:AddTag(at, "Ran")
	return
end

CollectionService:GetInstanceAddedSignal("Ran"):Connect(function(instance: Instance)
	print(`tag Ran added to {instance.Name}`)
end)

local coins = Instance.new("IntValue")
coins.Name = "Coins"
coins.Parent = workspace
coins.Changed:Connect(function(name: any)
	-- `Changed` gives the name of what changed, on a value object too.
	print(`Coins changed: {name}, Value is {coins.Value}`)
end)
task.wait() -- a write before the first tick is not signalled
coins.Value = 5

coins:SetAttribute("Owner", "nobody")
coins:GetAttributeChangedSignal("Owner"):Connect(function()
	print(`Owner is {coins:GetAttribute("Owner")}`)
end)
coins:SetAttribute("Owner", "server")

local bell = Instance.new("BindableEvent")
bell.Event:Connect(function(word: string)
	print(`bell heard {word}`)
end)
bell:Fire("ding")

-- Only the first copy is in a container that runs scripts.
for _, container: Instance in
	{ game:GetService("ServerScriptService") :: Instance, game:GetService("ServerStorage") :: Instance }
do
	local copy = script:Clone()
	copy:SetAttribute("Probe", true)
	copy.Parent = container
end

task.wait(0.5)
print(`tagged: {#CollectionService:GetTagged("Ran")}`)
