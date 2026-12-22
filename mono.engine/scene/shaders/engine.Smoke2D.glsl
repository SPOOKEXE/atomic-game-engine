// A soft puff of smoke facing the eye.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 colour = 0.95, 0.95, 0.95
#pragma parameter float density = 1.2
#pragma parameter float speed = 0.35

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	vec2 at = LookSprite(k);
	float time = i.Time * speed;
	float puff = LookFbm(vec3(at * 1.6 - vec2(0.0, time), time * 0.6));
	float curl = LookFbm(vec3(at * 3.1 + puff * 1.5, time * 0.8 + 9.0));
	float edge = length(at) + (puff - 0.5) * 0.9 + (curl - 0.5) * 0.35;
	float cover = smoothstep(0.92, 0.1, edge);
	LookUnlit(o, colour * (0.35 + 0.75 * cover * (0.6 + 0.8 * curl)));
	LookCover(k, o, cover * density);
}
