// Blue-grey panels with soft bands scanning over them and a lit rim.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 colour = 0.05, 0.16, 0.26
#pragma parameter float speed = 0.25
#pragma parameter vec3 band = 0.2, 0.2, 0.21
#pragma parameter vec2 cells = 12, 8

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	vec2 tile;
	vec3 within = LookTiles(i.MeshUV, cells, tile);
	float height = dot(k.P, k.Up);
	float scan = LookNoise(vec3(height * 3.2 - i.Time * speed, 0.5, 2.0)) * 0.7 +
				 LookNoise(vec3(height * 8.0 - i.Time * speed * 2.0, 4.5, 1.0)) * 0.3;
	vec3 tone = mix(colour, band, smoothstep(0.35, 0.7, scan));
	tone *= 0.85 + 0.3 * LookHash(vec3(tile, 2.0));
	float line = 1.0 - smoothstep(0.012, 0.012 + max(fwidth(i.MeshUV.y * cells.y), 0.008), within.z);
	float rim = pow(1.0 - clamp(dot(k.N, k.V), 0.0, 1.0), 2.0);
	o.Albedo = mix(tone, vec3(0.01), line * 0.85);
	o.Roughness = 0.5;
	o.Emissive = o.Albedo * 0.2 + vec3(0.1, 0.38, 0.6) * rim * (1.0 - line);
}
