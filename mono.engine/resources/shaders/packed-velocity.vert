#version 450
#extension GL_GOOGLE_include_directive : require

// `velocity.vert` for a packed mesh, which has neither joints nor deformers.

#include "instance.glsl"
#include "packed-mesh.glsl"
#include "motion-rows.glsl"

// The slot of `deformed-mesh.glsl`, unread here. Declared because bindings are
// numbered by counting outside Vulkan, so a gap would shift the motion rows.
layout(set = 0, binding = 5, std430) readonly buffer DeformedRows {
	uvec4 rows[];
}
deformedRows;

layout(location = 0) out vec4 outCurrent;
layout(location = 1) out vec2 outTexCoord;
layout(location = 2) flat out uint outAppearance;
layout(location = 3) flat out float outInstanceAlpha;
layout(location = 4) out vec4 outPrevious;

void main() {
	InstanceRow instance = LoadInstance();
	vec3 meshPosition = PackedPosition(uint(gl_VertexIndex));
	vec3 position = InstancePosition(instance), before = position;
	vec3 offset = InstanceVertexOffset(InstanceRotation(instance), InstanceScale(instance), meshPosition);
	vec3 offsetBefore = offset;
	PreviousRow previous;
	if (LoadPreviousRow(InstanceSlot(), instance.Labels.w, previous)) {
		before = previous.Position;
		offsetBefore = InstanceVertexOffset(previous.Rotation, previous.Scale, meshPosition);
	}
	outCurrent =
		ClipOfSeen(motion.Current, motion.CurrentAnchor, SeenFrom(motion.CurrentAnchor, position, offset));
	outPrevious = ClipOfSeen(
		motion.Previous, motion.PreviousAnchor, SeenFrom(motion.PreviousAnchor, before, offsetBefore)
	);
	outTexCoord = PackedUV(uint(gl_VertexIndex));
	outAppearance = InstanceAppearance(instance);
	outInstanceAlpha = InstanceColour(instance).a;
	gl_Position = ClipOfSeen(motion.Drawn, motion.DrawnAnchor, SeenFrom(motion.DrawnAnchor, position, offset));
}
