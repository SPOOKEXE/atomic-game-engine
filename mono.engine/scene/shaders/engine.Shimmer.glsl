// Four-pointed sparkles winking over and around the part.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 colour = 1, 1, 1
#pragma parameter float reach = 0.25
#pragma parameter float stars = 9 // at most 16
#pragma parameter float speed = 0.6

void Vertex(inout VertexInput v) {
	Inflate(v, reach * size);
	PassObjectSpace(v);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	vec2 at = LookSprite(k);
	float glow = 0.0;
	for (int index = 0; index < min(int(stars), 16); index++) {
		float life = i.Time * speed * (0.7 + 0.1 * float(index % 5)) + float(index) * 0.37;
		vec3 random = LookHash3(vec3(index, floor(life), 4.0));
		float turn = random.x * 6.2831853;
		float y = random.y * 2.0 - 1.0;
		vec3 point = vec3(cos(turn) * sqrt(1.0 - y * y), y, sin(turn) * sqrt(1.0 - y * y));
		if (dot(point, k.Eye) < -0.2 * length(k.Eye)) point = -point;
		vec2 away = abs(at - LookProject(k, point * 0.98));
		float grown = sin(fract(life) * 3.1415927) * (0.1 + 0.17 * random.z * random.z);
		float star = sqrt(away.x) + sqrt(away.y);
		float span = sqrt(max(grown, 1e-4));
		glow = max(glow, max(smoothstep(span, span * 0.82, star), 0.4 * exp(-length(away) / max(grown * 0.35, 1e-3))));
	}
	if (glow > 0.02) {
		bool open = LookClearance(k, reach) > 0.0;
		DefaultSurface(i, o);
		vec3 under = open ? vec3(0.0) : vec3(1.0);
		if (glow > 0.5 || open) LookUnlit(o, colour * 2.2 * glow);
		else o.Emissive += colour * 1.6 * glow * under;
		if (open) LookCover(k, o, smoothstep(0.02, 0.6, glow));
		return;
	}
	if (LookClearance(k, reach) > 0.0) discard;
	DefaultSurface(i, o);
}
