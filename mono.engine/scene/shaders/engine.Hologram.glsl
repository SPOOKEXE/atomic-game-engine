// Rows of light points in the part's shape, crossed by a scan.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 colour = 0.25, 0.85, 0.95
#pragma parameter float density = 8
#pragma parameter float speed = 0.5

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	if (dot(k.N, k.V) < 0.0) discard;
	vec2 at = LookSprite(k);
	vec2 cell = floor(at * density);
	vec2 within = abs(fract(at * density) - 0.5);
	float scan = exp(-6.0 * abs(fract(at.y * 0.35 - i.Time * speed * 0.5) - 0.5));
	float random = LookHash(vec3(cell, floor(i.Time * 3.0 + LookHash(vec3(cell, 1.0)) * 3.0)));
	float point = step(max(within.x, within.y), 0.13) * (0.45 + 0.55 * random + scan);
	float haze = 0.07 + 0.22 * pow(1.0 - clamp(dot(k.N, k.V), 0.0, 1.0), 2.5) + 0.22 * scan;
	LookUnlit(o, colour * (point > 0.0 ? 0.7 + point * 1.2 : 0.8) + vec3(point * 0.35));
	LookCover(k, o, point > 0.0 ? 1.0 : haze);
}
