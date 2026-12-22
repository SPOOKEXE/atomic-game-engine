// A ball of leaves, pale on top and deep green below.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter float density = 6.5
#pragma parameter float depth = 0.2
#pragma parameter vec3 leaf = 0.62, 0.85, 0.06
#pragma parameter vec3 shade = 0.03, 0.2, 0.09

void Vertex(inout VertexInput v) {
	Inflate(v, depth * size);
	PassObjectSpace(v);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	float reach = LookShellReach(k, depth);
	o.Roughness = 0.85;
	o.Specular = 0.3;
	for (int index = 0; index < 44; index++) {
		vec3 under;
		vec4 at = LookShell(k, depth, reach * (float(index) + 0.5) / 22.0 * 0.5, under);
		// Two grids at odd angles and a warp, so no rows show.
		vec3 grid = at.xyz * density + 0.9 * sin(at.yzx * density * 0.83 + float(index & 1) * 2.1);
		if ((index & 1) == 1) grid = vec3(grid.x * 0.8 - grid.y * 0.6, grid.x * 0.6 + grid.y * 0.8, grid.z) + 19.3;
		vec3 cell = floor(grid);
		vec3 random = LookHash3(cell);
		vec3 sway = 0.12 * sin(i.Time * 1.3 + random * 6.28);
		vec3 from = grid - cell - 0.5 - (random - 0.5) * 0.5 - sway;
		// Each leaf is a disc leaning its own way.
		vec3 lean = normalize(random.zxy - 0.5 + under * 0.8);
		float across = length(from - lean * dot(from, lean)) + abs(dot(from, lean)) * 2.2;
		if (across > 0.46 || random.y > 0.35 + 1.1 * (1.0 - at.w / depth)) continue;
		float lit = clamp(dot(under, k.Up) * 0.45 + 0.5 + (random.x - 0.5) * 0.5 + at.w / depth * 0.15, 0.0, 1.0);
		o.Albedo = mix(shade, leaf, smoothstep(0.15, 0.85, lit));
		o.Normal = LookToWorld(k, normalize(under + lean * 0.35));
		o.Emissive = o.Albedo * 0.12;
		return;
	}
	if (LookClearance(k, depth) > 0.0) discard;
	o.Albedo = shade * 0.35;
}
