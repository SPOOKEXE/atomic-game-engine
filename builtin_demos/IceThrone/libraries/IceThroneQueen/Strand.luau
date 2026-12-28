--!strict
-- The shine of her hair. It is the kit's hair with a smooth way of the strands: seen from close by, the kit's own shows
-- each triangle of a lock as a light or a dark patch.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local SOURCE = [[
#include "IceThroneCommon"
#pragma parameter vec3 deepTint = 0.60, 0.70, 0.90 // between the locks
#pragma parameter float metre = 1
#pragma parameter vec2 tiles = 3, 0.6
#pragma parameter float shine = 1
#pragma texture strandMap

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 geometric = dot(i.Normal, i.View) < 0.0 ? -i.Normal : i.Normal;
	i.Normal = geometric;
	o.Normal = geometric;
	DefaultSurface(i, o);
	vec4 held = texture(strandMap, i.MeshUV * tiles);
	mat3 frame = CotangentFrame(geometric, i.WorldPosition, i.MeshUV);
	// The way of the strands out of the picture's coordinates is one value for each triangle, and shine shows that as square
	// patches. Her hair falls, so the way down along the smooth surface takes its place wherever there is one.
	vec3 facet = normalize(frame[1]);
	vec3 fall = vec3(0.0, -1.0, 0.0) + geometric * geometric.y;
	float steep = length(fall);
	fall *= (dot(facet, fall) < 0.0 ? -1.0 : 1.0) / max(steep, 1e-3);
	vec3 along = normalize(mix(facet, fall, smoothstep(0.15, 0.45, steep)));
	vec3 across = cross(along, geometric);
	across *= dot(across, frame[0]) < 0.0 ? -1.0 : 1.0;
	float facing = clamp(dot(geometric, i.View), 0.0, 1.0);
	float edge = pow(1.0 - facing, 2.5);
	vec3 low = normalize(along + geometric * (held.g - 0.5) * 0.45 - geometric * 0.10);
	vec3 high = normalize(along + geometric * (held.g - 0.5) * 0.45 + geometric * 0.12);
	vec3 first = vec3(0.0), second = vec3(0.0);
	for (int index = 0; index < MAX_LIGHTS; index++) {
		if (index >= int(lights.Count.x)) break;
		vec3 offset = lights.Position[index].xyz - i.WorldPosition;
		float distance = length(offset), range = lights.Position[index].w;
		if (range <= 0.0 || distance > range) continue;
		float window = max(1.0 - distance * distance / (range * range), 0.0);
		vec3 toLight = offset / max(distance, 1e-4);
		vec3 colour = lights.Colour[index].rgb * window * window / (1.0 + distance * distance) * smoothstep(-0.3, 0.4, dot(geometric, toLight));
		first += colour * BrdfStrand(low, i.View, toLight, 90.0);
		second += colour * BrdfStrand(high, i.View, toLight, 26.0);
	}
	Lamps l = ReadLamps(i.WorldPosition, geometric, geometric, i.View, 0.5, metre);
	vec3 air = Air();
	// The windows of the hall make the same two bands when no lamp is near.
	vec3 above = normalize(vec3(0.25, 0.85, 0.45));
	first += air * 1.6 * BrdfStrand(low, i.View, above, 90.0);
	second += air * 1.4 * BrdfStrand(high, i.View, above, 26.0);
	o.Albedo *= mix(deepTint, vec3(1.0), clamp(held.b * 0.7 + held.r * 0.45, 0.0, 1.0));
	o.Normal = normalize(geometric + across * (held.r - 0.5) * 0.5);
	o.Roughness = 0.55;
	o.Emissive += (first * 0.55 + second * o.Albedo * 0.35) * shine * (0.35 + 0.9 * held.r);
	o.Emissive += o.Albedo * vec3(1.70, 1.38, 1.00) * dot(air, vec3(0.33)) * 0.75;
	o.Emissive += o.Albedo * deepTint * (l.Soft * 0.35 + l.Through * 0.8 + (air * 1.4 + l.Reach * 0.15) * edge);
}
]]

local Strand = {}

local made: Material? = nil

-- Dresses a part in it. `metre` is how many world units a metre of the model takes.
function Strand.Apply(part: BasePart, metre: number)
	local material = made
	if material == nil then
		local shader = Instance.new("ShaderScript")
		shader.Name = "IceThroneStrand"
		shader.Source = SOURCE
		shader.Parent = ReplicatedStorage
		local fresh = Instance.new("Material")
		fresh.Name = "IceThroneStrand"
		fresh.ColorMap = "demoassets/IceThrone/image/queen/hair-color.atex"
		fresh.NormalMap = "demoassets/IceThrone/image/queen/hair-normal.atex"
		fresh.MaterialTexture0 = "demoassets/IceThrone/image/ice/tex-hair.atex"
		fresh.Shader = shader.Name
		fresh.Parent = ReplicatedStorage
		made, material = fresh, fresh
	end
	(material :: Material):SetMaterialParameter("metre", metre)
	part.MaterialInstance = material
end

return Strand
