// Confetti floating inside the part.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter float density = 4
#pragma parameter float radius = 0.2
#pragma parameter float speed = 0.5

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

vec3 Confetti(float id) {
	float pick = fract(id * 17.0);
	vec3 colour = LookHue(fract(id * 41.0));
	return pick < 0.18 ? vec3(0.75) : pick < 0.3 ? vec3(0.06) : mix(colour, vec3(0.75), 0.3) * 0.8;
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	vec3 mote = LookMotes(k, density, radius, i.Time * speed);
	if (mote.y > 1.0 || dot(k.N, k.V) < 0.0) discard;
	o.Albedo = Confetti(mote.x);
	o.Emissive = o.Albedo * mix(0.6, 0.2, mote.z / max(LookChord(k), 1e-3));
	o.Roughness = 0.6;
}
