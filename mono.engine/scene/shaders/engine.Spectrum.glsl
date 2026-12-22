// A smooth rainbow that slides over the surface.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter float bands = 0.32
#pragma parameter float speed = 0.08
#pragma parameter float bend = 0.25

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	float warp = (LookNoise(k.P * 1.3 + i.Time * speed) - 0.5) * bend;
	float hue = dot(k.N, vec3(0.75, 0.35, 0.3)) * bands + warp + 0.14 + i.Time * speed;
	float lit = 0.75 + 0.25 * dot(k.N, k.Up);
	LookUnlit(o, mix(LookHue(hue), vec3(1.0), 0.06) * lit);
}
