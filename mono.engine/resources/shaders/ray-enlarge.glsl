// Light traced small, at a pixel of the scene: the traced pixels around it that
// lie on the same surface, by how near they are.

#include "ray-guide.glsl"

vec4 Enlarged(
	sampler2D lightImage, sampler2D guideImage, ivec2 pixel, ivec2 traced, int scale, vec3 normal, float distance,
	float roughness
) {
	if (scale <= 1) return texelFetch(lightImage, pixel, 0);
	vec2 position = TracedPosition(vec2(pixel) + 0.5, float(scale)), low = floor(position), part = position - low;
	vec4 sum = vec4(0.0), nearest = vec4(0.0);
	float weights = 0.0, best = -1.0;
	for (int index = 0; index < 4; ++index) {
		ivec2 step = ivec2(index & 1, index >> 1);
		ivec2 at = clamp(ivec2(low) + step, ivec2(0), traced - 1);
		vec4 guide = texelFetch(guideImage, at, 0);
		if (guide.w <= 0.0) continue;
		vec4 light = texelFetch(lightImage, at, 0);
		vec2 sides = mix(1.0 - part, part, vec2(step));
		float same = pow(max(dot(UnfoldNormal(guide.xy), normal), 0.0), 16.0) *
			exp(-abs(guide.w - distance) / (0.02 * distance)) * exp(-abs(guide.z - roughness) * 4.0);
		if (same > best) {
			best = same;
			nearest = light;
		}
		float weight = (sides.x * sides.y + 0.01) * same;
		sum += light * weight;
		weights += weight;
	}
	// Between two surfaces none of the traced pixels met, the likest will do.
	return weights > 1e-4 ? sum / weights : nearest;
}
