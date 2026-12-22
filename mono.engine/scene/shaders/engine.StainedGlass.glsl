// Bright panes in white grout, with a patch of darkness crossing them.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec2 cells = 18, 11
#pragma parameter float dark = 0.5
#pragma parameter float speed = 0.12

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	vec2 tile;
	vec3 within = LookTiles(i.MeshUV, cells, tile);
	float gone = LookNoise(k.P * 1.3 + vec3(i.Time * speed, 0.0, 4.0)) * 0.8 + LookNoise(k.P * 4.0) * 0.2;
	float lit = smoothstep(dark - 0.03, dark + 0.03, gone);
	vec3 random = LookHash3(vec3(tile, 6.0));
	vec3 colour = random.x < 0.15 ? vec3(0.8, 0.72, 0.5) : LookHue(floor(random.x * 9.0) / 9.0) * (0.25 + 0.75 * random.y);
	float pane = smoothstep(0.05, 0.08, within.z);
	o.Albedo = mix(vec3(0.6), colour, pane) * mix(0.01, 0.7, lit);
	o.Roughness = mix(0.8, 0.15, pane);
	o.Emissive = colour * pane * lit * 0.45;
}
