--!strict
-- Asks the engine for a shader before anything wears it: it compiles the shader of every material in the world, worn or not,
-- and lets go of one that nothing asks for. So the material that asks stays where it is put.

local function Ask(parent: Instance, shader: string)
	local material = Instance.new("Material")
	material.Name = `{shader}Asked`
	material.Shader = shader
	material.Parent = parent
end

return Ask
