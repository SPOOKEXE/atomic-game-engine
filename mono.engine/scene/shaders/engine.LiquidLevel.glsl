// A clear ball part full of a sloshing liquid. Clear parts of the ball are open.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 liquid = 0.42, 0.09, 0.55
#pragma parameter float level = -0.12 // -1 empty to 1 full
#pragma parameter vec3 rim = 1, 1, 1
#pragma parameter float slosh = 0.06

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	if (dot(k.N, k.V) < 0.0) discard;
	vec2 sprite = LookSprite(k);
	vec2 glint = (sprite - vec2(0.46, 0.46)) * mat2(0.8, 0.6, -0.6, 0.8);
	vec2 spark = sprite - vec2(0.58, 0.02);
	if (1.0 - dot(k.N, k.V) > 0.62 || dot(glint / vec2(0.17, 0.27), glint / vec2(0.17, 0.27)) < 1.0 ||
		dot(spark, spark) < 0.011) {
		LookUnlit(o, rim);
		return;
	}
	float reach = length(k.P);
	float wave = slosh * sin(k.P.x * 4.0 + i.Time * 2.2) * cos(k.P.z * 3.0 + i.Time * 1.5);
	float top = (level + wave) * reach;
	float height = dot(k.P, k.Up);
	if (height < top) {
		LookUnlit(o, liquid * (0.75 + 0.35 * smoothstep(-reach, top, height)));
		return;
	}
	float down = dot(k.V, k.Up);
	if (down <= 0.0 || (height - top) / down > LookChord(k)) discard;
	LookUnlit(o, liquid * 0.55);
}
