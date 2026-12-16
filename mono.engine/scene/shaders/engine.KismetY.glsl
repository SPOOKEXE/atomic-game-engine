// A sparse web of glowing nodes and threads around the part.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 thread = 0.16, 0.5, 0.85
#pragma parameter float nodes = 14 // at most 42
#pragma parameter float width = 0.011
#pragma parameter float speed = 1

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	vec2 glow = LookNetwork(k, int(nodes + 0.5), 0.92, width, i.Time * speed);
	LookUnlit(o, thread * glow.x * 1.6 + vec3(1.6, 1.8, 1.9) * glow.y);
	LookCover(k, o, clamp(max(glow.x, glow.y), 0.0, 1.0));
}
