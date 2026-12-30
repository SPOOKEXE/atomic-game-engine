// What the clouds of a planet leave of the sun, from the map that `planet-cloud-shadow.comp` makes.
#ifndef PLANET_CLOUD_SHADE_GLSL
#define PLANET_CLOUD_SHADE_GLSL

// @param regions  Of each cascade xy its middle across the sunlight from the planet's, z half its width and
//                 w the height that one of the four depths is over.
// @param controls x how dark, z the height of the lid, w less than none for each cascade.
// @param across   Where the place lies from the planet's middle, along the axes of the map.
// @param height   Metres over the zero height.
float PlanetCloudShade(sampler2D map, vec4 regions[4], vec4 controls, vec2 across, float height) {
	if (height >= controls.z || controls.x <= 0.0) return 1.0;
	int cascades = int(-controls.w);
	float texel = float(cascades) / float(textureSize(map, 0).y);
	vec4 depths = vec4(0.0);
	float left = 1.0;
	for (int cascade = 0; cascade < cascades && left > 0.0; ++cascade) {
		vec4 region = regions[cascade];
		vec2 local = (across - region.xy) / (2.0 * region.z) + 0.5;
		vec2 within = min(local, 1.0 - local);
		float edge = min(within.x, within.y);
		if (edge <= 0.0) continue;
		float part = left * (cascade + 1 < cascades ? smoothstep(0.0, 0.12, edge) : 1.0);
		vec2 kept = clamp(local, vec2(0.5 * texel), vec2(1.0 - 0.5 * texel));
		depths += part * textureLod(map, vec2(kept.x, (float(cascade) + kept.y) / float(cascades)), 0.0);
		left -= part;
	}
	vec4 levels = vec4(regions[0].w, regions[1].w, regions[2].w, regions[3].w);
	float depth = height <= levels.x ? depths.x
		: height <= levels.y ? mix(depths.x, depths.y, (height - levels.x) / (levels.y - levels.x))
		: height <= levels.z ? mix(depths.y, depths.z, (height - levels.y) / (levels.z - levels.y))
		: height <= levels.w ? mix(depths.z, depths.w, (height - levels.z) / (levels.w - levels.z))
		: mix(depths.w, 0.0, (height - levels.w) / (controls.z - levels.w));
	return mix(1.0, exp(-depth), controls.x);
}

#endif
