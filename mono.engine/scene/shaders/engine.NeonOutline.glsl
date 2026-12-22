// A near black body with one glowing line around its silhouette.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 colour = 1, 0.16, 0.75
#pragma parameter float width = 0.035
#pragma parameter vec3 body = 0.012, 0.008, 0.02

void Vertex(inout VertexInput v) {
	Inflate(v, width * size);
	PassObjectSpace(v);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	float edge = max(LookClearance(k, width), 1.0 - LookFlatEdge(k, i) / width);
	float halo = pow(1.0 - clamp(dot(k.N, k.V), 0.0, 1.0), 4.0) * step(0.05, k.Bend);
	LookUnlit(o, edge > 0.0 ? colour * 1.3 : body + colour * halo * 0.18);
}
