// A dark body crossed by a few coloured lines that bend as they drift.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 body = 0.03, 0.028, 0.034
#pragma parameter float density = 3.2
#pragma parameter float width = 0.05
#pragma parameter float speed = 0.25

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	float bend = sin(k.P.y * 2.2 + i.Time * speed) * 0.28 + sin(k.P.z * 1.7 - i.Time * speed * 1.3) * 0.22;
	float at = (k.P.x + bend + k.P.y * 0.25) * density;
	float id = floor(at);
	float line = 1.0 - smoothstep(width, width + max(fwidth(at), 0.01), abs(fract(at) - 0.5));
	float pick = LookHash(vec3(id, 2.0, 6.0));
	vec3 colour = pick < 0.28 ? vec3(0.9, 0.08, 0.16) : pick < 0.52 ? vec3(0.06, 0.7, 0.25) : pick < 0.76 ? vec3(0.4, 0.12, 0.62) : vec3(0.3, 0.3, 0.07);
	float flow = 0.45 + 0.55 * sin(k.P.y * 3.0 + i.Time * speed * 6.0 + pick * 20.0);
	o.Albedo = body;
	o.Roughness = 0.4;
	o.Emissive = colour * line * (0.6 + 0.7 * flow);
}
