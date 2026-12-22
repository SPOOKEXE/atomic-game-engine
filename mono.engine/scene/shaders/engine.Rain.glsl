// Streaks of rain falling through the part's shape.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 colour = 0.8, 0.82, 0.85
#pragma parameter float density = 26
#pragma parameter float speed = 1.6

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	if (dot(k.N, k.V) < 0.0) discard;
	vec2 at = LookSprite(k);
	float best = 0.0;
	for (int layer = 0; layer < 2; layer++) {
		float column = at.x * density * (1.0 + float(layer) * 0.45) + float(layer) * 31.7;
		float id = floor(column);
		float random = LookHash(vec3(id, float(layer), 1.0));
		float fall = at.y * 2.6 + i.Time * speed * (1.0 + random * 0.5) + random * 17.0;
		float along = fract(fall);
		float thin = 0.34 * smoothstep(0.0, 0.25, along) * smoothstep(0.85, 0.7, along);
		float across = abs(fract(column) - 0.5);
		float streak = smoothstep(thin, thin * 0.5, across) * step(0.02, thin);
		best = max(best, streak * (0.35 + 0.65 * along) * (layer == 0 ? 1.0 : 0.5));
	}
	if (best < 0.06) discard;
	LookUnlit(o, colour * best * mix(0.25, 1.1, smoothstep(-0.9, 0.7, at.y)));
}
