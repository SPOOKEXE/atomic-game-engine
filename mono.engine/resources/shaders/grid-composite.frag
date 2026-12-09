#version 450
#extension GL_GOOGLE_include_directive : require

// Grid-only transparent composition: preserve the incoming image without a
// preceding copy. The grid is an overlay, so opaque depth is not read.
layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;
layout(set = 2, binding = 0) uniform sampler2D sourceImage;

#include "grid.glsl"

void main() {
	// Integer pixel reads ignore sampler filtering and rounded backing extents.
	const ivec2 pixel = ivec2(gl_FragCoord.xy);
	const vec4 source = texelFetch(sourceImage, pixel, 0);
	outColour = source;
	vec4 colour;
	if (!EvaluateGroundGrid(inUv, colour)) return;
	const float remaining = 1.0 - colour.a;
	outColour = vec4(colour.rgb * colour.a + source.rgb * remaining,
		colour.a + source.a * remaining);
}
