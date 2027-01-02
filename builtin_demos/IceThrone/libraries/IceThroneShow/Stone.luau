--!strict
-- The look `Magic` of everything her magic throws about: cut ice that shines by itself, each facet in its own blue with a
-- rim of cyan light. The meshes `show-*` say in their UV how far a point is from the edge of its facet and which blue
-- that facet has (builtin_demos/IceThrone/source/ice/show_magic.py).
--
-- `EmissiveStrength` of the part is how much light is in it: 1 at rest.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Stone = {}

-- What `Kit.Place` dresses such a mesh in before it gets this look. It also puts "IceThroneCommon" into the world.
Stone.Looks = { Magic = "IceDark" }

local SHADER = "IceThroneMagicIce"
local SOURCE = [[
#include "IceThroneCommon"
#pragma parameter float metre = 1

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, metre);
	float inset = i.MeshUV.x, tone = 1.0 - i.MeshUV.y;
	float power = max(o.Emissive.r, max(o.Emissive.g, o.Emissive.b));
	float facing = clamp(abs(dot(i.Normal, i.View)), 0.0, 1.0);

	vec3 deep = vec3(0.012, 0.085, 0.42), middle = vec3(0.045, 0.30, 0.78), pale = vec3(0.24, 0.62, 0.95);
	vec3 body = tone < 0.4 ? mix(deep, middle, tone * 2.5) : mix(middle, pale, clamp((tone - 0.4) * 2.5, 0.0, 1.0));
	body = mix(body, vec3(0.40, 0.08, 1.0), smoothstep(0.90, 0.97, tone));

	// Light hangs inside in slanted sheets that slide as the stone turns.
	vec3 within = k.P + refract(-k.V, k.N, 0.76) * 0.12;
	float sheet = LookNoise(within * vec3(9.0, 3.5, 9.0) + 4.0) * 0.65 + LookNoise(within * 21.0) * 0.35;
	float held = smoothstep(0.38, 0.85, sheet);
	vec3 lit = body * (0.30 + 0.55 * held + 0.30 * facing) + vec3(0.30, 0.62, 0.85) * held * held * tone * 0.35;

	// The rim keeps its light when it is thinner than a pixel: it grows as wide as one and pales as much.
	float pixel = max(fwidth(inset), 1e-5), wide = 0.009;
	float drawn = max(wide, 0.9 * pixel);
	float line = (1.0 - smoothstep(drawn * 0.55, drawn + pixel * 0.5, inset)) * clamp(wide / drawn, 0.35, 1.0);
	float halo = exp(-inset / 0.028) * 0.30;
	float edge = pow(1.0 - facing, 2.5);
	// A cast lights the rim in full and the body by the root, or the facets would all go white.
	lit = lit * sqrt(power) + vec3(0.16, 0.78, 1.0) * (line * 1.15 + halo + edge * 0.55) * power;

	// What it mirrors of the room and of the lamps.
	Lamps l = ReadLamps(i.WorldPosition, i.Normal, i.Normal, i.View, 0.14, metre);
	float shine = Schlick(facing, 0.08);
	vec3 glint = l.Shine * shine * 2.0;
	vec3 mirrored = Room(reflect(-i.View, i.Normal)) * Air() * shine * 1.5 + glint / (1.0 + max(glint.r, max(glint.g, glint.b)));

	o.Albedo = body * 0.35;
	o.Roughness = 0.42;
	o.Metalness = 0.0;
	o.Emissive = lit * i.Tint.rgb + mirrored;
}
]]

local made: Material? = nil

local function make(): Material
	local shader = Instance.new("ShaderScript")
	shader.Name = SHADER
	shader.Source = SOURCE
	shader.Parent = ReplicatedStorage
	local material = Instance.new("Material")
	material.Name = "IceThroneMagic"
	material.Shader = SHADER
	material.Parent = ReplicatedStorage
	made = material
	return material
end

-- Dresses a part whose mesh is made for this look.
function Stone.Apply(part: BasePart, scale: number, tint: Color3)
	local material = made or make()
	material:SetMaterialParameter("metre", scale)
	part.MaterialInstance = material
	part.Color = tint
	part.Transparency = 0
	part.EmissiveStrength = 1
	part.EmissiveTint = Color3.new(1, 1, 1)
end

return Stone
