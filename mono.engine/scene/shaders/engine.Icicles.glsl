// An iced ball with icicles hanging under it. Set `size` to the part's radius.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 ice = 0.12, 0.62, 0.72
#pragma parameter float drop = 0.65
#pragma parameter vec3 frost = 0.8, 0.97, 1
#pragma parameter float density = 3.6

void Vertex(inout VertexInput v) {
	// The lower half is pulled down into a skirt that the icicles are found in.
	vec3 down = TurnToWorld(vec4(-v.Rotation.xyz, v.Rotation.w), vec3(0.0, -1.0, 0.0));
	float below = step(0.02 * size, dot(v.Local, down));
	MoveLocal(v, down * below * drop * size);
	PassObjectSpace(v);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	if (dot(k.N, k.V) < -0.2 && inColour.a < 0.995) discard;
	vec3 side = normalize(abs(k.Up.x) > 0.9 ? cross(k.Up, vec3(0, 0, 1)) : cross(k.Up, vec3(1, 0, 0)));
	vec3 other = cross(k.Up, side);
	vec3 start = vec3(dot(k.P, side), dot(k.P, k.Up), dot(k.P, other));
	vec3 ray = -vec3(dot(k.V, side), dot(k.V, k.Up), dot(k.V, other));
	// Where the ray meets the ball itself.
	float toward = -dot(start, ray);
	float miss = 1.0 - dot(start, start) + toward * toward;
	float ball = miss > 0.0 ? max(toward - sqrt(miss), 0.0) : 1e3;
	float reach = min(ball, 2.4);
	for (int index = 0; index < 48; index++) {
		float along = reach * (float(index) + 0.5) / 48.0;
		vec3 at = start + ray * along;
		vec2 cell = floor(at.xz * density);
		vec3 random = LookHash3(vec3(cell, 3.0));
		vec2 centre = (cell + 0.5 + (random.xy - 0.5) * 0.3) / density;
		float out_ = dot(centre, centre);
		if (out_ > 0.97) continue;
		float root = -sqrt(1.0 - out_);
		float hung = (root - at.y) / (drop * (0.35 + 0.65 * random.z));
		float across = length(at.xz - centre) * density;
		if (hung < -0.3 || hung > 1.0 || across > 0.46 * (1.0 - max(hung, 0.0))) continue;
		vec2 turned = (at.xz - centre) * density / 0.46;
		float lit = dot(normalize(vec3(turned.x, 0.2, turned.y)), -ray);
		LookUnlit(o, mix(ice, frost, clamp(smoothstep(0.75, 0.95, lit) + hung * 0.55, 0.0, 1.0)));
		return;
	}
	if (ball > 100.0) discard;
	vec3 hit = start + ray * ball;
	vec3 near;
	vec3 cells = LookCells(hit * 1.5, near);
	float crack = 1.0 - smoothstep(0.02, 0.05, cells.y - cells.x);
	float facing = clamp(dot(hit, -ray), 0.0, 1.0);
	vec3 tone = mix(ice * 0.75, ice, smoothstep(-0.5, 0.4, hit.y + (LookNoise(hit * 5.0) - 0.5) * 0.6));
	tone = mix(tone, frost, 0.75 * smoothstep(0.62, 0.68, LookNoise(hit * 2.4 + 8.0) * 0.6 + hit.y * 0.45));
	tone = mix(tone, frost, max(crack * 0.5, pow(1.0 - facing, 2.5)));
	LookUnlit(o, tone);
}
