// A billowing toon cloud, cream on top and blue underneath.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 pale = 0.92, 0.9, 0.74
#pragma parameter float density = 2.1
#pragma parameter vec3 shade = 0.3, 0.62, 0.76
#pragma parameter float depth = 0.22
#pragma parameter float speed = 0.12

void Vertex(inout VertexInput v) {
	Inflate(v, depth * size);
	PassObjectSpace(v);
}

float Billow(vec3 at, float time) {
	vec3 toward;
	float big = LookCells(at * density + time, toward).x;
	float small = LookNoise(at * density * 3.2 - time * 2.0);
	return clamp(sqrt(max(1.0 - big * big * 1.15, 0.0)) * 0.85 + small * 0.18, 0.0, 1.0);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	float reach = LookShellReach(k, depth);
	float time = i.Time * speed;
	vec3 under = k.N;
	vec4 at = vec4(k.P, depth);
	bool held = false;
	for (int index = 0; index < 14 && !held; index++) {
		at = LookShell(k, depth, reach * (float(index) + 0.3) / 14.0, under);
		held = at.w < depth * Billow(at.xyz - under * at.w, time);
	}
	if (!held && LookClearance(k, depth) > 0.0) discard;
	vec3 root = at.xyz - under * at.w;
	float here = Billow(root, time);
	vec3 gradient = vec3(Billow(root + vec3(0.05, 0, 0), time), Billow(root + vec3(0, 0.05, 0), time), Billow(root + vec3(0, 0, 0.05), time)) - here;
	vec3 normal = LookBump(under, gradient / 0.05 * depth * 1.9);
	float lit = dot(normal, normalize(k.Up * 1.2 + k.V * 0.8)) * 0.6 + 0.1 + here * 0.5;
	vec3 tone = mix(shade, mix(shade, pale, 0.6), smoothstep(0.3, 0.42, lit));
	LookUnlit(o, mix(tone, pale, smoothstep(0.55, 0.75, lit)));
}
