// What the `cloth-*.comp` kernels share: every device cloth sheet in one set of
// buffers, and the rows of the steps a frame takes.
//
// The arithmetic is `deform::ParticleSystem`'s XPBD substep of one pass for cloth
// that meets fixed shapes. Two things differ: links are solved a colour at a
// time, not in the order they were built, and a shape's turn between a step's two ends is a
// normalised blend. Paired with `ClothStage.cpp`.

#ifndef CLOTH_COMMON_GLSL
#define CLOTH_COMMON_GLSL

#define NONE 0xffffffffu
#define SHEET_ROWS 6u
#define COLLIDER_ROWS 5u

// Per particle: its sheet, its row of the step's anchors or NONE, whether
// colliders push it, unused.
layout(set = 0, binding = 0, std430) readonly buffer ParticleRows {
	uvec4 rows[];
} particles;

// Per round and sheet `SHEET_ROWS`, then the anchors and colliders they name.
//   0: gravity, seconds of a substep
//   1: wind, share of the wind's speed taken in a substep
//   2: share of velocity kept in a substep, thickness, unused, unused
//   3: uint: substeps (0 for no step this round), first collider row,
//      colliders, unused
//   4: how far to carry the sheet before the step, whether an anchor only pulls
//   5: uint: first anchor row
layout(set = 0, binding = 1, std430) readonly buffer StepRows {
	vec4 rows[];
} steps;

layout(set = 2, binding = 0) uniform ClothUniforms {
	// Particles, sheets, first and count of what this dispatch walks.
	uvec4 Counts;
	// Round, substep, kernel-specific, unused.
	uvec4 At;
} cloth;

struct Sheet {
	vec3 Gravity;
	float H;
	vec3 Wind;
	float Drag;
	float Keep;
	float Thickness;
	uint Substeps;
	uint Colliders;
	uint ColliderCount;
	vec3 Shift;
	bool Pulls;
	uint Anchors;
	// How much of the step is done when this substep begins and ends.
	float From;
	float To;
};

Sheet SheetOf(uint index) {
	uint at = (cloth.At.x * cloth.Counts.y + index) * SHEET_ROWS;
	Sheet sheet;
	sheet.Gravity = steps.rows[at].xyz;
	sheet.H = steps.rows[at].w;
	sheet.Wind = steps.rows[at + 1u].xyz;
	sheet.Drag = steps.rows[at + 1u].w;
	sheet.Keep = steps.rows[at + 2u].x;
	sheet.Thickness = steps.rows[at + 2u].y;
	uvec4 counts = floatBitsToUint(steps.rows[at + 3u]);
	sheet.Substeps = counts.x;
	sheet.Colliders = counts.y;
	sheet.ColliderCount = counts.z;
	sheet.Shift = steps.rows[at + 4u].xyz;
	sheet.Pulls = steps.rows[at + 4u].w > 0.0;
	sheet.Anchors = floatBitsToUint(steps.rows[at + 5u].x);
	sheet.From = float(cloth.At.y) / float(max(counts.x, 1u));
	sheet.To = float(cloth.At.y + 1u) / float(max(counts.x, 1u));
	return sheet;
}

// Where an anchor is `t` of the way through the step.
vec3 AnchorAt(Sheet sheet, uint anchor, float t, out float strength) {
	vec4 from = steps.rows[sheet.Anchors + anchor * 2u];
	vec4 target = steps.rows[sheet.Anchors + anchor * 2u + 1u];
	strength = target.w;
	return mix(from.xyz, target.xyz, t);
}

#endif
