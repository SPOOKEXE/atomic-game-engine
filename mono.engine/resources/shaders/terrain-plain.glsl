// Smooth ground in flat colours: each layer's own, joined by `TerrainWeightsWide`.
//
// Include after `terrain-weights.glsl`, with TERRAIN_COLOURS a uniform binding of
// the fragment stage. The anchor of the weights is the eye.
layout(set = 3, binding = TERRAIN_COLOURS) uniform TerrainColours {
	// rgb the colour, a the roughness.
	vec4 Rows[16];
} terrainColours;

struct TerrainSurface {
	vec3 Colour;
	float Roughness;
};

TerrainSurface TerrainAt(vec3 place, vec3 normal, vec4 painted[4]) {
	float width = max(length(dFdx(place)), length(dFdy(place)));
	uvec4 ids;
	vec4 weights;
	uint farId;
	float farShare;
	TerrainWeightsWide(place, normal, painted, width, ids, weights, farId, farShare);
	weights /= weights.x + weights.y + weights.z + weights.w;
	vec4 ground = vec4(0.0);
	for (int rank = 0; rank < 4; ++rank)
		ground += terrainColours.Rows[ids[rank]] * weights[rank];
	// Patches some metres, some tens and some hundreds of metres wide, so a slope of
	// one layer is not one flat sheet.
	vec2 wrapped = place.xz + terrainRules.Anchor.xz;
	float patches = TerrainNoise(wrapped, 8.0, width) * 0.35 + TerrainNoise(wrapped, 64.0, width) * 0.65;
	float wide = TerrainNoise(wrapped, 512.0, width);
	ground.rgb *= mix(0.78, 1.2, patches) * mix(vec3(1.08, 1.0, 0.86), vec3(0.92, 1.0, 1.02), wide);
	if (farShare > 0.0) {
		float start = terrainRules.Rows[farId].Height.w;
		float share = farShare * smoothstep(start * 0.75, start * 1.25, length(place));
		vec4 far = terrainColours.Rows[farId];
		far.rgb *= mix(0.7, 1.25, TerrainNoise(wrapped, 16.0, width) * 0.5 + TerrainNoise(wrapped, 128.0, width) * 0.5);
		ground = mix(ground, far, share);
	}
	return TerrainSurface(ground.rgb, ground.a);
}
