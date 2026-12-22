// Ceramic tiles eaten away by holes with a burning edge.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec2 cells = 20, 12
#pragma parameter float amount = 0.36 // 0 whole to 1 gone
#pragma parameter float speed = 0.15
#pragma parameter vec3 edge = 1, 0.25, 0.03

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	vec3 drift = vec3(0.0, i.Time * speed, 0.0);
	float eaten = LookNoise(k.P * 2.3 + drift) * 0.72 + LookNoise(k.P * 7.0 - drift) * 0.28 - amount;
	if (eaten < 0.0) discard;
	vec2 tile;
	vec3 within = LookTiles(i.MeshUV, cells, tile);
	float pick = LookHash(vec3(tile, 3.0));
	vec3 colour = pick < 0.27 ? vec3(0.05, 0.3, 0.31) : pick < 0.5 ? vec3(0.78, 0.24, 0.12) : pick < 0.78 ? vec3(0.82, 0.68, 0.48) : vec3(0.3, 0.1, 0.06);
	float grout = smoothstep(0.04, 0.08, within.z);
	o.Albedo = mix(vec3(0.55, 0.5, 0.42), colour * (0.8 + 0.4 * LookHash(vec3(tile, 7.0))), grout);
	o.Roughness = mix(0.9, 0.35, grout);
	o.Emissive = edge * 3.0 * smoothstep(0.035, 0.0, eaten);
}
