#version 450
#extension GL_GOOGLE_include_directive : require

// How far a moved surface went since the last frame, as a part of the image,
// right and down. A masked surface keeps `shadow.frag`'s cutoff, so its holes
// keep the motion of what shows through them.

layout(location = 0) in vec4 inCurrent;
layout(location = 1) in vec2 inTexCoord;
layout(location = 2) flat in uint inAppearance;
layout(location = 3) flat in float inInstanceAlpha;
layout(location = 4) in vec4 inPrevious;

layout(set = 2, binding = 0) uniform sampler2D colourMap;

#include "udim.glsl"

// `DrawSlots`' compact shadow block.
layout(set = 3, binding = 0) uniform Shadow {
	// x: submesh base alpha.
	vec4 Material;
	// xyz the flipbook cell; w this draw's UDIM tile, zero for none.
	vec4 Flipbook;
} shadow;

layout(location = 0) out vec2 outVelocity;

void main() {
	if (OutsideUdimTile(inTexCoord, shadow.Flipbook.w)) discard;
	uint alphaMode = inAppearance & 0xFFu;
	if (alphaMode == 1u) {
		vec2 cellUv = fract(inTexCoord) * shadow.Flipbook.x + shadow.Flipbook.yz;
		float alpha = inInstanceAlpha * texture(colourMap, cellUv).a * shadow.Material.x;
		if (alpha < float((inAppearance >> 8u) & 0xFFu) / 255.0) discard;
	}
	vec2 now = inCurrent.xy / inCurrent.w;
	// A point that was behind the eye has no place in the last picture; half an
	// image away reads as off its edge.
	vec2 before = inPrevious.w > 1e-6 ? inPrevious.xy / inPrevious.w : now + 4.0;
	outVelocity = (now - before) * vec2(0.5, -0.5);
}
