--!strict
-- A ball made soft, poked from above, then read back.

local RunService = game:GetService("RunService")

local block = Instance.new("MeshPart")
block.Name = "Jelly"
block.MeshId = "engine.Sphere"
block.Anchored = true
block.CanCollide = false
block.Size = Vector3.new(3, 3, 3)
block.Position = Vector3.new(0, 3, 0)
block.Parent = workspace

local soft = Instance.new("MeshSoftBody")
soft.Stiffness = 0.3
soft.Rigidity = 0.2
soft.Recovery = 0.1
soft.Resolution = 1
soft.Parent = block

local function largest(values: { number }): number
	local most = 0
	for _, value in values do
		most = math.max(most, value)
	end
	return math.floor(most * 100) / 100
end

local frame = 0
RunService.Heartbeat:Connect(function()
	frame += 1
	if frame == 10 then
		local moved = soft:Poke(Vector3.new(0, 4.5, 0), 1.2, Vector3.new(0, -12, 0))
		print(`poke moved {moved} particles`)
	elseif frame == 16 then
		print(`largest dent {largest(soft:GetDisplacements())}, volume {soft:GetVolumeRatio()}`)
	elseif frame == 110 then
		print(`dent after recovering {largest(soft:GetDisplacements())}`)
	end
end)
