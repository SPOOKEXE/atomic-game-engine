// Solid two-tone smoke that breaks apart as it rises.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 pale = 0.42, 0.4, 0.39
#pragma parameter float density = 0.5
#pragma parameter vec3 dark = 0.09, 0.055, 0.06
#pragma parameter float speed = 0.3

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

float SmokeAt(vec3 at, vec3 up, float time) {
	at = at * 1.5 - up * time;
	return LookNoise(at) * 0.6 + LookNoise(at * 2.1 + 3.0) * 0.34 + LookNoise(at * 4.4) * 0.08;
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	float chord = LookChord(k);
	float time = i.Time * speed;
	for (int index = 0; index < 24; index++) {
		vec3 at = k.P - k.V * chord * (float(index) + 0.2) / 24.0;
		float held = SmokeAt(at, k.Up, time);
		if (held < 1.02 - density + 0.12 * (length(at) / length(k.P) - 0.5)) continue;
		float ahead = SmokeAt(at + normalize(k.Up + k.V * 0.7) * 0.22, k.Up, time);
		LookUnlit(o, ahead < held - 0.015 ? pale : dark);
		return;
	}
	discard;
}
