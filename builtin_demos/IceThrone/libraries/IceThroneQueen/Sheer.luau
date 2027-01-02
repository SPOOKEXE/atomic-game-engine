--!strict
-- The sheer cloth of her shawl and frill. The kit's own cloth adds every lamp to its folds and burns white under the
-- lamp on the throne, so this one has an exposure of its own: more light fills it with pale blue, and never past that.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local SOURCE = [[
#include "IceThroneCommon"
#pragma parameter float metre = 1
#pragma parameter float cover = 0.30           // how much it hides, looked at straight
#pragma parameter vec3 pale = 0.36, 0.56, 0.86 // in full light
#pragma parameter vec3 deep = 0.08, 0.20, 0.46 // in the dark, and in its folds

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 n = dot(i.Normal, i.View) < 0.0 ? -i.Normal : i.Normal;
	i.Normal = n;
	o.Normal = n;
	DefaultSurface(i, o);
	// The painted hem and stars are the only white in the picture.
	float ink = smoothstep(0.66, 0.96, o.Albedo.r);
	float facing = clamp(dot(n, i.View), 0.0, 1.0);
	float edge = pow(1.0 - facing, 2.2);
	Lamps l = ReadLamps(i.WorldPosition, n, n, i.View, 0.4, metre);
	float light = dot(l.Reach * 1.5 + Air() * 2.0, vec3(0.333));
	float filled = 1.0 - exp(-light);
	vec3 colour = mix(deep, pale, filled * (0.70 + 0.30 * n.y * 0.5 + 0.15 * edge));
	colour = mix(colour, vec3(0.62, 0.80, 1.0) * (0.25 + 0.65 * filled), clamp(ink * 0.75 + edge * 0.30, 0.0, 1.0));
	// All its light is made here, so the lamps add nothing more.
	o.Albedo = vec3(0.0);
	o.Specular = 0.0;
	o.Roughness = 1.0;
	o.Emissive = colour;
	o.Alpha = clamp(mix(cover, 0.72, edge) + ink * 0.30, 0.0, 0.90);
}
]]

local Sheer = {}

local made: Material? = nil

-- Dresses a part in it. `metre` is how many world units a metre of the model takes.
function Sheer.Apply(part: BasePart, metre: number)
	local material = made
	if material == nil then
		local shader = Instance.new("ShaderScript")
		shader.Name = "IceThroneSheer"
		shader.Source = SOURCE
		shader.Parent = ReplicatedStorage
		local fresh = Instance.new("Material")
		fresh.Name = "IceThroneSheer"
		fresh.ColorMap = "demoassets/IceThrone/image/queen/veil-color.atex"
		fresh.Shader = shader.Name
		fresh.Parent = ReplicatedStorage
		made, material = fresh, fresh
	end
	(material :: Material):SetMaterialParameter("metre", metre)
	part.MaterialInstance = material
end

return Sheer
