// The aurora of an `AuroraEffect`: curtains of light far over the clouds. `sky.glsl` adds it
// to the sky a pixel sees.
//
// The light stands on lines along the ground and goes straight up from them, 100 to 260 km
// high. A ray climbs through those heights and adds up what it meets, so the curtains bend,
// overlap, and run together overhead as they do outdoors.
#ifndef AURORA_GLSL
#define AURORA_GLSL

const int AURORA_STEPS = 40;

float AuroraHash(vec2 p) {
	vec3 q = fract(vec3(p.xyx) * 0.1031);
	q += dot(q, q.yzx + 33.33);
	return fract((q.x + q.y) * q.z);
}

// Smooth noise from -1 to 1.
float AuroraNoise(vec2 p) {
	vec2 cell = floor(p), t = fract(p);
	t = t * t * (3.0 - 2.0 * t);
	return mix(
		mix(AuroraHash(cell), AuroraHash(cell + vec2(1.0, 0.0)), t.x),
		mix(AuroraHash(cell + vec2(0.0, 1.0)), AuroraHash(cell + vec2(1.0, 1.0)), t.x),
		t.y
	) * 2.0 - 1.0;
}

// `foot` is the colour of the lower edge, its w the brightness. `crown` is that of the top, its
// w how much of the sky has curtains. `time` counts seconds at the aurora's own speed, and
// `pixel` keeps the steps of neighbouring pixels apart.
vec3 Aurora(vec3 direction, vec4 foot, vec4 crown, float time, float seed, vec2 pixel) {
	if (direction.y <= 0.0) return vec3(0.0);
	// This pattern averages out over any few pixels, so the steps do not show.
	float start = fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
	// How far one step goes along the ground. A curtain thinner than that would fall between
	// two steps, so far ones are drawn wider and as much fainter.
	float reach = 1.0 / (direction.y + 0.12);
	float stride = length(direction.xz) * reach * 1.6 * 2.0 / float(AURORA_STEPS);
	float fine = 1.0 - smoothstep(1.5, 3.5, reach);
	vec3 light = vec3(0.0);
	for (int index = 0; index < AURORA_STEPS; ++index) {
		float share = (float(index) + start) / float(AURORA_STEPS);
		// Steps lie closer together at the foot, where the light changes fastest.
		float rise = share * share;
		// In hundreds of kilometres. The earth bends away under a flat ray, which so never
		// goes farther than this lets it.
		vec2 place = direction.xz * (1.0 + 1.6 * rise) * reach + seed * 17.0;
		vec2 bend = vec2(
			AuroraNoise(place * 0.5 + vec2(time * 0.013, 0.0)), AuroraNoise(place * 0.5 + vec2(31.0, 7.0 - time * 0.011))
		);
		vec2 folded = place + bend * 1.1;
		// A curtain stands wherever this passes a half.
		float line = folded.x * 0.42 + 0.55 * AuroraNoise(folded * vec2(0.5, 0.33) + vec2(3.0, time * 0.009));
		float off = abs(fract(line) - 0.5);
		float thin = 0.022, wide = max(thin, stride * share * 0.45);
		float curtain = exp(-off * off / (wide * wide)) * thin / wide + 0.12 * exp(-off * off * 40.0);
		// Whole lengths of it glow and go out, and thin rays run along it.
		float along = folded.y + bend.x * 0.8;
		float awake = smoothstep(
			0.55 - crown.w * 1.4, 1.05 - crown.w * 1.1, AuroraNoise(vec2(along * 0.45, floor(line) * 7.3 + time * 0.02))
		);
		// Between the curtains that glow there is nothing to add.
		if (awake <= 0.0) continue;
		float rays = 0.6 + 0.3 * AuroraNoise(vec2(along * 7.0, time * 0.25 + floor(line) * 3.0)) +
			0.22 * AuroraNoise(vec2(along * 26.0, time * 0.4)) * fine;
		float glow = smoothstep(0.0, 0.05, rise) * exp(-rise * (4.6 - 2.4 * rays)) * curtain * awake * rays;
		light += mix(foot.rgb, crown.rgb, smoothstep(0.12, 0.62, rise)) * glow * (2.0 * share + 0.15);
	}
	// Far away the air between takes its light.
	return light * foot.w * (9.0 / float(AURORA_STEPS)) * smoothstep(0.0, 0.2, direction.y);
}

#endif
