#version 450
#extension GL_GOOGLE_include_directive : require

// Smooth ground in the G-buffer, for `terrain.frag`.
#include "terrain-chunk.glsl"

layout(location = 0) out vec3 outNormal;
layout(location = 1) out vec3 outPlace;
// One for the layer the vertex is painted with. All zero is ground as it grew.
layout(location = 2) out vec4 outPainted0;
layout(location = 3) out vec4 outPainted1;
layout(location = 4) out vec4 outPainted2;
layout(location = 5) out vec4 outPainted3;
// Metres from the edge of the nearest river, below zero in it.
layout(location = 6) out float outShore;
// How much of the place was dug or heaped up. Only ground with woods asks.
layout(location = 7) out float outMoved;

void main() {
	TerrainVertex vertex = LoadTerrainVertex();
	outNormal = vertex.Normal;
	outPlace = vertex.Place;
	ivec4 layer = ivec4(vertex.Material);
	outPainted0 = vec4(equal(layer, ivec4(0, 1, 2, 3)));
	outPainted1 = vec4(equal(layer, ivec4(4, 5, 6, 7)));
	outPainted2 = vec4(equal(layer, ivec4(8, 9, 10, 11)));
	outPainted3 = vec4(equal(layer, ivec4(12, 13, 14, 15)));
	outShore = vertex.Shore;
	outMoved = vertex.Material == TERRAIN_MOVED ? 1.0 : 0.0;
	gl_Position = terrain.ViewProjection * vec4(vertex.Place, 1.0);
}
