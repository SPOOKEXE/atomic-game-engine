// Deep purple with small stars that twinkle at several depths.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 colour = 0.055, 0.018, 0.15
#pragma parameter float density = 9
#pragma parameter float speed = 1

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	vec3 stars = vec3(0.0);
	for (int layer = 0; layer < 3; layer++) {
		// Each layer sits a little deeper, so the stars slide as the eye moves.
		vec3 at = (k.P - k.V * 0.12 * float(layer)) * density * (1.0 + 0.6 * float(layer)) + float(layer) * 11.0;
		vec3 cell = floor(at);
		vec3 random = LookHash3(cell);
		vec3 from = at - cell - 0.25 - 0.5 * random;
		from -= k.V * dot(from, k.V);
		float radius = 0.07 + 0.13 * random.x * random.x;
		float twinkle = 0.35 + 0.65 * sin(i.Time * speed * (1.0 + random.y * 3.0) + random.z * 40.0);
		stars += step(0.72, random.y) * smoothstep(radius, radius * 0.3, length(from)) * max(twinkle, 0.05) *
				 mix(vec3(0.75, 0.7, 1.0), vec3(1.0), random.z);
	}
	float facing = clamp(dot(k.N, k.V), 0.0, 1.0);
	LookUnlit(o, colour * (0.75 + 0.5 * facing + 0.35 * LookFbm(k.P * 2.0)) + stars * 1.5);
}
