// Glowing motes wandering inside the part, blinking in turn.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 colour = 1, 0.6, 0.18
#pragma parameter float density = 1.8
#pragma parameter float radius = 0.11
#pragma parameter float speed = 0.8

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	vec3 mote = LookMotes(k, density, radius, i.Time * speed);
	float blink = 0.25 + 0.75 * smoothstep(-0.4, 0.6, sin(i.Time * speed * 2.0 + mote.x * 40.0));
	float core = smoothstep(1.0, 0.7, mote.y);
	float halo = exp(-max(mote.y - 0.8, 0.0) * 1.3) * 0.35;
	float glow = max(core, halo) * blink;
	LookUnlit(o, mix(colour * 1.8, vec3(2.4, 2.1, 1.4), core) * (0.4 + blink));
	LookCover(k, o, glow > 0.03 ? glow : 0.0);
}
