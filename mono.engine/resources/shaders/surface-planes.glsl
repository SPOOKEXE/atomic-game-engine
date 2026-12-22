// What a deferred pass reads out of the surface planes that the alpha of the
// normal plane decides. It has two bits:
//   0, 1/3  no material: the emissive plane holds the finished colour
//   2/3     a leaf: the material plane's second channel is the share of light
//           that passes through it from behind, and it is no metal
//   1       everything else: that channel is metalness

bool SurfaceLetsThrough(float normalAlpha) {
	return normalAlpha > 0.5 && normalAlpha < 0.85;
}

float SurfaceMetalness(float normalAlpha, float channel) {
	return SurfaceLetsThrough(normalAlpha) ? 0.0 : clamp(channel, 0.0, 1.0);
}

// Light from `toLight` that comes out of a leaf's far side, as a share of its
// colour: some whichever way it is seen, more when it is seen against the light.
float SurfaceTransmission(float normalAlpha, float channel, vec3 normal, vec3 toEye, vec3 toLight) {
	if (!SurfaceLetsThrough(normalAlpha)) return 0.0;
	float against = pow(max(dot(-toEye, toLight), 0.0), 4.0);
	return channel * (0.65 * max(-dot(normal, toLight), 0.0) + 0.45 * against);
}
