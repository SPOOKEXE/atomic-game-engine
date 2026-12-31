#version 450
#extension GL_GOOGLE_include_directive : require

// One slice of far grass into the planes `gbuffer.frag` writes: the ground's own colours, where
// `terrain-turf-depth.frag` left the slice nearest to the eye.
#include "terrain-turf-slice.glsl"
#include "foliage-surface.glsl"

layout(early_fragment_tests) in;

void main() {
	TerrainOnBodyOf(inPlace);
	TerrainSurface surface = TurfSurface(normalize(inNormal), dFdx(inPlace), dFdy(inPlace));
	WriteFoliage(
		surface.Colour, surface.Normal, surface.Roughness, surface.Openness, 0.0, 0.0,
		fract(CoverMetres(inPlace))
	);
	outMaterial.a = TERRAIN_SPECULAR - TERRAIN_SPECULAR * surface.Dullness;
}
