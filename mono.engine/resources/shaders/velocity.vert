#version 450
#extension GL_GOOGLE_include_directive : require

// Draws a row that moved, carrying where each vertex is and where it was.
// Paired with `velocity.frag` by `nodes/UpscaleNodes.cpp`.

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;
layout(location = 3) in uvec4 inJoints;
layout(location = 4) in vec4 inWeights;

#include "instance.glsl"
#include "editable-attributes.glsl"
#include "deformed-mesh.glsl"
#include "motion-rows.glsl"

layout(location = 0) out vec4 outCurrent;
layout(location = 1) out vec2 outTexCoord;
layout(location = 2) flat out uint outAppearance;
layout(location = 3) flat out float outInstanceAlpha;
layout(location = 4) out vec4 outPrevious;

void main() {
	InstanceRow instance = LoadInstance();
	vec3 meshPosition = inPosition;
	vec3 meshNormal = inNormal;
	vec4 channels[4];
	bool deformed = false;
	if (InstanceDeformed(InstanceSkinWord()))
		deformed = LoadDeformedVertex(uint(gl_VertexIndex), meshPosition, meshNormal, channels);
	if (!deformed) ApplySkin(inJoints, inWeights, meshPosition, meshNormal);
	vec4 world = vec4(
		InstanceWorldPosition(
			InstanceRotation(instance), InstanceScale(instance), InstancePosition(instance), meshPosition
		),
		1.0
	);
	vec4 before = world;
	PreviousRow previous;
	if (LoadPreviousRow(InstanceSlot(), instance.Labels.w, previous)) {
		vec3 was = inPosition;
		if (deformed) {
			// A shape the stage has no last frame of only moved with its row.
			if (!PreviousDeformedVertex(previous, uint(gl_VertexIndex), was)) was = meshPosition;
		} else {
			was = PreviousSkin(previous, inJoints, inWeights, was);
		}
		before.xyz = InstanceWorldPosition(previous.Rotation, previous.Scale, previous.Position, was);
	}
	outCurrent = motion.Current * world;
	outPrevious = motion.Previous * before;
	outTexCoord = inTexCoord;
	outAppearance = InstanceAppearance(instance);
	outInstanceAlpha = InstanceColour(instance).a;
	gl_Position = motion.Drawn * world;
}
