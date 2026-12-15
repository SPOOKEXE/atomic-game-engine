// Two round cores, each a segment from its centre by plus or minus its half,
// with a radius round it. B's centre is `apart` from A's; points come out from
// A's centre with the gap in w, and the normal runs from A to B.
uint RoundsMeet(vec3 apart, vec3 halfA, float radiusA, vec3 halfB, float radiusB, out vec3 normal, out vec4 points[4]) {
	float aa = dot(halfA, halfA), bb = dot(halfB, halfB), ab = dot(halfA, halfB);
	float toA = dot(apart, halfA), toB = dot(apart, halfB);
	float s = 0.0, t = 0.0;
	if (aa > 0.0 && bb > 0.0) {
		float across = aa * bb - ab * ab;
		if (across > 1e-4 * aa * bb) s = clamp((toA * bb - toB * ab) / across, -1.0, 1.0);
		t = clamp((s * ab - toB) / bb, -1.0, 1.0);
		s = clamp((t * ab + toA) / aa, -1.0, 1.0);
	} else if (aa > 0.0)
		s = clamp(toA / aa, -1.0, 1.0);
	else if (bb > 0.0)
		t = clamp(-toB / bb, -1.0, 1.0);

	vec3 between = apart + t * halfB - s * halfA;
	float gap = length(between);
	normal = gap > 1e-5 ? between / gap : vec3(0.0, 1.0, 0.0);
	float radii = radiusA + radiusB;
	uint count = 0u;
	if (aa > 0.0 && bb > 0.0 && ab * ab > 0.95 * aa * bb) {
		// Side by side: one point at each end of the length they share.
		float first = (toA - abs(ab)) / aa, last = (toA + abs(ab)) / aa;
		first = max(first, -1.0);
		last = min(last, 1.0);
		if (last - first > 0.05) {
			for (uint at = 0u; at < 2u; at++) {
				float along = at == 0u ? first : last;
				vec3 core = along * halfA;
				float other = clamp((dot(core, halfB) - toB) / bb, -1.0, 1.0);
				float here = dot(apart + other * halfB - core, normal) - radii;
				points[count++] = vec4(core + normal * (radiusA + 0.5 * here), here);
			}
		}
	}
	if (count == 0u) {
		gap -= radii;
		points[count++] = vec4(s * halfA + normal * (radiusA + 0.5 * gap), gap);
	}
	return count;
}
