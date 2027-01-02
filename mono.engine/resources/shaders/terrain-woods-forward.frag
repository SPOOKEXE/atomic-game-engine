#version 450
#extension GL_GOOGLE_include_directive : require

// `terrain-woods.frag` for the pictures that have no G-buffer: the crowns of a far wood in a mirror or through
// a doorway or a wormhole, lit as the plants of the picture are.
#define TERRAIN_RULES 0
#define TERRAIN_CLIMATES 4
#define TERRAIN_WOODS_WITHIN
#define TERRAIN_WOODS_TABLE 7
#include "terrain-weights.glsl"
#define TERRAIN_COLOURS 1
#define TERRAIN_TURF_WITHIN
#define TERRAIN_MAPS 1
#define CROWN_ROWS_BINDING 8
#include "crown-sky.glsl"
#define TERRAIN_RIVERS 9
#include "terrain-cover.glsl"
#include "terrain-woods-shell.glsl"
layout(set = 2, binding = 0) uniform sampler2D shadowImage;
#define PORTAL_BEAM_SAMPLER_SET 2
#define PORTAL_BEAM_SAMPLER_BINDING 5
#define PORTAL_BEAM_UNIFORM_SET 3
#define PORTAL_BEAM_UNIFORM_BINDING 3
#define WEATHER_SHADOW_SAMPLER_BINDING 6
#define PICTURE_LIGHT_BINDING 2
#include "plant-picture.glsl"

void main() {
	// A picture draws both sides of a triangle, since a mirror swaps them. The far side of a brow is none to look into.
	if (gl_FrontFacing != (terrainWoods.Deep.w > 0.0)) discard;
	WoodShell crown = WoodShellSeen();
	ShowPlant(
		inPlace + pass.Ground.xyz, crown.Colour, normalize(crown.Normal), 0.75, min(crown.Light, 1.0),
		1.0 - clamp(crown.Light, 0.0, 1.0), 0.7
	);
	if (pass.Ground.w > 0.5) outColour.rgb = PictureToned(outColour.rgb);
}
