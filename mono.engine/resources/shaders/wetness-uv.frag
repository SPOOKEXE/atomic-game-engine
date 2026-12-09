#version 450
#extension GL_GOOGLE_include_directive : require

// What one texel of a `SurfaceWetness` receives this frame: how much rain
// reaches it (the rain map's visibility over its facing), and the strongest
// splash and wipe over it. Coverage in alpha tells the update which texels the
// mesh reaches; `wetness-update.comp` steps the state from these.

#include "rain-common.glsl"

layout(location = 0) in vec3 inWorldPosition;
layout(location = 1) in vec3 inNormal;

layout(location = 0) out vec4 outInputs;

layout(set = 2, binding = 0) uniform sampler2D rainExposureImage;

#define WETNESS_STROKES 16

layout(set = 3, binding = 0) uniform Inputs {
	// The rain map's rows and state, as `Lighting` holds them.
	vec4 RainMapX;
	vec4 RainMapY;
	vec4 RainMapZ;
	vec4 Rain;
	vec4 RainState;
	// Per stroke: the centre and radius, then the amount and kind (0 splash, 1 wipe).
	vec4 Strokes[WETNESS_STROKES * 2];
	// x the stroke count.
	uvec4 Count;
} inputs;

void main() {
	vec3 normal = normalize(inNormal);
	float visible = 1.0;
	if (inputs.RainState.z > 0.0) {
		vec3 coordinate = RainMapCoordinate(inputs.RainMapX, inputs.RainMapY, inputs.RainMapZ, inWorldPosition + normal * 0.03);
		visible = RainMapOpen(rainExposureImage, coordinate, inputs.RainState.z, 0.05 * inputs.RainState.w);
	}
	float exposure = visible * RainFacing(normal, inputs.Rain.xyz);
	float splash = 0.0, wipe = 0.0;
	for (uint index = 0u; index < min(inputs.Count.x, uint(WETNESS_STROKES)); index++) {
		vec4 placed = inputs.Strokes[index * 2u];
		vec4 kind = inputs.Strokes[index * 2u + 1u];
		// `scene::StrokeWeight`.
		float weight = 1.0 - smoothstep(0.5 * placed.w, placed.w, distance(inWorldPosition, placed.xyz));
		if (kind.y < 0.5)
			splash = max(splash, kind.x * weight);
		else
			wipe = max(wipe, weight);
	}
	outInputs = vec4(exposure, splash, wipe, 1.0);
}
