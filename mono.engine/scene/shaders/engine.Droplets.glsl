// Round beads of water clinging to a dark body.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 body = 0.03, 0.03, 0.032
#pragma parameter float density = 2.5
#pragma parameter float speed = 0.25

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	o.Albedo = body;
	o.Roughness = 0.45;
	for (int layer = 0; layer < 3; layer++) {
		float scale = density * (1.0 + float(layer) * 0.75);
		vec3 toward;
		vec3 cells = LookCells(k.P * scale + float(layer) * 13.7, toward);
		// A bead swells, then falls off and starts again.
		float life = fract(cells.z * 7.0 + i.Time * speed * (0.3 + cells.z));
		float radius = 0.34 * smoothstep(0.0, 0.5, life) * step(life, 0.96) * step(0.45, fract(cells.z * 31.0));
		vec3 across = -(toward - k.N * dot(toward, k.N));
		float out_ = length(across) / max(radius, 1e-4);
		if (out_ > 1.0) continue;
		vec3 normal = normalize(k.N * sqrt(max(1.0 - out_ * out_, 0.0)) + across / max(radius, 1e-4) * 0.9);
		vec3 light = normalize(k.Up + k.V * 0.6);
		float ring = smoothstep(0.7, 0.95, out_) * (0.25 + 0.75 * clamp(-dot(normal, light) + 0.6, 0.0, 1.0));
		float glint = smoothstep(0.93, 0.97, dot(normal, normalize(light + k.V)));
		o.Normal = LookToWorld(k, normal);
		o.Roughness = 0.08;
		o.Emissive = vec3(0.65, 0.68, 0.7) * ring * 0.7 + vec3(1.4) * glint;
		return;
	}
}
