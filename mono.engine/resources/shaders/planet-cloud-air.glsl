// The shadows of a planet's clouds in the air under them: without these the haze before dark ground is as
// bright as before lit ground, and from high up a shadow is a pale blue spot.
//
// Include after `engine-air.glsl` with AIR_CLOUDED defined, and after `weather-shadow-lighting.glsl`.
#ifndef PLANET_CLOUD_AIR_GLSL
#define PLANET_CLOUD_AIR_GLSL

float AirClouded(vec3 way, vec2 along, vec2 heights) {
	if (weatherShadow.Controls.w >= 0.0) return 1.0;
	// Most clouds are thickest a little over their base. Only the air under that counts as shaded, and a
	// step that is partly over it by how much of its air lies below.
	float roof = weatherShadow.Regions[1].w;
	bool climbs = heights.x < heights.y;
	float low = climbs ? heights.x : heights.y, high = climbs ? heights.y : heights.x;
	if (low >= roof) return 1.0;
	float under = 1.0, share = 1.0;
	if (high > roof) {
		under = (roof - low) / (high - low);
		share = (1.0 - exp((low - roof) * AIR_THIN.x)) / (1.0 - exp((low - high) * AIR_THIN.x));
	}
	float at = climbs ? mix(along.x, along.y, 0.5 * under) : mix(along.y, along.x, 0.5 * under);
	return 1.0 - share * (1.0 - PlanetCloudShadow(PLACE_EYE.xyz + way * at));
}

#endif
