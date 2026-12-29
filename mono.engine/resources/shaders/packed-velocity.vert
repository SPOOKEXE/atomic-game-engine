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
	vec4 rotation = InstanceRotation(instance);
	vec3 scale = InstanceScale(instance);
	vec3 offset = InstanceVertexOffset(rotation, scale, meshPosition);
	vec3 offsetBefore = offset;
	PreviousRow previous;
	bool known = LoadPreviousRow(InstanceSlot(), instance.Labels.w, previous);
	if (known) {
		before = previous.Position;
		offsetBefore = InstanceVertexOffset(previous.Rotation, previous.Scale, meshPosition);
	}
	outTexCoord = PackedUV(uint(gl_VertexIndex));
#ifdef AUTHORED_VERTEX
	// The colour pass's displacement, now and with what it read last frame. Last
	// frame's normal is this one's, turned as the row was.
	vec3 meshNormal = PackedNormal(uint(gl_VertexIndex));
	vec4 channels[4] = vec4[4](vec4(0.0), vec4(0.0), vec4(0.0), vec4(0.0));
	vec2 uvBefore = outTexCoord;
	ReadVertexParameters();
	EngineRestVertex(meshPosition, meshNormal, scale, instance.Labels.w);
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
