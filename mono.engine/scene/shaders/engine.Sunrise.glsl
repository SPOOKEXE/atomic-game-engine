// Warm yellow that turns orange and magenta towards the edges.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 colour = 1, 0.58, 0.02
#pragma parameter float spread = 1.6
#pragma parameter vec3 rim = 1, 0.1, 0.3

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	vec3 right = normalize(cross(k.Up, k.V) + vec3(1e-4));
	float facing = clamp(dot(k.N, k.V), 0.0, 1.0);
	float turned = clamp(dot(k.N, right) * 0.8 + 0.3, 0.0, 1.0);
	float edge = pow(1.0 - facing, spread) * turned;
	vec3 tone = mix(colour, vec3(1.0, 0.3, 0.03), smoothstep(0.1, 0.4, edge));
	tone = mix(tone, rim, smoothstep(0.35, 0.8, edge));
	LookUnlit(o, tone * (0.85 + 0.2 * dot(k.N, k.Up)));
}
