#version 450
#extension GL_GOOGLE_include_directive : require

// The crowns of a wood too far off for trees: a shell over the ground, in which each pixel looks for
// the crown it meets first. Where there is none, the ground shows.
#define TERRAIN_RULES 0
#define TERRAIN_CLIMATES 3
#define TERRAIN_WOODS 2
#define TERRAIN_WOODS_TABLE 4
#include "terrain-weights.glsl"
#define TERRAIN_COLOURS 1
#define TERRAIN_MAPS 0
#define CROWN_ROWS_BINDING 5
#include "crown-sky.glsl"
#define TERRAIN_RIVERS 6
#include "terrain-cover.glsl"
#include "terrain-woods-shell.glsl"
#include "foliage-surface.glsl"

void main() {
	WoodShell crown = WoodShellSeen();
	WriteFoliage(
		crown.Colour, crown.Normal, 0.75, min(crown.Light, 1.0), 1.0 - clamp(crown.Light, 0.0, 1.0), 0.7, vec2(0.0)
	);
}
