--!strict
-- A benchmark scene with one knob and a fixed layout: COUNT moving parts.
-- Every run does the same work, so two builds or two captures compare.

local RunService = game:GetService("RunService")

local COUNT = 1024
local SIDE = math.ceil(math.sqrt(COUNT))
local SPACING = 3

-- Only the client's side may make a camera. A server's script runs the rest.
if RunService:IsClient() then
	local camera = Instance.new("Camera")
	camera.CFrame = CFrame.lookAt(Vector3.new(0, 60, 80), Vector3.new(0, 0, 0))
	camera.Parent = workspace
	workspace.CurrentCamera = camera
end

local parts: { Part } = {}
local homes: { Vector3 } = {}
for index = 0, COUNT - 1 do
	local home = Vector3.new((index % SIDE - SIDE / 2) * SPACING, 0, (index // SIDE - SIDE / 2) * SPACING)
	local part = Instance.new("Part")
	part.Anchored = true
	part.Size = Vector3.new(2, 2, 2)
	part.Position = home
	part.Parent = workspace
	table.insert(parts, part)
	table.insert(homes, home)
end

-- Counted in frames of the script, not in seconds, so the motion does not follow the clock.
local step = 0
RunService.Heartbeat:Connect(function()
	step += 1
	for index, part in parts do
		part.Position = homes[index] + Vector3.new(0, math.sin(step * 0.05 + index * 0.1), 0)
	end
	if step == 30 then
		print(`bench scene moved {#parts} parts for {step} heartbeats`)
	end
end)
