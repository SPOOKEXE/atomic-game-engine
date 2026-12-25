#version 450
#extension GL_GOOGLE_include_directive : require

// A part that is smaller on the screen than its impostor's tile, from the same
// resident row its mesh is drawn from.
#include "instance.glsl"
#include "impostor-square.glsl"

// The resident slot, and how far the hand-over has come in 63rds.
layout(set = 0, binding = 4, std430) readonly buffer Shown { uvec2 rows[]; } shown;
layout(set = 1, binding = 0) uniform Frame { mat4 ViewProjection; } frame;

void main() {
	uvec2 row = shown.rows[gl_InstanceIndex];
	InstanceRow instance = residentInstances.rows[row.x];
	vec3 world = PlaceImpostor(InstancePosition(instance), InstanceRotation(instance), InstanceScale(instance));
	outTint = InstanceColour(instance).rgb;
	// Counted as the level that comes in.
	outFade = row.y >= 63u ? 0u : row.y | 64u;
	outLean = vec3(0.0);
	outLabels = uvec3(InstanceObjectLabel(instance), InstanceSemanticLabel(instance), InstancePartLabel(instance));
	gl_Position = ProjectImpostor(frame.ViewProjection, world);
}
