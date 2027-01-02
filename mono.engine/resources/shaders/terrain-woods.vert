#version 450
#extension GL_GOOGLE_include_directive : require

// The shell of `terrain-woods.frag`: the ground's own triangles, lifted to the tops of the wood that its
// climate grows. No higher, or a way over a ridge would enter it where the ground has long fallen away.
#include "terrain-chunk.glsl"
#define TERRAIN_UNIFORM_SET 1
#define TERRAIN_SAMPLER_SET 0
#define TERRAIN_RULES 1
#define TERRAIN_CLIMATES 0
#define TERRAIN_WOODS 2
#define TERRAIN_WOODS_TABLE 1
#include "terrain-weights.glsl"
#include "terrain-woods-table.glsl"

// x: the most metres over the ground.
layout(location = 4) in vec4 inSlice;

layout(location = 0) out vec3 outNormal;
// On the ground under the shell.
layout(location = 1) out vec3 outPlace;
// How much of the place somebody painted, dug or heaped up.
layout(location = 2) out float outPainted;
layout(location = 3) out float outShore;
layout(location = 4) out float outAbove;

void main() {
	TerrainVertex vertex = LoadTerrainVertex();
	outNormal = vertex.Normal;
	outPlace = vertex.Place;
	outPainted = vertex.Material != TERRAIN_NATURAL ? 1.0 : 0.0;
	outShore = vertex.Shore;
	// Told by the place alone, so that chunks meet.
	int body = TerrainBodyAt(vertex.Place);
	float height = TerrainHeight(vertex.Place), over = height - TERRAIN_AIR(body).y, of = WoodsOf(body);
	vec3 seek = WoodSeek(max(of, 0.0), TerrainClimateAt(vertex.Place, height, length(vertex.Place) * 0.001), over);
	// Lower to where it is too steep, or the woods behind a bare ridge would hang over it: a tree far off has
	// no stem.
	outAbove = min(WoodPage(seek, 0.0).w * WOOD_TALLEST * WOOD_GIANT, inSlice.x) *
		WoodRoots(TerrainLevel(vertex.Normal, vertex.Place)) * step(0.0, of);
	gl_Position = terrain.ViewProjection * vec4(vertex.Place + TerrainUp(vertex.Place) * outAbove, 1.0);
}
