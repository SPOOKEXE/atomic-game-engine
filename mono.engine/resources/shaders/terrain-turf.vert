#version 450
#extension GL_GOOGLE_include_directive : require

// One slice of far grass, for `terrain-turf.frag`: the ground's own triangles, lifted.
#include "terrain-chunk.glsl"

// x: metres over the ground.
layout(location = 4) in vec4 inSlice;

layout(location = 0) out vec3 outNormal;
// On the ground under the slice, so that tufts and layers stand upright.
layout(location = 1) out vec3 outPlace;
layout(location = 2) out vec4 outPainted[4];
layout(location = 6) out float outShore;
layout(location = 7) flat out float outAbove;

void main() {
	TerrainVertex vertex = LoadTerrainVertex();
	outNormal = vertex.Normal;
	outPlace = vertex.Place;
	for (int group = 0; group < 4; ++group)
		outPainted[group] = vec4(equal(ivec4(vertex.Material), ivec4(0, 1, 2, 3) + group * 4));
	outShore = vertex.Shore;
	outAbove = inSlice.x;
	gl_Position = terrain.ViewProjection * vec4(vertex.Place + vec3(0.0, inSlice.x, 0.0), 1.0);
}
