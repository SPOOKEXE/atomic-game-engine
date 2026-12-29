--!strict
-- Engine shader looks by name, and a moss layer written over one of them.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local tint = Instance.new("ShaderModule")
tint.Name = "MossLayer"
tint.Source = [[
void Layer(SurfaceInput i, inout SurfaceOutput o) {
	o.Albedo = vec3(0.1, 0.35, 0.05) * smoothstep(0.3, 0.9, i.Normal.y);
}
]]
tint.Parent = ReplicatedStorage

local balls: { Part } = {}
for index, look in { "Burn", "Hologram", "Rock" } do
	local ball = Instance.new("Part")
	ball.Shape = Enum.PartType.Ball
	ball.Anchored = true
	ball.Size = Vector3.new(4, 4, 4)
	ball.Position = Vector3.new((index - 2) * 6, 3, -12)
	local material = Instance.new("Material")
	material.Shader = "engine." .. look
	material.Parent = ball
	ball.Parent = workspace
	material:SetMaterialParameter("size", 2)
	table.insert(balls, ball)
end

local layer = Instance.new("MaterialLayer")
layer.Shader = tint.Name
layer.Opacity = 0.8
layer.Channels = "Albedo"
layer.Parent = balls[3]

task.delay(0.5, function()
	for _, ball in balls do
		local material = ball:FindFirstChildOfClass("Material") :: Material
		print(`{material.Shader}, layers {if ball:FindFirstChildOfClass("MaterialLayer") then 1 else 0}`)
	end
end)
