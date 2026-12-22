// A glowing grid on black, along the mesh's UVs.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 colour = 0.04, 1, 0.25
#pragma parameter float width = 0.07
#pragma parameter vec2 cells = 18, 12
#pragma parameter float speed = 0.4

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	vec2 tile;
	vec3 within = LookTiles(i.MeshUV, cells, tile);
	float line = 1.0 - smoothstep(width, width + max(fwidth(i.MeshUV.y * cells.y), 0.02), within.z);
	float pulse = 0.75 + 0.45 * sin(dot(k.P, k.Up) * 4.0 - i.Time * speed * 6.2831853);
	LookUnlit(o, colour * (line * pulse + 0.08 * exp(-within.z * 7.0)) + vec3(0.003, 0.006, 0.005));
}
