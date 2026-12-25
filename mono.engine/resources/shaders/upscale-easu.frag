#version 450
#extension GL_GOOGLE_include_directive : require

// One frame enlarged along its edges by AMD's EASU (`fidelityfx/ffx_fsr1.h`,
// MIT). It has no history, so what the drawn image missed stays missing.

#include "temporal-common.glsl"

#define FFX_GPU
#define FFX_GLSL
#include "fidelityfx/ffx_core.h"

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D image;

layout(set = 3, binding = 0) uniform Enlarge {
	// xy the drawn size, zw the output size.
	vec4 Size;
} enlarge;

// Four neighbours of one channel. The filter wants display values, so light is
// squeezed and rooted, and that has to happen to whole colours.
mat4x3 Four(vec2 position) {
	ivec2 corner = ivec2(floor(position * enlarge.Size.xy - 0.5));
	ivec2 last = ivec2(enlarge.Size.xy) - 1;
	mat4x3 four;
	const ivec2 GATHER[4] = ivec2[4](ivec2(0, 1), ivec2(1, 1), ivec2(1, 0), ivec2(0, 0));
	for (int tap = 0; tap < 4; ++tap)
		four[tap] = sqrt(Compress(texelFetch(image, clamp(corner + GATHER[tap], ivec2(0), last), 0).rgb));
	return four;
}

#define FFX_FSR_EASU_FLOAT
FfxFloat32x4 FsrEasuRF(FfxFloat32x2 p) {
	mat4x3 four = Four(p);
	return vec4(four[0].r, four[1].r, four[2].r, four[3].r);
}
FfxFloat32x4 FsrEasuGF(FfxFloat32x2 p) {
	mat4x3 four = Four(p);
	return vec4(four[0].g, four[1].g, four[2].g, four[3].g);
}
FfxFloat32x4 FsrEasuBF(FfxFloat32x2 p) {
	mat4x3 four = Four(p);
	return vec4(four[0].b, four[1].b, four[2].b, four[3].b);
}
#include "fidelityfx/ffx_fsr1.h"

void main() {
	uvec4 con0, con1, con2, con3;
	ffxFsrPopulateEasuConstants(
		con0,
		con1,
		con2,
		con3,
		enlarge.Size.x,
		enlarge.Size.y,
		enlarge.Size.x,
		enlarge.Size.y,
		enlarge.Size.z,
		enlarge.Size.w
	);
	vec3 colour;
	ffxFsrEasuFloat(colour, uvec2(gl_FragCoord.xy), con0, con1, con2, con3);
	outColour = vec4(Expand(colour * colour), 1.0);
}
