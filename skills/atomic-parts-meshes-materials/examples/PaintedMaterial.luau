--!strict
-- One painted picture and one material graph, worn by several parts through `MaterialInstance`.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local image = Instance.new("EditableImage")
image.Parent = ReplicatedStorage
image:Resize(64, 64)
image:DrawRectangle(Vector2.new(0, 0), Vector2.new(64, 64), Color3.fromRGB(40, 40, 44))
image:DrawCircle(Vector2.new(32, 32), 20, Color3.fromRGB(230, 140, 40))

local png = Png.Encode(image:ToBuffer(), 64, 64)
assert(png, "encode refused")
local _, width, height = Png.Decode(png)

local graph = Instance.new("MaterialGraph")
graph.Name = "Banded"
graph.Source = [[
parameter float amount = 0.5
base default
node band = step amount (fract (mul uv 4))
output Emissive = mul base.Albedo band.y
]]
graph.Parent = ReplicatedStorage

local material = Instance.new("Material")
material.ColorMap = image.ContentId
material.Shader = graph.Name
material.Parent = ReplicatedStorage
material:SetMaterialParameter("amount", 0.7)

for index = 1, 3 do
	local part = Instance.new("Part")
	part.Anchored = true
	part.Position = Vector3.new(index * 5, 2, -12)
	part.Size = Vector3.new(4, 4, 4)
	part.MaterialInstance = material
	part.Parent = workspace
end

task.delay(0.5, function()
	print(`png {buffer.len(png)} bytes, {width}x{height}; material wears {material.Shader}`)
	print(`graph compile error: "{graph.CompileError}"`)
end)
