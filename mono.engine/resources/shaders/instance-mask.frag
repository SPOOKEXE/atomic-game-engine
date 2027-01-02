#version 450
#extension GL_GOOGLE_include_directive : require

// Marks the pixels a group of instances covers in the instance mask.
//
// Paired with `shadow.vert` or `packed-shadow.vert`, so it takes their outputs
// and keeps `shadow.frag`'s cutoff: a clipped surface marks only what it shows, and
// so does a fading one unless the group asks for all of it.
// `nodes/InstanceMask.cpp` draws each marked row once. `highlight.frag` and
// `decal.frag` read the mask back.

layout(location = 0) in vec3 inWorldPosition;
layout(location = 1) in vec2 inTexCoord;
layout(location = 2) flat in uint inAppearance;
layout(location = 3) flat in float inInstanceAlpha;

layout(set = 2, binding = 0) uniform sampler2D colourMap;

#include "reveal.glsl"
#include "udim.glsl"

// `DrawSlots`' compact shadow block.
layout(set = 3, binding = 0) uniform Shadow {
	// x: submesh base alpha.
	vec4 Material;
	// xyz the flipbook cell; w this draw's UDIM tile, zero for none.
	vec4 Flipbook;
} shadow;

layout(set = 3, binding = 1) uniform Group {
	// x: the group's mark over 255. y: 1 to mark all of a surface that is fading.
	vec4 Mark;
} group;

layout(location = 0) out vec4 outMask;

void main() {
	if (OutsideUdimTile(inTexCoord, shadow.Flipbook.w)) discard;
	if (group.Mark.y < 0.5 && RevealHides(inAppearance)) discard;

	uint alphaMode = inAppearance & 0xFFu;
	if (alphaMode == 1u) {
		vec2 cellUv = fract(inTexCoord) * shadow.Flipbook.x + shadow.Flipbook.yz;
		float alpha = inInstanceAlpha * texture(colourMap, cellUv).a * shadow.Material.x;
		float cutoff = float((inAppearance >> 8u) & 0xFFu) / 255.0;
		if (alpha < cutoff) {
			discard;
		}
	}
	outMask = vec4(group.Mark.x, 0.0, 0.0, 0.0);
}
