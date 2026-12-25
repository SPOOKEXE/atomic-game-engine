#version 450
#extension GL_GOOGLE_include_directive : require

// The last step of every upscaler: the finished image, sharpened by AMD's RCAS
// (`fidelityfx/ffx_fsr1.h`, MIT) by as much as the node's `sharpness` asks.

#include "temporal-common.glsl"

#define FFX_GPU
#define FFX_GLSL
#include "fidelityfx/ffx_core.h"

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D image;
// The image before it was enlarged, for its alpha.
layout(set = 2, binding = 1) uniform sampler2D drawnImage;

layout(set = 3, binding = 0) uniform Sharpen {
	// x the lobe's strength in 0..1, yz the last pixel.
	vec4 Settings;
	// xy image UV to the drawn part of `drawnImage`.
	vec4 Drawn;
} sharpen;

// The filter is made for display values, so light is squeezed and rooted first.
// The floor keeps its divisions away from zero over black.
#define FSR_RCAS_F
FfxFloat32x4 FsrRcasLoadF(FfxInt32x2 pixel) {
	ivec2 at = clamp(pixel, ivec2(0), ivec2(sharpen.Settings.yz));
	return vec4(sqrt(Compress(texelFetch(image, at, 0).rgb)) * 0.998 + 0.001, 1.0);
}
void FsrRcasInputF(inout FfxFloat32 r, inout FfxFloat32 g, inout FfxFloat32 b) {}
#include "fidelityfx/ffx_fsr1.h"

void main() {
	ivec2 pixel = ivec2(gl_FragCoord.xy);
	float alpha = textureLod(drawnImage, inUv * sharpen.Drawn.xy, 0.0).a;
	if (sharpen.Settings.x <= 0.0) {
		outColour = vec4(texelFetch(image, pixel, 0).rgb, alpha);
		return;
	}
	vec3 colour;
	FsrRcasF(
		colour.r, colour.g, colour.b, uvec2(pixel), uvec4(floatBitsToUint(sharpen.Settings.x), 0u, 0u, 0u)
	);
	colour = clamp((colour - 0.001) / 0.998, vec3(0.0), vec3(1.0));
	outColour = vec4(Expand(colour * colour), alpha);
}
