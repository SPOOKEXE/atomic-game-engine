#version 450
#extension GL_GOOGLE_include_directive : require

// One slice of far grass, for `terrain-turf.frag`: the ground's own triangles, lifted.
#include "terrain-chunk.glsl"
#include "engine-round.glsl"

// x: metres over the ground.
layout(location = 4) in vec4 inSlice;

layout(location = 0) out vec3 outNormal;
// On the ground under the slice, so that tufts and layers stand upright.
layout(location = 1) out vec3 outPlace;
layout(location = 2) out vec4 outPainted0;
layout(location = 3) out vec4 outPainted1;
layout(location = 4) out vec4 outPainted2;
layout(location = 5) out vec4 outPainted3;
layout(location = 6) out float outShore;
layout(location = 7) flat out float outAbove;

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
	outAbove = inSlice.x;
	vec3 up = terrain.Round.w <= 0.0 ? vec3(0.0, 1.0, 0.0) : UpBeside(terrain.Round.xyz, terrain.Round.w, vertex.Place);
	gl_Position = terrain.ViewProjection * vec4(vertex.Place + up * inSlice.x, 1.0);
}
