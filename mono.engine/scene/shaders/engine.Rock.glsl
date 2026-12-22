// Cut stone with moss on its upper faces.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 stone = 0.04, 0.11, 0.13
#pragma parameter float moss = 0.62
#pragma parameter vec3 green = 0.3, 0.42, 0.06

void Vertex(inout VertexInput v) {
	float reach = max(length(v.Local), 1e-4);
	vec3 face;
	float kept = LookFacets(v.Local / reach, face);
	MoveLocal(v, v.Local * (kept - 1.0));
	PassObjectSpace(v);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	vec3 direction = normalize(k.P), face;
	float kept = LookFacets(direction, face);
	vec3 normal = normalize(mix(direction, face, smoothstep(1.0, 0.95, kept)) + (LookHash3(floor(k.P * 40.0)) - 0.5) * 0.04);
	float grain = LookFbm(k.P * 3.5);
	float fine = LookFbm(k.P * 11.0);
	float grown = smoothstep(0.05, 0.3, dot(normal, k.Up) - 0.9 + moss + (grain - 0.5) * 1.6);
	o.Albedo = mix(stone * (0.55 + 0.9 * fine), green * (0.35 + 1.1 * fine), grown);
	o.Normal = LookToWorld(k, normal);
	o.Roughness = 0.9;
	o.Specular = 0.5;
}
