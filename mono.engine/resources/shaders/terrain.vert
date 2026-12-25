#version 450
#extension GL_GOOGLE_include_directive : require

// Smooth ground in the G-buffer, for `terrain.frag`.
#include "terrain-chunk.glsl"

layout(location = 0) out vec3 outNormal;
layout(location = 1) out vec3 outPlace;
// One for the layer the vertex is painted with. All zero is ground as it grew.
layout(location = 2) out vec4 outPainted[4];
// Metres from the edge of the nearest river, below zero in it.
layout(location = 6) out float outShore;

void main() {
	TerrainVertex vertex = LoadTerrainVertex();
	outNormal = vertex.Normal;
	outPlace = vertex.Place;
	for (int group = 0; group < 4; ++group)
		outPainted[group] = vec4(equal(ivec4(vertex.Material), ivec4(0, 1, 2, 3) + group * 4));
	outShore = vertex.Shore;
	gl_Position = terrain.ViewProjection * vec4(vertex.Place, 1.0);
}
