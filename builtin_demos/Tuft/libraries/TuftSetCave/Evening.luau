--!strict
-- What stands behind the waterfall in the cave's mouth: a plain sheet of pale evening light, cold above and warm low down.
-- It gives its own light, so the water before it is seen against it.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Shapes = require(script.Parent.Parent.TuftNature.Shapes)

local SHADER = [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	o.Albedo = vec3(0.0);
	o.Specular = 0.0;
	o.Roughness = 1.0;
	o.Emissive = mix(vec3(0.90, 0.47, 0.30), vec3(0.44, 0.48, 0.80), smoothstep(1.5, 6.0, i.Attributes[0].x));
}
]]
local NAME = "TuftCaveEvening"

local Evening = {}

-- `at` is the middle of its foot; it looks along +Z and is `half` metres wide to each side.
function Evening.New(at: CFrame, half: number, tall: number, parent: Instance)
	local material = ReplicatedStorage:FindFirstChild(NAME .. "Material") :: Material?
	if material == nil then
		local shader = Instance.new("ShaderScript")
		shader.Name = NAME
		shader.Source = SHADER
		shader.Parent = ReplicatedStorage
		local new = Instance.new("Material")
		new.Name = NAME .. "Material"
		new.Shader = NAME
		new.Parent = ReplicatedStorage
		material = new
	end
	local b = Shapes.New(8)
	for row = 0, 1 do
		for column = 0, 1 do
			Shapes.Point(b, Vector3.new((column * 2 - 1) * half, row * tall, 0), Vector3.zAxis, column, row)
			Shapes.Row(b, 0, row * tall, 0, 0, 0)
		end
	end
	Shapes.Triangle(b, 0, 1, 2)
	Shapes.Triangle(b, 1, 3, 2)
	Shapes.Part("CaveEvening", Shapes.Finish(b, "CaveEvening"), material :: Material, at, parent).CastShadow = false
end

return Evening
