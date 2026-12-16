// Thin lines along the mesh's UVs with nothing between them.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 colour = 0.85, 0.85, 0.85
#pragma parameter float width = 1 // pixels
#pragma parameter vec2 cells = 18, 12

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	vec2 at = i.MeshUV * cells;
	vec2 edge = abs(fract(at + 0.5) - 0.5) / max(fwidth(at), vec2(1e-5));
	float line = 1.0 - smoothstep(width * 0.5 - 0.5, width * 0.5 + 0.5, min(edge.x, edge.y));
	if (line < 0.3 || dot(k.N, k.V) < 0.0) discard;
	LookUnlit(o, colour * line);
}
