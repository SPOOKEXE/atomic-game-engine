// Pastel colours that shift with the view, under one hard shadow.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 base = 0.72, 0.52, 0.62
#pragma parameter float shift = 0.5
#pragma parameter float shadow = 0.72

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	float facing = clamp(dot(k.N, k.V), 0.0, 1.0);
	float film = facing * 1.4 + dot(k.N, k.Up) * 0.35;
	vec3 tint = 0.5 + 0.5 * cos(6.2831853 * (film + vec3(0.0, 0.33, 0.67)));
	o.Albedo = mix(base, base * 0.55 + tint * 0.45, shift);
	o.Custom[0].x = facing;
}

vec3 Light(SurfaceOutput s, LightSample l) {
	float lit = smoothstep(0.0, 0.04, dot(s.Normal, l.Direction)) * mix(shadow, 1.0, l.Shadow);
	float sheen = pow(1.0 - s.Custom[0].x, 3.0) * 0.35;
	return (s.Albedo * mix(1.0 - shadow, 1.0, lit) * 0.42 + vec3(0.9, 0.75, 1.0) * sheen * lit * 0.5) * l.Colour;
}
