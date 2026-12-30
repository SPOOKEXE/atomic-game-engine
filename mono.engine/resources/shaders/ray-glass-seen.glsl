// What rays found at the first glass or doorway of a scene pixel, from an image traced small.
//
// No image of the scene's size says where the glass is, as the rasteriser has yet to draw it, so
// its edges are as fine as it was traced.

#include "ray-guide.glsl"

// The traced pixel nearest to a scene pixel.
ivec2 GlassNear(ivec2 pixel, ivec2 scene, int scale) {
	ivec2 traced = (scene + scale - 1) / scale;
	return clamp(ivec2(floor(TracedPosition(vec2(pixel) + 0.5, float(scale)) + 0.5)), ivec2(0), traced - 1);
}

// The light seen at a scene pixel in what the guide `nearest` is of, from the pixels round it
// that show the same. Alpha is one, or zero where there is none.
//
// `plainImage` has what was seen without noise, and in alpha what the light of `lightImage` is to
// be multiplied by, as `PackShare` packs it.
vec4 GlassSeen(
	sampler2D lightImage, sampler2D guideImage, sampler2D plainImage, ivec2 pixel, ivec2 scene, int scale, vec4 nearest
) {
	ivec2 traced = (scene + scale - 1) / scale;
	vec2 position = TracedPosition(vec2(pixel) + 0.5, float(scale)), low = floor(position), part = position - low;
	vec4 sum = vec4(0.0);
	for (int index = 0; index < 4 && nearest.w > 0.0; ++index) {
		ivec2 step = ivec2(index & 1, index >> 1), at = clamp(ivec2(low) + step, ivec2(0), traced - 1);
		vec4 guide = scale == 1 ? nearest : texelFetch(guideImage, at, 0);
		if (guide.w <= 0.0 || abs(guide.w - nearest.w) > 0.05 * nearest.w || IsDoorway(guide) != IsDoorway(nearest)) continue;
		if (dot(UnfoldNormal(guide.xy), UnfoldNormal(nearest.xy)) < 0.8) continue;
		vec2 sides = mix(1.0 - part, part, vec2(step));
		vec4 plain = texelFetch(plainImage, at, 0);
		vec3 seen = plain.rgb + max(texelFetch(lightImage, at, 0).rgb, vec3(0.0)) * UnpackShare(plain.a);
		sum += vec4(seen, 1.0) * max(sides.x * sides.y, 1e-4);
	}
	return sum.a > 0.0 ? vec4(sum.rgb / sum.a, 1.0) : vec4(0.0);
}
