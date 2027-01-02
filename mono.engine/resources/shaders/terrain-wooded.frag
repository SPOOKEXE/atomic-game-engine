#version 450
#extension GL_GOOGLE_include_directive : require

// `terrain.frag` for a round body whose woods go on past the last tree. Ground without any keeps its own
// program, which pays nothing for them.
#define CROWN_ROWS_BINDING 5
#include "crown-sky.glsl"
#define TERRAIN_ONLY_ROUND
#define GROUND_SMALL
#define TERRAIN_RULES 0
#define TERRAIN_CLIMATES 3
#define TERRAIN_WOODS 3
#define TERRAIN_WOODS_TABLE 4
#include "terrain-weights.glsl"
#define TERRAIN_COLOURS 1
#define TERRAIN_MAPS 0
#define TERRAIN_RIVERS 6
#include "terrain-cover.glsl"
#define TERRAIN_TURF 2
#include "terrain-turf.glsl"
#include "terrain-wooded-ground.glsl"
#include "foliage-surface.glsl"

void main() {
	vec2 metres;
	TerrainSurface surface = WoodedGround(metres);
	WriteFoliage(
		surface.Colour, surface.Normal, surface.Roughness, surface.Openness, 0.0, 0.0,
		fract(metres)
	);
	outEmissive.a = PackScatter(surface.Scatter, ScatterNoise(gl_FragCoord.xy));
	outMaterial.a = TERRAIN_SPECULAR - TERRAIN_SPECULAR * surface.Dullness;
}
