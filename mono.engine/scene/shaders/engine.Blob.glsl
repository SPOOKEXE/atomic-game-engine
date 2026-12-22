// A soft body that wobbles.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 colour = 0.95, 0.3, 0.52
#pragma parameter float wobble = 0.55
#pragma parameter float speed = 0.6

// Long waves only, so the mesh stays smooth. A Vertex is compiled without the
// script's other functions, so the Surface repeats the two phases.
void Vertex(inout VertexInput v) {
	vec3 at = normalize(v.Local);
	vec3 a = at.yzx * 2.1 + vec3(0.0, 1.7, 3.1) + v.Time * speed;
	vec3 b = at.zxy * 1.3 + vec3(2.2, 0.4, 5.0) - v.Time * speed * 0.7;
	Inflate(v, dot(sin(a) * cos(b), vec3(1.0 / 3.0)) * wobble * size);
	PassObjectSpace(v);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	// The slope of the displacement the vertices took.
	vec3 at = normalize(k.P);
	vec3 a = at.yzx * 2.1 + vec3(0.0, 1.7, 3.1) + i.Time * speed;
	vec3 b = at.zxy * 1.3 + vec3(2.2, 0.4, 5.0) - i.Time * speed * 0.7;
	vec3 around = ((cos(a) * cos(b) * 2.1).zxy - (sin(a) * sin(b) * 1.3).yzx) / 3.0;
	vec3 normal = LookBump(k.N, around * wobble);
	float facing = clamp(dot(normal, k.V), 0.0, 1.0);
	o.Albedo = colour * 0.75;
	o.Normal = LookToWorld(k, normal);
	o.Roughness = 0.4;
	o.Emissive = colour * (0.28 + 0.5 * pow(1.0 - facing, 3.0));
}
