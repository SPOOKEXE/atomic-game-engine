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
	WaterView Row;
} view;
layout(set = 3, binding = 1) uniform Body {
	WaterBodyRow Row;
} body;

// Metres past its edge that still water wets.
const float WET_REACH = 1.0;

// Metres downstream of a cross-section.
float Past(WaterSection section, vec2 place) {
	return dot(place - section.Centre.xz, vec2(section.Right.y, -section.Right.x));
}

void main() {
	vec2 uv = gl_FragCoord.xy * view.Row.Screen.xy;
	float axial = textureLod(sceneDepth, uv, 0.0).r;
	if (axial >= view.Row.Screen.z * 0.99) discard;
	vec3 world = WorldAtLinearDepth(
		view.Row.InverseViewProjection, view.Row.CameraDepth, LensMiddle(view.Row.ViewProjection), uv, axial
	);
	// Where waves run up a shore, `water-shore-ground.frag` knows what they wet.
	vec2 over = world.xz - body.Row.Shore.Box.xy;
	if (body.Row.Shore.Maps.z > 0.0 && all(greaterThan(over, vec2(0.0))) &&
		all(lessThan(over, body.Row.Shore.Maps.xy * body.Row.Shore.Box.z)))
		discard;
	float surface = body.Row.Place.y, joined = 0.0, beyond;
	if (int(body.Row.Extent.w) == WATER_RIVER) {
		WaterSection a = sections.Row[inPiece], b = sections.Row[inPiece + 1];
		// Half open between the planes of its two cross-sections, which its
		// neighbours share, so no pixel is darkened twice or left out in a bend.
		float into = Past(a, world.xz), left = -Past(b, world.xz);
		if (into < 0.0 || left <= 0.0) discard;
		float share = into / (into + left);
		vec2 across = world.xz - mix(a.Centre.xz, b.Centre.xz, share);
		beyond = length(across) - mix(a.Centre.w, b.Centre.w, share);
		surface = mix(a.Centre.y, b.Centre.y, share);
		// The lake it runs into wets its own shore, and what it wets starts on the
		// line where this stops, so no strip between them is darkened twice.
		joined = WaterNearJoin(body.Row, vec3(world.x, surface, world.z), WET_REACH);
	} else {
		beyond = -WaterEdge(body.Row, WaterToLocal(body.Row, world.xz));
	}
	if (beyond > WET_REACH) discard;
	// The line wanders, as the last wave left it.
	float band = body.Row.Look.w * (0.7 + 0.6 * LookNoise(vec3(world.xz * 1.3, 0.0)));
	float wet = 1.0 - smoothstep(band * 0.55, max(band, 1e-3), world.y - surface);
	wet *= 1.0 - smoothstep(0.4 * WET_REACH, WET_REACH, beyond);
	// What lies well under is dimmed by the water over it, and would be darkened
	// twice where two bodies meet.
	wet *= (1.0 - smoothstep(0.1, 0.9, surface - world.y)) * (1.0 - joined);
	outColour = vec4(vec3(mix(1.0, 0.52, wet)), 1.0);
}
