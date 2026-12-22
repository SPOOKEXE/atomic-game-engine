// A disco ball of loose coloured panes that flicker in turn.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec2 tiles = 15, 11
#pragma parameter float speed = 1

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	vec3 at = normalize(k.P);
	// Tilted, so the rows do not read as latitude.
	at.xy = mat2(0.97, 0.24, -0.24, 0.97) * at.xy;
	float turn = atan(at.z, at.x) / 6.2831853 + 0.5 + i.Time * speed * 0.02;
	vec2 tile;
	vec3 within = LookTiles(vec2(fract(turn), asin(clamp(at.y, -1.0, 1.0)) / 3.1415927 + 0.5), tiles, tile);
	float beat = floor(i.Time * speed + LookHash(vec3(tile, 2.0)) * 4.0);
	vec3 random = LookHash3(vec3(tile, beat * 0.37));
	vec2 inset = 0.06 + 0.2 * LookHash3(vec3(tile, 5.0)).xy * step(0.45, LookHash(vec3(tile, 8.0)));
	bool pane = all(greaterThan(within.xy, inset)) && all(lessThan(within.xy, 1.0 - inset.yx));
	o.Albedo = vec3(0.01);
	o.Roughness = 0.35;
	if (!pane || random.y < 0.14) return;
	vec3 colour = random.x < 0.36 ? vec3(0.95, 0.9, 0.45)
				: random.x < 0.62 ? vec3(0.06, 0.85, 0.42)
				: random.x < 0.86 ? vec3(0.95, 0.06, 0.4)
								  : vec3(0.14, 0.05, 0.22);
	LookUnlit(o, colour * (0.8 + 0.5 * random.z));
}
