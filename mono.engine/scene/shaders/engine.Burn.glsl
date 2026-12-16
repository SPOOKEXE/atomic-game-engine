// Flat-toned flames climbing a charred body.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter float level = -0.15
#pragma parameter vec3 hot = 1, 0.55, 0.16
#pragma parameter float speed = 1

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	float height = dot(k.P, k.Up);
	vec3 at = k.P * 2.1 - k.Up * i.Time * speed * 0.9;
	float flame = LookNoise(at) * 0.7 + LookNoise(at * 2.3 + 4.0) * 0.4;
	float heat = level - height + (flame - 0.5) * 1.5;
	o.Albedo = vec3(0.035);
	o.Roughness = 0.9;
	if (heat < 0.0) {
		o.Emissive = vec3(1.0, 0.12, 0.05) * 0.5 * exp(heat * 14.0);
		return;
	}
	vec3 tone = mix(vec3(0.75, 0.07, 0.05), vec3(1.0, 0.2, 0.1), step(0.13, heat));
	tone = mix(tone, hot, step(0.5, heat));
	tone = mix(tone, vec3(1.0, 0.82, 0.45), step(1.0, heat));
	LookUnlit(o, tone * (1.1 + 0.5 * clamp(heat, 0.0, 1.5)));
}
