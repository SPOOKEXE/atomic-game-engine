--!strict
-- Shaders and the materials that use them, and the shader text that every look of the reef shares.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Look = {}

-- Where the pictures of `assets/image` are once they are baked.
local PICTURES = "demoassets/Reef/image/"

-- Put before the text of a shader that reads a relief: red and green a normal, blue its height, alpha a value
-- of its own. `RELIEF(map, p, n, bump)` lays `map` on from three sides, at `p` tiles, gives those two last
-- numbers and moves `bump`, which begins at zero, by the slope. `Bumped` turns a normal by it.
Look.Relief = [[
vec3 ReliefShares(vec3 n) { vec3 s = pow(abs(n), vec3(5.0)); return s / (s.x + s.y + s.z); }
vec2 ReliefHeld(vec4 held, float share, vec3 u, vec3 v, inout vec3 bump) {
	vec2 slope = held.rg * 2.0 - 1.0;
	bump += (u * slope.x + v * slope.y) * share;
	return held.ba * share;
}
vec3 Bumped(vec3 n, vec3 bump, float strength) { return normalize(n + (bump - n * dot(bump, n)) * strength); }
#define RELIEF(map, p, n, bump) (ReliefHeld(texture(map, (p).zy), ReliefShares(n).x, vec3(0, 0, 1), vec3(0, 1, 0), bump) \
	+ ReliefHeld(texture(map, (p).xz + 0.37), ReliefShares(n).y, vec3(1, 0, 0), vec3(0, 0, 1), bump) \
	+ ReliefHeld(texture(map, (p).xy + 0.71), ReliefShares(n).z, vec3(1, 0, 0), vec3(0, 1, 0), bump))
]]

-- Put at the start of the `Vertex` of what may come while somebody looks: `grown` goes from 0 to 1 in the first 0.8 seconds.
-- The `Value` of a point is a number of its own from 0 to 31 times 1024, and the twentieth of a second in which it came, 1 to
-- 1023 and then round again, or 0 for what has long been there.
Look.Grown = [[
	float word_ = floor(v.Value * 32767.0 + 0.5), born_ = mod(word_, 1024.0);
	float grown = born_ < 0.5 ? 1.0 : smoothstep(0.0, 16.0, mod(v.Time * 20.0 - born_ + 23.0, 1023.0) - 23.0);
]]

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

-- Text with each of some pieces put in place of another. Every one of them has to be there.
function Look.Changed(text: string, changes: { { string } }): string
	for _, change in changes do
		local from, to = string.find(text, change[1], 1, true)
		assert(from and to, `a shader has no "{change[1]}"`)
		text = string.sub(text, 1, from - 1) .. change[2] .. string.sub(text, to + 1)
	end
	return text
end

export type Value = number | Rect
export type Options = {
	-- Of the shader, by name. A `Rect` fills a vec4.
	Values: { [string]: Value }?,
	-- Pictures of the reef by the name of the shader's texture: `brain`, `polyps`, `rock`, `sand`, `fan`,
	-- `shell` or `stripes`.
	Pictures: { [string]: string }?,
}

function Look.Material(name: string, shader: string, options: Options?): Material
	local set: Options = options or {}
	local material = Instance.new("Material")
	material.Name = name
	material.Shader = shader
	for key, value in set.Values or {} :: { [string]: Value } do
		material:SetMaterialParameter(key, value)
	end
	for key, picture in set.Pictures or {} :: { [string]: string } do
		material:SetMaterialTexture(key, `{PICTURES}{picture}.atex`)
	end
	material.Parent = ReplicatedStorage
	return material
end

return Look
