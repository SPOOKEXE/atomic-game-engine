#version 450
#extension GL_GOOGLE_include_directive : require

// One slice of far grass into the planes `gbuffer.frag` writes: the ground's own colours, where
// `terrain-turf-depth.frag` left the slice nearest to the eye.
#include "terrain-turf-slice.glsl"
#include "foliage-surface.glsl"

layout(early_fragment_tests) in;

void main() {
	vec3 placeX = dFdx(inPlace), placeY = dFdy(inPlace);
	float width = TurfWidth(placeX, placeY);
	CoverOn(CoverTiles(inPlace).First, inPlace);
	vec2 metres = CoverMetres(inPlace);
	vec3 normal = normalize(inNormal);
	TerrainCovers covers = TurfCovers(normal, placeX, placeY);
	TurfStand stand = TurfStandOf(covers);
	TerrainSurface surface = TerrainCovered(inPlace, normal, covers);
	float share = inAbove / stand.Tall;
	vec3 light = TurfLight(stand, share, TurfTuft(metres, stand.Size, width)) * TurfGrain(stand, metres, width);
	WriteFoliage(
		surface.Colour * light, normal, surface.Roughness, mix(1.0, 0.7 + 0.3 * share, stand.Contrast) * surface.Openness, 0.0, 0.0,
		fract(metres)
	);
	outMaterial.a = TERRAIN_SPECULAR - TERRAIN_SPECULAR * surface.Dullness;
}
