#version 450
#extension GL_GOOGLE_include_directive : require

// Writes smooth ground into the planes `gbuffer.frag` writes.
layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec3 inPlace;
layout(location = 2) in vec4 inPainted[4];

#define TERRAIN_RULES 0
#include "terrain-weights.glsl"
#define TERRAIN_COLOURS 1
#include "terrain-plain.glsl"
#include "foliage-surface.glsl"

void main() {
	vec3 normal = normalize(inNormal);
	TerrainSurface surface = TerrainAt(inPlace, normal, inPainted);
	WriteFoliage(
		surface.Colour, normal, surface.Roughness, 1.0, 0.0, fract(inPlace.xz + terrainRules.Anchor.xz)
	);
}
