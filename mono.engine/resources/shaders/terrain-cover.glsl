// What covers smooth ground: the materials and colours of its layers, joined by
// `TerrainWeightsWide`.
//
// Include after `terrain-weights.glsl`, with TERRAIN_COLOURS a uniform binding of
// the fragment stage and TERRAIN_MAPS the first of two of its samplers. The anchor
// of the weights and of the maps is the eye.
layout(set = 2, binding = TERRAIN_MAPS) uniform sampler2DArray terrainColourMaps;
layout(set = 2, binding = TERRAIN_MAPS + 1) uniform sampler2DArray terrainReliefMaps;

layout(set = 3, binding = TERRAIN_COLOURS) uniform TerrainColours {
	// rgb the colour, a the roughness.
	vec4 Rows[16];
	// xyz: the eye in repeats of the layer's maps, as `GroundRow` wants it. w: metres
	// one copy covers.
	vec4 Places[16];
	// xyz: the wraps the eye lies further, as `GroundWrapsOf` gives them.
	vec4 Wraps[16];
	// x: whether any layer has maps. Without them the arrays hold nothing.
	vec4 Kind;
} terrainColours;

#define GROUND_COLOURS terrainColourMaps
#define GROUND_RELIEFS terrainReliefMaps
#define GROUND_WIDE
#include "engine-ground.glsl"

GroundRow GroundRowOf(uint id) {
	return GroundRow(terrainColours.Rows[id].rgb, terrainColours.Places[id].w, terrainColours.Places[id].xyz);
}

vec3 GroundWrapsOf(uint id) {
	return terrainColours.Wraps[id].xyz;
}

struct TerrainSurface {
	vec3 Colour;
	float Roughness;
	vec3 Normal;
	// How much of the sky it sees.
	float Openness;
};

TerrainSurface TerrainAt(vec3 place, vec3 normal, vec4 painted[4]) {
	vec3 placeX = dFdx(place), placeY = dFdy(place);
	float width = max(length(placeX), length(placeY));
	uvec4 ids;
	vec4 weights;
	uint farId;
	float farShare;
	TerrainWeightsWide(place, normal, painted, width, ids, weights, farId, farShare);
	bool mapped = terrainColours.Kind.x > 0.5;
	TerrainSurface surface = TerrainSurface(vec3(0.0), 0.0, normal, 1.0);
	if (mapped) {
		GroundSample ground = GroundMaterial(place, placeX, placeY, normal, ids, weights);
		surface = TerrainSurface(ground.Albedo, ground.Roughness, ground.Normal, ground.Occlusion);
	} else {
		weights /= weights.x + weights.y + weights.z + weights.w;
		for (int rank = 0; rank < 4; ++rank) {
			surface.Colour += terrainColours.Rows[ids[rank]].rgb * weights[rank];
			surface.Roughness += terrainColours.Rows[ids[rank]].a * weights[rank];
		}
	}
	// Patches some metres, some tens and some hundreds of metres wide, so a slope of
	// one layer is not one flat sheet.
	vec2 wrapped = place.xz + terrainRules.Anchor.xz;
	float patches = TerrainNoise(wrapped, 8.0, width) * 0.35 + TerrainNoise(wrapped, 64.0, width) * 0.65;
	float wide = TerrainNoise(wrapped, 512.0, width);
	surface.Colour *= mix(0.78, 1.2, patches) * mix(vec3(1.08, 1.0, 0.86), vec3(0.92, 1.0, 1.02), wide);
	if (farShare > 0.0) {
		float start = terrainRules.Rows[farId].Height.w;
		float share = farShare * smoothstep(start * 0.75, start * 1.25, length(place));
		vec4 far = terrainColours.Rows[farId];
		// Too far off for a map to show more than its middle.
		if (mapped) {
			far.rgb *= textureLod(terrainColourMaps, vec3(0.5, 0.5, farId), 100.0).rgb;
			far.a = textureLod(terrainReliefMaps, vec3(0.5, 0.5, farId), 100.0).b;
		}
		far.rgb *= mix(0.7, 1.25, TerrainNoise(wrapped, 16.0, width) * 0.5 + TerrainNoise(wrapped, 128.0, width) * 0.5);
		surface.Colour = mix(surface.Colour, far.rgb, share);
		surface.Roughness = mix(surface.Roughness, far.a, share);
		surface.Normal = normalize(mix(surface.Normal, normal, share));
		surface.Openness = mix(surface.Openness, 1.0, share);
	}
	return surface;
}
