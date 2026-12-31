#version 450
#extension GL_GOOGLE_include_directive : require

// `terrain.frag` for a round body whose woods go on past the last tree. Ground without any keeps its own
// program, which pays nothing for them.
layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec3 inPlace;
layout(location = 2) in vec4 inPainted0;
layout(location = 3) in vec4 inPainted1;
layout(location = 4) in vec4 inPainted2;
layout(location = 5) in vec4 inPainted3;
layout(location = 6) in float inShore;

#define CROWN_ROWS_BINDING 5
#include "crown-sky.glsl"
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
#include "foliage-surface.glsl"

void main() {
	TerrainOnBodyOf(inPlace);
	vec3 normal = TerrainRelief(inPlace, normalize(inNormal), dFdx(inPlace), dFdy(inPlace));
	vec4 painted[4] = vec4[4](inPainted0, inPainted1, inPainted2, inPainted3);
	vec3 placeX = dFdx(inPlace), placeY = dFdy(inPlace);
	float width = sqrt(length(placeX) * length(placeY)) * terrainColours.Kind.y;
	vec4 sum = painted[0] + painted[1] + painted[2] + painted[3];
	TerrainTiles tiles = CoverTiles(inPlace);
	CoverOn(tiles.First, inPlace);
	vec2 metres = CoverMetres(inPlace);
	WoodSeen wood = WoodSeenOn(inPlace, metres, normal, min(sum.x + sum.y + sum.z + sum.w, 1.0), inShore, width);
	TerrainSurface surface = TerrainSurface(vec3(0.0), 0.9, normal, 1.0, 0.0, SCATTER_NONE);
	// The layers are the dear part, and nothing shows of them under a closed wood or thick low plants.
	if (wood.Hides < 0.97) {
		terrainGlade = wood.Glade;
		float free = (1.0 - min(sum.x + sum.y + sum.z + sum.w, 1.0)) * smoothstep(-0.5, 1.0, inShore);
		LowSeen low = LowSeenOn(
			inPlace, metres, CoverTo(normalize(inPlace)), CoverTo(normal), CoverTo(terrainWoods.Sun.xyz), wood.Hides, free, width
		);
		if (low.Hides >= 0.97) low.Hides = 1.0;
		low.Normal = CoverBack(low.Normal);
		// Kept as eight numbers through all of the layers these would cost more than the plants do.
		uvec2 kept = LowKept(low);
		if (low.Hides < 1.0) {
			TerrainCovers covers = TerrainCoversAt(inPlace, normal, painted, inShore, placeX, placeY);
			surface = TerrainLaid(inPlace, normal, covers);
			TurfStand stand = TurfStandAt(inPlace, covers.Ids, covers.Weights, TerrainFarShown(inPlace, covers), inShore);
			float grain = TurfGrain(stand, metres, width);
			if (tiles.Share > 0.0) {
				CoverOn(tiles.Second, inPlace);
				grain = mix(grain, TurfGrain(stand, CoverMetres(inPlace), width), tiles.Share);
			}
			surface.Colour *= TurfFloor(stand) * grain;
			CoverOn(tiles.First, inPlace);
		}
		low = LowFrom(kept);
		surface = LowOver(low, surface);
		surface.Normal = normalize(mix(surface.Normal, low.Normal, low.Hides));
	} else
		wood.Hides = 1.0;
	surface = TerrainRivered(
		inPlace, placeX * terrainColours.Kind.y, placeY * terrainColours.Kind.y, WoodOver(wood, surface)
	);
	WriteFoliage(
		surface.Colour, surface.Normal, surface.Roughness, surface.Openness, 0.0, 0.0,
		fract(metres)
	);
	outEmissive.a = PackScatter(surface.Scatter, ScatterNoise(gl_FragCoord.xy));
	outMaterial.a = TERRAIN_SPECULAR - TERRAIN_SPECULAR * surface.Dullness;
}
