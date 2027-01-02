--!strict
-- Rain in the air, and before the open sky the uneven tone of the cloud. Where the rain lands is drawn with the ground, in
-- `HollowHaze`. Seen from the car all drops move one way, along `axis`, so they are drawn as lines on tubes round that axis:
-- straight down when the car stands, out of one point ahead of it at speed.
--
-- Under the rain it lays what the sky spills over the wood's edge and the window frame, which `SkyGlow` drew before. That
-- comes ahead of the water on the glass, so a drop before the sky keeps its dark edge.

return [[
#pragma parameter vec3 turn = 0, 0, 0
#pragma parameter float fallen = 0
#pragma parameter vec3 eye = 0, 0, 0
#pragma parameter vec3 axis = 0, -1, 0
#pragma parameter float streak = 0.1
#pragma parameter float nearest = 0.5
#pragma parameter float amount = 1

const vec3 SKY = vec3(0.62, 0.66, 0.68);
// The light of the open sky as the picture holds it.
const vec3 OPEN_SKY = vec3(0.75, 0.77, 0.78);

float Hash(vec3 at) {
	uvec3 q = uvec3(ivec3(floor(at + 0.5)) + 1048576);
	uint h = q.x * 0x8da6b343u ^ q.y * 0xd8163841u ^ q.z * 0xcb1ab31fu;
	h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12; h *= 0x297a2d39u; h ^= h >> 15;
	return float(h >> 8) / 16777216.0;
}

vec3 Turned(vec3 v) {
	float w = sqrt(max(1.0 - dot(turn, turn), 0.0));
	vec3 twice = 2.0 * cross(turn, v);
	return v + w * twice + cross(turn, twice);
}

// How much a cloud dims the sky that way, 0 to 1: broad waves that bend each other, for noise would cost more than the rain.
float Cloud(vec3 way) {
	vec2 at = way.xz / (max(way.y, 0.0) + 0.22);
	at += vec2(0.7 * sin(at.y * 1.3 + 1.0), 0.6 * sin(at.x * 1.7 + 4.0));
	float broad = sin(at.x * 1.9 + 0.6 * at.y) * sin(at.y * 1.4 - 0.5 * at.x + 2.0);
	return clamp(0.5 + 0.4 * broad + 0.2 * sin(at.x * 4.3 + 2.1 * at.y + 2.0 * broad), 0.0, 1.0);
}

vec4 Pass(PassInput i) {
	vec3 ahead = vec3(vec2(i.UV.x - 0.5, 0.5 - i.UV.y) * lighting.Target.xy / lighting.View.y, -1.0);
	float stretch = length(ahead);
	vec3 way = Turned(ahead);
	float cover = 0.0;

	way /= stretch;
	float along = dot(way, axis);
	vec3 side = way - axis * along;
	float off = max(length(side), 1e-4);
	vec3 first = normalize(cross(axis, vec3(0.0, 1.0, 0.0)) + vec3(1e-4, 0.0, 0.0));
	float angle = atan(dot(side, cross(axis, first)), dot(side, first)) / 6.2831853 + 0.5;
	float seen = i.Depth * stretch, start = nearest * stretch;
	float radius = 0.9;
	// A drop has only so much light: the longer the line it is smeared to, the fainter.
	float smear = pow(min(0.08 / streak, 1.0), 0.8);
	float open_ = smoothstep(0.5, 0.9, i.Depth / lighting.View.z);
	for (int layer = 0; layer < 4; ++layer) {
		// Many short lines at some metres tell the eye that it rains; a few long ones at the lens look like scratches.
		float near = layer < 3 ? 1.0 : 0.0;
		float far = radius / off;
		if (far > start && far < seen && far < 60.0) {
			float columns = floor(radius * 6.2831853 / 0.05);
			float across = angle * columns, column = floor(across);
			float own = Hash(vec3(column, layer, 1.0));
			float reach = 0.8 + 0.7 * own;
			float place = (radius * along / off - fallen * (0.9 + 0.2 * own)) / reach + own * 31.0;
			float cell = floor(place);
			float chance = Hash(vec3(column, cell, layer + 5.0));
			float share = (0.6 + 0.25 * near) * amount;
			if (chance < share) {
				// No two alike: some long and faint, some short, a few bright.
				float kind = chance / share, bright = fract(kind * 7.0);
				float long_ = 0.35 + 1.3 * kind * kind;
				float metres = 6.2831853 * radius / columns;
				float lane = 0.2 + 0.6 * Hash(vec3(column, cell, layer + 9.0));
				float beside = abs(across - column - lane) * metres;
				float pixel = far / lighting.View.y;
				float line = clamp(0.0009 / pixel, 0.0, 1.0) * (1.0 - smoothstep(0.35 * pixel, 1.05 * pixel + 0.0004, beside));
				float run = (place - cell) * reach / (streak * long_);
				float length_ = smoothstep(0.0, 0.25, run) * (1.0 - smoothstep(0.75, 1.0, run));
				cover += line * length_ * (0.22 + 0.95 * bright * bright * bright) * smear * smoothstep(0.8, 2.6, far) * exp(-far * 0.012);
			}
		}
		radius *= 1.75;
	}
	cover = min(cover, 0.7) * 0.8;
	// Before the sky a drop is hardly to be told from it.
	cover *= 1.0 - 0.7 * open_;
	float shade = open_ > 0.0 ? 0.24 * open_ * Cloud(way) : 0.0;
	float spill = i.Depth < lighting.View.z ? Previous(i.UV).r : 0.0, all_ = 1.0 - (1.0 - cover) * (1.0 - shade) * (1.0 - spill);
	if (all_ < 0.001) return vec4(0.0);
	return vec4((SKY * 0.92 * cover + OPEN_SKY * spill * (1.0 - cover)) / all_, all_);
}
]]
