// Confetti stuck over the surface, open between the pieces.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter float density = 8
#pragma parameter float radius = 0.36

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

vec3 Confetti(float id) {
	float pick = fract(id * 17.0);
	vec3 colour = LookHue(fract(id * 41.0));
	return pick < 0.18 ? vec3(0.75) : pick < 0.3 ? vec3(0.06) : mix(colour, vec3(0.75), 0.3) * 0.8;
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	for (int layer = 0; layer < 3; layer++) {
		vec3 toward;
		vec3 cells = LookCells(k.P * density + float(layer) * 7.31, toward);
		vec3 across = toward - k.N * dot(toward, k.N);
		if (length(across) > radius || abs(dot(toward, k.N)) > 0.45) continue;
		o.Albedo = Confetti(cells.z);
		o.Emissive = o.Albedo * 0.35;
		o.Roughness = 0.6;
		return;
	}
	discard;
}
