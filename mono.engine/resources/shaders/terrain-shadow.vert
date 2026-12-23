#version 450
#extension GL_GOOGLE_include_directive : require

// Smooth ground in a sun map. It slides by the camera's eye, so it casts the
// shape the camera sees.
#include "terrain-chunk.glsl"

void main() {
	gl_Position = terrain.ViewProjection * vec4(LoadTerrainVertex().Place, 1.0);
}
