#version 450
#extension GL_GOOGLE_include_directive : require

// A moved part's impostor again, for the `velocity` node: where it is and where
// it was last frame.
#include "instance.glsl"
#include "deformed-mesh.glsl"
#include "motion-rows.glsl"
#include "impostor-square.glsl"
#include "impostor-before.glsl"

// The resident slot, and how far the hand-over has come in 63rds.
layout(set = 0, binding = 4, std430) readonly buffer Shown { uvec2 rows[]; } shown;

void main() {
	uvec2 row = shown.rows[gl_InstanceIndex];
	InstanceRow instance = residentInstances.rows[row.x];
	vec3 world = PlaceImpostor(InstancePosition(instance), InstanceRotation(instance), InstanceScale(instance));
	outTint = InstanceColour(instance).rgb;
	// Counted as the level that comes in.
	outFade = row.y >= 63u ? 0u : row.y | 64u;
	outLean = vec3(0.0);
	outBeforeLean = vec3(0.0);
	PreviousRow previous;
	bool moved = LoadPreviousRow(row.x, 0u, previous);
	if (moved) PlaceImpostorBefore(previous.Position, previous.Rotation, previous.Scale);
	else PlaceImpostorBefore(InstancePosition(instance), outTurn, InstanceScale(instance));
	outLabels = uvec3(InstanceObjectLabel(instance), InstanceSemanticLabel(instance), InstancePartLabel(instance));
	// A row that stood still keeps the camera's motion, which is there already.
	gl_Position = moved ? motion.Drawn * vec4(world, 1.0) : vec4(0.0, 0.0, -1.0, 1.0);
}
