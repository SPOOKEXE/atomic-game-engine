#version 450
#extension GL_GOOGLE_include_directive : require

// A covered pixel of a plant's view. The species' roughness and the light its
// leaves let through are multiplied in where it is drawn.
layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec2 inTexCoord;
layout(location = 2) in vec4 inPaint;
layout(location = 3) in float inLeaf;

#include "foliage-cutout.glsl"
#include "impostor-planes.glsl"

void main() {
	vec4 colour = FoliageSample(inTexCoord);
	if (colour.a < material.Surface.y) discard;
	colour.rgb *= inPaint.rgb;
	WriteImpostor(
		colour.rgb,
		FoliageSide(inNormal),
		gl_FragCoord.z,
		vec4(inLeaf * ImpostorLight(colour.rgb), inLeaf, inPaint.a, inLeaf)
	);
}
