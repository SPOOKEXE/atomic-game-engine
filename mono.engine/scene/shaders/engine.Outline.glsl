// A line around the silhouette of the part's ordinary surface. A flat face gets its
// edges drawn instead.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 colour = 1, 1, 1
#pragma parameter float width = 0.06

void Vertex(inout VertexInput v) {
	Inflate(v, width * size);
	PassObjectSpace(v);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	DefaultSurface(i, o);
	if (LookClearance(k, width) > 0.0 || LookFlatEdge(k, i) < width) LookUnlit(o, colour);
}
