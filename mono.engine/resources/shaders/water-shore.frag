#version 450
#extension GL_GOOGLE_include_directive : require

// Darkens what the water has just left: solids a little way above the line it
// laps to. Multiplied over the lit scene before the surface is drawn.

#include "projection.glsl"
#include "engine-noise.glsl"
#include "water-common.glsl"

layout(location = 0) flat in int inPiece;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D sceneDepth;
layout(std430, set = 2, binding = 1) readonly buffer Sections {
	WaterSection Row[];
} sections;

layout(set = 3, binding = 0) uniform View {
	WaterView view;
};
layout(set = 3, binding = 1) uniform Body {
	WaterBodyRow body;
};

void main() {
	vec2 uv = gl_FragCoord.xy * view.Screen.xy;
	float axial = textureLod(sceneDepth, uv, 0.0).r;
	if (axial >= view.Screen.z * 0.99) discard;
	vec3 world = WorldAtLinearDepth(view.InverseViewProjection, view.CameraDepth, uv, axial);
	float surface = body.Place.y;
	if (int(body.Extent.w) == WATER_RIVER) {
		WaterSection a = sections.Row[inPiece], b = sections.Row[inPiece + 1];
		vec2 run = b.Centre.xz - a.Centre.xz;
		float share = dot(world.xz - a.Centre.xz, run) / max(dot(run, run), 1e-6);
		// Half open, so two pieces never darken one pixel twice.
		if (share < 0.0 || share >= 1.0) discard;
		if (length(world.xz - a.Centre.xz - run * share) > mix(a.Centre.w, b.Centre.w, share) + 1.0) discard;
		surface = mix(a.Centre.y, b.Centre.y, share);
	} else if (WaterEdge(body, WaterToLocal(body, world.xz)) < -1.0) {
		discard;
	}
	// The line wanders, as the last wave left it.
	float band = body.Look.w * (0.7 + 0.6 * LookNoise(vec3(world.xz * 1.3, 0.0)));
	float wet = 1.0 - smoothstep(band * 0.55, max(band, 1e-3), world.y - surface);
	outColour = vec4(vec3(mix(1.0, 0.52, wet)), 1.0);
}
