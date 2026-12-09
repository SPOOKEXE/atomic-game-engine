#version 450
#extension GL_GOOGLE_include_directive : require

// Writes one highlight's index into the highlight mask.
//
// Paired with `shadow.vert` or `packed-shadow.vert`, so it takes their outputs
// and keeps `shadow.frag`'s cutoff: a clipped surface marks only what it shows.
// `nodes/HighlightNodes.cpp` draws every covered row once per highlight and
// `highlight.frag` reads the mask back.

layout(location = 0) in vec3 inWorldPosition;
layout(location = 1) in vec2 inTexCoord;
layout(location = 2) flat in uint inAppearance;
layout(location = 3) flat in float inInstanceAlpha;

layout(set = 2, binding = 0) uniform sampler2D colourMap;

#include "udim.glsl"

// `DrawSlots`' compact shadow block.
layout(set = 3, binding = 0) uniform Shadow {
	// x: submesh base alpha.
	vec4 Material;
	// xyz the flipbook cell; w this draw's UDIM tile, zero for none.
	vec4 Flipbook;
} shadow;

layout(set = 3, binding = 1) uniform Highlight {
	// x: the highlight's index plus one, over 255.
	vec4 Mask;
} highlight;

layout(location = 0) out vec4 outMask;

void main() {
	if (OutsideUdimTile(inTexCoord, shadow.Flipbook.w)) discard;

	uint alphaMode = inAppearance & 0xFFu;
	if (alphaMode == 1u) {
		vec2 cellUv = fract(inTexCoord) * shadow.Flipbook.x + shadow.Flipbook.yz;
		float alpha = inInstanceAlpha * texture(colourMap, cellUv).a * shadow.Material.x;
		float cutoff = float((inAppearance >> 8u) & 0xFFu) / 255.0;
		if (alpha < cutoff) {
			discard;
		}
	}
	outMask = vec4(highlight.Mask.x, 0.0, 0.0, 0.0);
}
