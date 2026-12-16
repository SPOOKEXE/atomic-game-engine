// Blades standing on whatever faces up, over mossy ground.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter float density = 15
#pragma parameter float depth = 0.2
#pragma parameter vec3 tip = 0.5, 0.72, 0.1
#pragma parameter float coverage = 0.1
#pragma parameter vec3 ground = 0.03, 0.13, 0.12

void Vertex(inout VertexInput v) {
	Inflate(v, depth * size);
	PassObjectSpace(v);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	float reach = LookShellReach(k, depth);
	o.Roughness = 0.9;
	o.Specular = 0.3;
	for (int index = 0; index < 40; index++) {
		vec3 under;
		vec4 at = LookShell(k, depth, reach * (float(index) + 0.5) / 40.0, under);
		float height = clamp(at.w / depth, 0.0, 1.0);
		// Blades droop outward and down, and lean with the wind.
		vec3 wind = vec3(sin(i.Time * 1.6 + at.x * 3.0), 0.0, cos(i.Time * 1.2 + at.z * 3.0)) * 0.025;
		vec3 root = at.xyz - under * at.w - (wind - k.Up * 0.08) * height * height;
		vec3 grid = root * density;
		vec3 cell = floor(grid);
		vec3 random = LookHash3(cell);
		vec3 from = grid - cell - 0.5 - (random - 0.5) * 0.4;
		float across = length(from - under * dot(from, under));
		float grown = smoothstep(coverage - 0.25, coverage + 0.2, dot(under, k.Up) + (random.y - 0.5) * 0.3);
		float tall = grown * (0.55 + 0.45 * random.x);
		if (height > tall || across > 0.4 * (1.0 - height / max(tall, 1e-3)) + 0.03) continue;
		o.Albedo = mix(ground, tip * (0.75 + 0.5 * random.z), smoothstep(0.0, 0.8, height));
		o.Normal = LookToWorld(k, normalize(under + (random - 0.5) * 0.5));
		o.Occlusion = 0.4 + 0.6 * height;
		return;
	}
	if (LookClearance(k, depth) > 0.0) discard;
	float moss = LookFbm(k.P * 5.0);
	o.Albedo = mix(ground, ground * 2.2 + vec3(0.02, 0.05, 0.0), smoothstep(0.4, 0.65, moss));
}
