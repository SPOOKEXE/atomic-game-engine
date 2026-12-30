--!strict
-- Shaders and the materials that use them.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Look = {}

Look.Pictures = "demoassets/Concert/image/"

-- Shader text for sprites that turn to the eye, which a vertex shader here is not told: the film hands it over.
Look.Eye = [[
#pragma parameter vec4 Eye = 0.0, 0.0, 0.0, 0.0
]]

-- See-through things only cover what is behind them, so light that adds is a veil next to nothing thick that shines
-- so much the brighter.
Look.Adds = [[
void Adds(inout SurfaceOutput o, vec3 light) {
	o.Albedo = vec3(0.0); o.Roughness = 1.0; o.Specular = 0.0;
	o.Alpha = 0.004;
	o.Emissive = light / 0.004;
}
]]

local eyes: { Material } = {}

-- Makes a shader that materials name. An error in it is printed.
function Look.Shader(name: string, source: string): string
	local shader = Instance.new("ShaderScript")
	shader.Name = name
	shader.Source = source
	shader.Parent = ReplicatedStorage
	task.delay(2, function()
		if shader.CompileError ~= "" then
			warn(`{name}: {shader.CompileError}`)
		end
	end)
	return name
end

export type Value = number | Rect
export type Options = {
	-- Of the shader, by name. A `Rect` fills a vec4.
	Values: { [string]: Value }?,
	-- Pictures by the name of the shader's texture, under `assets/image` and without their ending.
	Pictures: { [string]: string }?,
	-- The shader reads `Eye`.
	Eye: boolean?,
}

function Look.Material(name: string, shader: string?, options: Options?): Material
	local set: Options = options or {}
	local material = Instance.new("Material")
	material.Name = name
	if shader then
		material.Shader = shader
	end
	for key, value in set.Values or {} :: { [string]: Value } do
		material:SetMaterialParameter(key, value)
	end
	for key, picture in set.Pictures or {} :: { [string]: string } do
		material:SetMaterialTexture(key, `{Look.Pictures}{picture}.atex`)
	end
	if set.Eye then
		table.insert(eyes, material)
	end
	material.Parent = ReplicatedStorage
	return material
end

-- Tells every shader that asked where the eye is.
function Look.See(eye: Vector3)
	local value = Rect.new(eye.X, eye.Y, eye.Z, 0)
	for _, material in eyes do
		material:SetMaterialParameter("Eye", value)
	end
end

return Look
