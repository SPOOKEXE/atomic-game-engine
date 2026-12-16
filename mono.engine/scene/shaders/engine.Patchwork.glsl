// Glossy tiles in red, green and blue patches.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec2 cells = 20, 12
#pragma parameter float patches = 1.6
#pragma parameter float speed = 0.2

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	vec2 tile;
	vec3 within = LookTiles(i.MeshUV, cells, tile);
	vec3 toward;
	vec3 patch_ = LookCells(k.P * patches + i.Time * speed * 0.3, toward);
	float pick = fract(patch_.z * 3.0 + LookHash(vec3(tile, 1.0)) * 0.45);
	vec3 colour = pick < 0.34 ? vec3(0.8, 0.05, 0.035) : pick < 0.67 ? vec3(0.04, 0.42, 0.06) : vec3(0.07, 0.07, 0.62);
	colour *= 0.35 + 0.9 * LookHash(vec3(tile, 4.0));
	float grout = smoothstep(0.03, 0.07, within.z);
	o.Albedo = colour * mix(0.25, 1.0, grout);
	o.Roughness = mix(0.8, 0.25, grout);
	o.Emissive = o.Albedo * 0.25;
}
