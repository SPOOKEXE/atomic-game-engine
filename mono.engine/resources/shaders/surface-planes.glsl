// What a deferred pass reads out of the surface planes that the alpha of the
// normal plane decides. It has two bits:
//   0, 1/3  no material: the emissive plane holds the finished colour
//   2/3     a leaf: the material plane's second channel is the share of light
//           that passes through it from behind, and it is no metal. The fourth
//           is half the share of the sun the rest of its plant leaves for it
//   1       everything else: that channel is metalness

#ifndef SURFACE_PLANES_GLSL
#define SURFACE_PLANES_GLSL

bool SurfaceLetsThrough(float normalAlpha) {
	return normalAlpha > 0.5 && normalAlpha < 0.85;
}

// How opaque a pixel with a finished colour is: one with no material normal. A whole program
// draws it with no planes at all, not even an albedo, and covers it.
float SurfaceFinishedAlpha(float normalAlpha, float albedoAlpha) {
	return normalAlpha < 1.0 / 6.0 ? 1.0 : albedoAlpha;
}

// One for a leaf that light passes through, and not for the bark or the cactus that only
// stands in shade.
float SurfaceThinLeaf(float normalAlpha, float channel) {
	return SurfaceLetsThrough(normalAlpha) && channel > 0.0 ? 1.0 : 0.0;
}

float SurfaceMetalness(float normalAlpha, float channel) {
	return SurfaceLetsThrough(normalAlpha) ? 0.0 : clamp(channel, 0.0, 1.0);
}

// The whole sun in a leaf's fourth channel. A half falls between two steps of eight
// bits, and this is the lower.
const float SURFACE_SUN_WHOLE = 127.0 / 255.0;

// What the fourth channel of everything else says: how strong a reflection is.
float SurfaceSpecular(float normalAlpha, float channel) {
	return SurfaceLetsThrough(normalAlpha) ? max(channel, SURFACE_SUN_WHOLE) : clamp(channel, 0.0, 1.0);
}

// How much of the sun a leaf's own plant leaves for it.
float SurfaceSunlit(float normalAlpha, float channel) {
	return SurfaceLetsThrough(normalAlpha) ? min(channel / SURFACE_SUN_WHOLE, 1.0) : 1.0;
}

// Light from `toLight` that comes out of a leaf's far side, as a share of its
// colour: some whichever way it is seen, more when it is seen against the light.
float SurfaceTransmission(float normalAlpha, float channel, vec3 normal, vec3 toEye, vec3 toLight) {
	if (!SurfaceLetsThrough(normalAlpha)) return 0.0;
	float against = pow(max(dot(-toEye, toLight), 0.0), 4.0);
	return channel * (0.65 * max(-dot(normal, toLight), 0.0) + 0.45 * against);
}

#endif
