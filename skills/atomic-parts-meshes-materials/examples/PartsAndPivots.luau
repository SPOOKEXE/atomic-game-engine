--!strict
-- Part shapes, a model moved as one by its pivot, and an attachment that follows its part.

local shapes = { Enum.PartType.Block, Enum.PartType.Ball, Enum.PartType.Cylinder, Enum.PartType.Wedge, Enum.PartType.CornerWedge }

local model = Instance.new("Model")
model.Name = "Row"
for index, shape in shapes do
	local part = Instance.new("Part")
	part.Shape = shape
	part.Anchored = true
	part.Size = Vector3.new(2, 2, 2)
	part.Position = Vector3.new(index * 3, 1, -10)
	part.Parent = model
end
model.Parent = workspace

local first = model:GetChildren()[1] :: Part
local handle = Instance.new("Attachment")
handle.Position = Vector3.new(0, 2, 0) -- local to the part
handle.Parent = first

local before = first.Position
model:PivotTo(model:GetPivot() + Vector3.new(0, 5, 0))
print(`{#model:GetChildren()} parts; first moved by {first.Position - before}`)

task.delay(0.2, function()
	print(`attachment now at {handle.WorldPosition}`)
end)
