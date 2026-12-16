// A pink toon surface in two flat tones with a pale rim.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 colour = 0.9, 0.2, 0.45
#pragma parameter float edge = 0.1
#pragma parameter vec3 shade = 0.6, 0.08, 0.34
#pragma parameter float rim = 0.3

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	o.Albedo = vec3(0.0);
	o.Specular = 0.0;
	float facing = clamp(dot(k.N, k.V), 0.0, 1.0);
	o.Custom[0].x = smoothstep(rim + 0.04, rim, facing);
	o.Emissive = shade * 0.55;
}

vec3 Light(SurfaceOutput s, LightSample l) {
	float lit = smoothstep(edge, edge + 0.03, dot(s.Normal, l.Direction)) * l.Shadow;
	return (max(colour - shade * 0.55, vec3(0.0)) + s.Custom[0].x * vec3(0.35)) * lit * l.Colour * 0.6;
}
