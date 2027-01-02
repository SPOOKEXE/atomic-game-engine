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
#ifdef AUTHORED_VERTEX
	LoadEditableAttributes(uint(gl_VertexIndex), channels);
#endif
	bool deformed = false;
	if (InstanceDeformed(InstanceSkinWord()))
		deformed = LoadDeformedVertex(uint(gl_VertexIndex), meshPosition, meshNormal, channels);
	if (!deformed) ApplySkin(inJoints, inWeights, meshPosition, meshNormal);
	vec3 position = InstancePosition(instance), before = position;
	vec4 rotation = InstanceRotation(instance);
	vec3 scale = InstanceScale(instance);
	vec3 offset = InstanceVertexOffset(rotation, scale, meshPosition);
	vec3 offsetBefore = offset;
	PreviousRow previous;
	bool known = LoadPreviousRow(InstanceSlot(), instance.Labels.w, previous);
	if (known) {
		vec3 was = inPosition;
		if (deformed) {
			// A shape the stage has no last frame of only moved with its row.
			if (!PreviousDeformedVertex(previous, uint(gl_VertexIndex), was)) was = meshPosition;
		} else {
			was = PreviousSkin(previous, inJoints, inWeights, was);
		}
		before = previous.Position;
		offsetBefore = InstanceVertexOffset(previous.Rotation, previous.Scale, was);
	}
	outTexCoord = inTexCoord;
#ifdef AUTHORED_VERTEX
	// The colour pass's displacement, now and with what it read last frame. Last
	// frame's normal is this one's, turned as the row was.
	vec2 uvBefore = outTexCoord;
	ReadVertexParameters();
	EngineRestVertex(inPosition, inNormal, scale, instance.Labels.w);
	offset = AuthoredOffset(position, rotation, offset, InstanceWorldNormal(rotation, scale, meshNormal), outTexCoord, channels);
	if (known) {
		LoadPreviousValues(previous);
		vec3 normal = InstanceWorldNormal(previous.Rotation, previous.Scale, meshNormal);
		offsetBefore = AuthoredOffset(before, previous.Rotation, offsetBefore, normal, uvBefore, channels);
	} else {
		offsetBefore = offset;
	}
#endif
	outCurrent =
		ClipOfSeen(motion.Current, motion.CurrentAnchor, SeenFrom(motion.CurrentAnchor, position, offset));
	outPrevious = ClipOfSeen(
		motion.Previous, motion.PreviousAnchor, SeenFrom(motion.PreviousAnchor, before, offsetBefore)
	);
	outAppearance = InstanceAppearance(instance);
	outInstanceAlpha = InstanceColour(instance).a;
	gl_Position = ClipOfSeen(motion.Drawn, motion.DrawnAnchor, SeenFrom(motion.DrawnAnchor, position, offset));
}
