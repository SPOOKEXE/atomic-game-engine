--!strict
-- Haze that lies in the low ground, thicker the deeper, on top of the even haze the whole wood stands in. It thins
-- with height as smoke in still air does, and lies in banks with clear air between them, so that one row of trees
-- stands dark and the next one pale.
--
-- Under it the rings where rain hits the ground. They belong to the ground, so they are drawn before the spray, which
-- hides them, and before the shutter, which smears them with the road. At speed no ring is left of them, only a faint uneven
-- shimmer on the wet road.

return [[
#pragma parameter vec3 turn = 0, 0, 0
#pragma parameter float clock = 0
#pragma parameter vec3 eye = 0, 0, 0
#pragma parameter float low = 0
#pragma parameter float nearest = 0.5
#pragma parameter vec3 car = 0, 0, 0
#pragma parameter float rings = 1

const float DEEP = 3.2;
const float REACH = 80.0;
// Nearer than this, metres, there is none: the wood by the road keeps its blacks.
const float CLEAR = 18.0;
const vec3 COLOUR = vec3(0.42, 0.46, 0.475);
const vec3 SKY = vec3(0.62, 0.66, 0.68);

float Noise(vec2 p) {
	vec2 c = floor(p), f = p - c;
	f = f * f * (3.0 - 2.0 * f);
	vec4 h = fract(sin(vec4(dot(c, vec2(127.1, 311.7)), dot(c + vec2(1, 0), vec2(127.1, 311.7)),
		dot(c + vec2(0, 1), vec2(127.1, 311.7)), dot(c + vec2(1, 1), vec2(127.1, 311.7)))) * 43758.5453);
	return mix(mix(h.x, h.y, f.x), mix(h.z, h.w, f.x), f.y);
}

float Hash(vec3 at) {
	uvec3 q = uvec3(ivec3(floor(at + 0.5)) + 1048576);
	uint h = q.x * 0x8da6b343u ^ q.y * 0xd8163841u ^ q.z * 0xcb1ab31fu;
	h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12; h *= 0x297a2d39u; h ^= h >> 15;
	return float(h >> 8) / 16777216.0;
}

// Rings and little crowns where drops hit what lies level. `cell` metres hold one drop at a time.
float Splashes(vec2 at, float cell, float pixel, float seed) {
	vec2 q = at / cell, own = floor(q);
	float when = clock / 0.42 + Hash(vec3(own, seed));
	float age = fract(when), turnOf = floor(when);
	if (Hash(vec3(own, seed + 11.0 + turnOf)) > 0.55) return 0.0;
	vec2 middle = 0.5 + 0.55 * (vec2(Hash(vec3(own, seed + 3.0 + turnOf * 3.0)), Hash(vec3(own, seed + 4.0 + turnOf * 3.0))) - 0.5);
	float away = length(q - own - middle) * cell;
	float wide = 0.0035, ring = 0.012 + 0.055 * sqrt(age);
	float line = clamp(wide / pixel, 0.0, 1.0) * (1.0 - smoothstep(0.0, max(wide, pixel), abs(away - ring)));
	float crown = clamp(0.012 / pixel, 0.0, 1.0) * (1.0 - smoothstep(0.004, max(0.014, pixel), away)) * (1.0 - smoothstep(0.1, 0.3, age));
	return line * (1.0 - age) * (1.0 - age) + 1.6 * crown;
}

// 0 on the ground the car keeps dry and where its wake has just torn the water, 1 a step away. `car` holds the way from the
// eye to its middle, along X and Z, and its heading.
float Open(vec2 way) {
	vec2 from = way - car.xy, ahead = vec2(-sin(car.z), -cos(car.z));
	float along = dot(from, ahead), aside = abs(dot(from, vec2(-ahead.y, ahead.x)));
	return max(smoothstep(0.95, 1.35, aside), max(smoothstep(2.1, 2.5, along), smoothstep(3.4, 5.0, -along)));
}

// The rain on the road at speed, 0 to 1: small patches that come and go some fifteen times a second.
// The shutter draws them out; long ones would become pale dashes over the whole road.
float Shimmer(vec2 way) {
	vec2 ahead = vec2(-sin(car.z), -cos(car.z)), at = eye.xz + way;
	at = vec2(dot(at, ahead) * 7.0, dot(at, vec2(-ahead.y, ahead.x)) * 10.0);
	float when = clock * 15.0, on = fract(when);
	vec2 now = floor(when) * vec2(17.3, 9.1), next = now + vec2(17.3, 9.1);
	return smoothstep(0.3, 1.0, mix(Noise(at + mod(now, 311.0)), Noise(at + mod(next, 311.0)), on));
}

vec4 Pass(PassInput i) {
	if (i.Depth < nearest || IsSky(i.UV)) return vec4(0.0);
	vec3 v = vec3(vec2(i.UV.x - 0.5, 0.5 - i.UV.y) * lighting.Target.xy / lighting.View.y, -1.0);
	float w = sqrt(max(1.0 - dot(turn, turn), 0.0));
	vec3 twice = 2.0 * cross(turn, v);
	vec3 way = (v + w * twice + cross(turn, twice)) * i.Depth;
	float hit = 0.0;
	if (i.Depth < 17.0 && way.y < 0.0 && Normal(i.UV).y > 0.86) {
		float far = smoothstep(17.0, 9.0, i.Depth);
		if (rings > 0.0) {
			vec2 at = eye.xz + way.xz;
			float pixel = i.Depth / lighting.View.y * mix(1.0, length(way) / -way.y, 0.35);
			hit = Splashes(at, 0.19, pixel, 1.0) + Splashes(at + 7.3, 0.31, pixel, 5.0);
			hit = min(0.34 * hit * far, 0.56) * rings;
		}
		if (rings < 1.0) hit += 0.03 * Shimmer(way.xz) * smoothstep(13.0, 6.0, i.Depth) * (1.0 - rings);
		hit *= Open(way.xz);
	}
	if (i.Depth < CLEAR) return vec4(SKY * 0.92, hit);
	float rise = way.y / DEEP;
	float mean = abs(rise) < 1e-3 ? 1.0 : (1.0 - exp(-clamp(rise, -8.0, 40.0))) / rise;
	float thick = exp(-clamp((eye.y - low) / DEEP, -2.0, 20.0)) * mean * max(length(way) - CLEAR, 0.0) / REACH;
	// Banks of some 45 m, frayed at the edge.
	vec2 at = (eye.xz + way.xz) / 45.0 + clock * vec2(0.011, 0.007);
	float bank = 0.7 * Noise(at) + 0.3 * Noise(at * 3.1 + 5.7);
	thick *= mix(0.15, 2.6, smoothstep(0.35, 0.75, bank));
	float haze = 0.85 * (1.0 - exp(-thick)), both = 1.0 - (1.0 - haze) * (1.0 - hit);
	return vec4((COLOUR * haze + SKY * 0.92 * hit * (1.0 - haze)) / max(both, 1e-4), both);
}
]]
