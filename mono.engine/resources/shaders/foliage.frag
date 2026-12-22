#version 450
#extension GL_GOOGLE_include_directive : require

// Writes a plant's surface into the planes `gbuffer.frag` writes.
layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec2 inTexCoord;
layout(location = 2) flat in vec3 inTint;
layout(location = 3) flat in uint inFade;

layout(location = 0) out vec4 outAlbedo;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out vec4 outMaterial;
layout(location = 3) out vec4 outEmissive;
layout(location = 4) out uint outObjectId;
layout(location = 5) out uint outSemanticId;
layout(location = 6) out uint outPartId;
layout(location = 7) out vec2 outMeshUv;

#include "foliage-cutout.glsl"

void main() {
	uint steps = inFade & 63u;
	if (inFade != 0u) {
		// Interleaved gradient noise. The two levels of one plant read the same
		// value here, so together they cover every pixel once.
		float noise = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
		bool below = noise * 63.0 < float(steps);
		if (below != ((inFade & 64u) != 0u)) discard;
	}
	vec4 colour = FoliageSample(inTexCoord);
	if (colour.a < material.Surface.y) discard;
	outAlbedo = vec4(colour.rgb * inTint, 1.0);
	outNormal = vec4(normalize(inNormal) * 0.5 + 0.5, 1.0);
	outMaterial = vec4(clamp(material.Surface.x, 0.045, 1.0), 0.0, 1.0, 0.5);
	outEmissive = vec4(0.0);
	outObjectId = 0u;
	outSemanticId = 0u;
	outPartId = 0u;
	outMeshUv = inTexCoord;
}
