// One pass of the denoiser's blur (R08), the second half of Schied et al.,
// "Spatiotemporal Variance-Guided Filtering": a five by five kernel whose taps
// stand further apart each time it runs. A tap counts for less across an edge in
// the surface, and for less the more its light differs than the noise explains.

#include "camera-rays.glsl"
#include "ray-guide.glsl"
#include "ray-signal.glsl"

layout(local_size_x = 8, local_size_y = 8) in;

layout(set = 0, binding = 0) uniform sampler2D lightImage;
layout(set = 0, binding = 1) uniform sampler2D guideImage;
layout(set = 0, binding = 2) uniform sampler2D momentsImage;
layout(set = 1, binding = 0, RAY_SIGNAL_FORMAT) uniform writeonly image2D light;

layout(set = 2, binding = 0) uniform FilterValues {
	vec4 Eye, Right, Up, Forward;
	ivec4 Size;	 // the traced image, then how far apart the taps are
	// x how many deviations count as noise, y one for reflections, z below zero, or for the sun's
	// shadow how many pixels it blurs at distance one from something as far away
	vec4 Values;
} values;

float Luminance(vec3 colour) {
	return dot(colour, vec3(0.2126, 0.7152, 0.0722));
}

// A surface's place, from the eye or from the middle of what parallel rays start on.
vec3 Place(ivec2 pixel, float distance) {
	vec2 at = (vec2(pixel) + 0.5) / vec2(values.Size.xy) * 2.0 - 1.0;
	return values.Forward.xyz * distance + CameraAcross(values.Right, values.Up, at) * CameraSpread(values.Eye, distance);
}

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, values.Size.xy))) return;
	vec4 kept = texelFetch(lightImage, pixel, 0), centre = UnpackLight(kept), guide = texelFetch(guideImage, pixel, 0);
	int spacing = values.Size.z;
	float shown = ShownRoughness(guide.z);
	// The first pass goes into the history, and what is blurred there frame after frame
	// spreads until corners have lost their shade and edges set into steps. So where many
	// frames are known already it is skipped, and only the passes that are just shown run.
	// A rough reflection keeps it, but not what is seen in a mirror, whose rare bright rays the
	// blur would lose.
	float known = smoothstep(8.0, 16.0, UnpackMoments(texelFetch(momentsImage, pixel, 0)).z);
	bool first = spacing == 1, mirrored = values.Values.y > 0.5, sun = values.Values.z >= 0.0;
	bool rough = mirrored && guide.z >= 0.2 && guide.z < SEEN_IN_MIRROR;
	// The passes after a skipped one stand where it would have.
	if (!first && known > 0.5 && !sun && !rough) spacing /= 2;
	float widest = 1e6;
	// A mirror's picture has edges of its own the surface knows nothing of.
	if (mirrored)
		widest = mix(first ? 1.0 - known : 1.0 + 3.0 * known, 64.0, smoothstep(0.05, 0.6, shown));
	if (sun) {
		// A shadow is as sharp as what casts it is near, and is never blurred more.
		float reached = 0.0, casts = 0.0;
		for (int y = -1; y <= 1; ++y)
			for (int x = -1; x <= 1; ++x) {
				float met = UnpackMoments(texelFetch(momentsImage, clamp(pixel + ivec2(x, y), ivec2(0), values.Size.xy - 1), 0)).w;
				if (met > 0.0) reached += met, casts += 1.0;
			}
		widest = values.Values.z * reached / max(casts, 1.0) / max(CameraSpread(values.Eye, guide.w), 1e-4);
	}
	if (first && known > 0.5 && (!mirrored || guide.z >= SEEN_IN_MIRROR)) widest = 0.0;
	if (guide.w <= 0.0 || float(spacing) > widest) {
		imageStore(light, pixel, kept);
		return;
	}
	vec3 normal = UnfoldNormal(guide.xy), place = Place(pixel, guide.w);
	float off = CameraSlack(values.Eye, values.Up, guide.w, 0.004);

	// The noise, evened out, since one pixel's own guess at it is noisy too.
	float noise = 0.0, noiseWeight = 0.0;
	for (int y = -1; y <= 1; ++y)
		for (int x = -1; x <= 1; ++x) {
			ivec2 at = clamp(pixel + ivec2(x, y), ivec2(0), values.Size.xy - 1);
			if (texelFetch(guideImage, at, 0).w <= 0.0) continue;
			float weight = (x == 0 ? 0.5 : 0.25) * (y == 0 ? 0.5 : 0.25);
			noise += UnpackLight(texelFetch(lightImage, at, 0)).a * weight;
			noiseWeight += weight;
		}
	// A smooth mirror's picture is close to clean, so little of a difference in it is noise.
	float trust = mirrored ? mix(first ? 0.3 : 0.3 + 0.7 * known, 1.0, smoothstep(0.05, 0.4, shown)) : 1.0;
	float slack = trust * values.Values.x * sqrt(noise / max(noiseWeight, 1e-4)) + 1e-4;
	// The guide knows nothing of the edges in a mirror's picture. How far off the things in it are
	// does: a tap counts for less the more that differs than it does from a pixel to the next.
	bool exact = mirrored && SeenByReach(guide.z);
	float reach = 0.0;
	vec2 rises = vec2(0.0);
	if (exact) {
		reach = UnpackMoments(texelFetch(momentsImage, pixel, 0)).w;
		for (int axis = 0; axis < 2; ++axis) {
			ivec2 next = ivec2(1 - axis, axis);
			float low = abs(UnpackMoments(texelFetch(momentsImage, max(pixel - next, ivec2(0)), 0)).w - reach);
			float high = abs(UnpackMoments(texelFetch(momentsImage, min(pixel + next, values.Size.xy - 1), 0)).w - reach);
			// On an edge the side that is still the same thing tells.
			rises[axis] = min(low, high);
		}
	}

	// What each part of a tap's weight is an exponential of, so that one does for all.
	const float DOUBLING = 1.44269504;
	float offs = DOUBLING / off, slacks = DOUBLING / slack, wides = DOUBLING * float(spacing * spacing) / (widest * widest);
	const float kernel[3] = float[3](0.375, 0.25, 0.0625);
	float bright = Luminance(centre.rgb), sharpness = mirrored ? mix(256.0, 32.0, shown) : 48.0;
	vec3 sum = centre.rgb * 0.140625;
	float weights = 0.140625, varies = centre.a * 0.140625 * 0.140625;
	for (int y = -2; y <= 2; ++y)
		for (int x = -2; x <= 2; ++x) {
			if (x == 0 && y == 0) continue;
			ivec2 at = pixel + ivec2(x, y) * spacing;
			if (any(lessThan(at, ivec2(0))) || any(greaterThanEqual(at, values.Size.xy))) continue;
			vec4 other = texelFetch(guideImage, at, 0);
			if (other.w <= 0.0) continue;
			vec4 tap = UnpackLight(texelFetch(lightImage, at, 0));
			float less = -sharpness * log2(max(dot(UnfoldNormal(other.xy), normal), 1e-6));
			// How far the tap stands off the plane this surface lies in.
			less += abs(dot(Place(at, other.w) - place, normal)) * offs;
			less += abs(Luminance(tap.rgb) - bright) * slacks;
			if (mirrored) less += abs(other.z - guide.z) * (16.0 * DOUBLING);
			if (exact) {
				float apart = abs(UnpackMoments(texelFetch(momentsImage, at, 0)).w - reach);
				less += apart * DOUBLING / (dot(rises, abs(vec2(x, y))) * float(spacing) + 0.02 * reach + 1e-4);
			}
			less += float(x * x + y * y) * wides;
			float weight = kernel[abs(x)] * kernel[abs(y)] * exp2(-less);
			sum += tap.rgb * weight;
			varies += tap.a * weight * weight;
			weights += weight;
		}
	imageStore(light, pixel, PackLight(vec4(sum / weights, varies / (weights * weights)), uvec2(pixel)));
}
