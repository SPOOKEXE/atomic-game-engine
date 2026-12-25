#version 450
#extension GL_GOOGLE_include_directive : require

// The depth of the scene for a game's own `raster` or `dispatch` shader. See
// `ViewRecording::AuthorDepth`.
#include "scene-depth.glsl"

layout(location = 0) out vec4 outDepth;

layout(set = 2, binding = 0) uniform sampler2D depthImage;

void main() {
	outDepth = vec4(DepthFromNear(texelFetch(depthImage, ivec2(gl_FragCoord.xy), 0).r), 0.0, 0.0, 1.0);
}
