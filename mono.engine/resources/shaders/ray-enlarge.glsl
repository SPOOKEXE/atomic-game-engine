// Light traced small, at a pixel of the scene: the traced pixels around it that
// lie on the same surface, by how near they are. `slack` is how far apart in depth they
// may be.

#include "ray-guide.glsl"

// Light as it was denoised, or with `split` that of a mirror, whose picture without noise is
// in `plainImage`, as `ray-lighting.glsl` leaves it.
vec4 TracedLight(sampler2D lightImage, sampler2D plainImage, bool split, ivec2 at) {
	vec4 light = texelFetch(lightImage, at, 0);
	if (!split) return light;
	vec4 plain = texelFetch(plainImage, at, 0);
	return vec4(plain.rgb + max(light.rgb, vec3(0.0)) * UnpackShare(plain.a), light.a);
}

vec4 EnlargedOf(
	sampler2D lightImage, sampler2D plainImage, bool split, sampler2D guideImage, ivec2 pixel, ivec2 traced, int scale, vec3 normal, float distance,
	float slack, float roughness
) {
	if (scale <= 1) return TracedLight(lightImage, plainImage, split, pixel);
	vec2 position = TracedPosition(vec2(pixel) + 0.5, float(scale)), low = floor(position), part = position - low;
	vec4 sum = vec4(0.0), nearest = vec4(0.0);
	float weights = 0.0, best = -1.0;
	// Where none of the four lies on this surface, one of the ring around them may.
	for (int index = 0; index < 16 && (index < 4 || weights <= 1e-4); ++index) {
		const ivec2 ring[12] = ivec2[12](
			ivec2(-1, 0), ivec2(-1, 1), ivec2(2, 0), ivec2(2, 1), ivec2(0, -1), ivec2(1, -1), ivec2(0, 2), ivec2(1, 2),
			ivec2(-1, -1), ivec2(2, -1), ivec2(-1, 2), ivec2(2, 2)
		);
		ivec2 step = index < 4 ? ivec2(index & 1, index >> 1) : ring[index - 4];
		ivec2 at = clamp(ivec2(low) + step, ivec2(0), traced - 1);
		vec4 guide = texelFetch(guideImage, at, 0);
		if (guide.w <= 0.0) continue;
		vec4 light = TracedLight(lightImage, plainImage, split, at);
		vec2 sides = mix(1.0 - part, part, vec2(step));
		float same = pow(max(dot(UnfoldNormal(guide.xy), normal), 0.0), 16.0) *
			exp(-abs(guide.w - distance) / slack) * exp(-abs(SkinRoughness(guide.z) - roughness) * 4.0);
		if (same > best) {
			best = same;
			nearest = light;
		}
		float weight = (max(sides.x * sides.y, 0.0) + 0.01) * same;
		if (index >= 4 && same < 0.1) continue;
		sum += light * weight;
		weights += weight;
	}
	// Between two surfaces none of the traced pixels met, the likest will do.
	return weights > 1e-4 ? sum / weights : nearest;
}

vec4 Enlarged(
	sampler2D lightImage, sampler2D guideImage, ivec2 pixel, ivec2 traced, int scale, vec3 normal, float distance,
	float slack, float roughness
) {
	return EnlargedOf(lightImage, lightImage, false, guideImage, pixel, traced, scale, normal, distance, slack, roughness);
}
