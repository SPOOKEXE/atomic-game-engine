--!strict
-- A flag pinned by its left edge and blown, next to a free sheet that falls.

local RunService = game:GetService("RunService")

local function lattice(name: string, at: Vector3): (ClothGroup, ClothLattice)
	local group = Instance.new("ClothGroup")
	group.Name = name
	-- Cloth has a gravity of its own. Follow the workspace's.
	group.Gravity = Vector3.new(0, -workspace.Gravity, 0)
	group.Parent = workspace
	local sheet = Instance.new("ClothLattice")
	sheet.CFrame = CFrame.new(at)
	sheet.Width = 6
	sheet.Height = 4
	sheet.Columns = 13
	sheet.Rows = 9
	sheet.Parent = group
	return group, sheet
end

local flags, flag = lattice("Flag", Vector3.new(0, 10, 0))
flags.Wind = Vector3.new(20, 0, 3)
flags.WindDrag = 1.5
local anchor = Instance.new("ClothAnchor")
anchor.Edge = Enum.ClothEdge.Left -- no Target: held where it was built
anchor.Parent = flag

local _, loose = lattice("Loose", Vector3.new(12, 30, 0))

local frame = 0
RunService.Heartbeat:Connect(function()
	frame += 1
	if frame == 61 then
		-- Columns and rows count from 0. Column 0 is the left edge.
		local held = flag:GetParticle(0, 8)
		local free = flag:GetParticle(12, 8)
		local fell = loose:GetParticle(6, 4)
		if held and free and fell then
			print(`pinned corner x {math.floor(held.X * 10) / 10}, free corner z {math.floor(free.Z * 10) / 10}`)
			print(`free sheet fell {math.floor(30 - fell.Y)} units in one second`)
		end
	end
end)
