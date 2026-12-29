--!strict
-- A sheet pulled apart until it rips, then mended. Two anchored edges follow two handles.

local RunService = game:GetService("RunService")

local function handle(x: number): Part
	local part = Instance.new("Part")
	part.Anchored = true
	part.CanCollide = false
	part.Size = Vector3.new(0.3, 4, 0.3)
	part.Position = Vector3.new(x, 6, 0)
	part.Parent = workspace
	return part
end
local left, right = handle(-2), handle(2)

local group = Instance.new("ClothGroup")
group.Gravity = Vector3.zero
group.Parent = workspace
local sheet = Instance.new("ClothLattice")
sheet.CFrame = CFrame.new(0, 6, 0)
sheet.Width = 4
sheet.Height = 4
sheet.Columns = 9
sheet.Rows = 9
sheet.TearStretch = 1.5
sheet.Parent = group

for edge, target in { [Enum.ClothEdge.Left] = left, [Enum.ClothEdge.Right] = right } do
	local anchor = Instance.new("ClothAnchor")
	anchor.Edge = edge
	anchor.Target = target
	anchor.Parent = sheet
end

local frame = 0
RunService.Heartbeat:Connect(function()
	frame += 1
	if frame > 10 and frame < 100 then
		right.Position += Vector3.new(0.08, 0, 0)
	elseif frame == 100 then
		print(`torn links {sheet:GetTornCount()}, pieces {#group:GetPieces()}`)
		right.Position = Vector3.new(2, 6, 0)
	elseif frame == 110 then
		print(`mend rejoined {sheet:Mend()}, torn links left {sheet:GetTornCount()}`)
	end
end)
