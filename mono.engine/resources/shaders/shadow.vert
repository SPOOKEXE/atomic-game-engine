#version 450
#extension GL_GOOGLE_include_directive : require

// Depth-only pass. It shares the colour pass's mesh layout and resident rows.

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;
layout(location = 3) in uvec4 inJoints;
layout(location = 4) in vec4 inWeights;

// The same storage decode `opaque.vert` includes. The two stages read the same sixty-four bytes,
// and the day one of them was edited and the other was not is the day a shadow
// stopped matching the body casting it.
#include "instance.glsl"
#include "editable-attributes.glsl"
#include "deformed-mesh.glsl"

#include "shadow-caster.glsl"

// Where this vertex is in the world.
layout(location = 0) out vec3 outWorldPosition;
layout(location = 1) out vec2 outTexCoord;
layout(location = 2) flat out uint outAppearance;
layout(location = 3) flat out float outInstanceAlpha;

void main() {
	InstanceRow instance = LoadInstance();
	vec4 rotation = InstanceRotation(instance);
	vec3 meshPosition = inPosition;
	vec3 meshNormal = inNormal;
	vec4 channels[4];
	// The deformed shape, so the shadow moves with every deformer.
	bool deformed = false;
	if (InstanceDeformed(InstanceSkinWord()))
		deformed = LoadDeformedVertex(uint(gl_VertexIndex), meshPosition, meshNormal, channels);
	if (!deformed) ApplySkin(inJoints, inWeights, meshPosition, meshNormal);
	vec3 position = InstancePosition(instance);
	vec3 offset = InstanceVertexOffset(rotation, InstanceScale(instance), meshPosition);
	vec3 world = offset + position;

	outTexCoord = inTexCoord;
#ifdef AUTHORED_VERTEX
	// The colour pass's displacement, so the shadow follows the surface.
	if (!deformed) LoadEditableAttributes(uint(gl_VertexIndex), channels);
	vec3 normal = InstanceWorldNormal(rotation, InstanceScale(instance), meshNormal);
	EngineRestVertex(inPosition, inNormal, InstanceScale(instance), instance.Labels.w);
	vec3 still = world;
	EngineAuthoredVertex(world, normal, outTexCoord, channels, position, rotation);
	offset += world - still;
#endif
	outWorldPosition = world;
	outAppearance = InstanceAppearance(instance);
	outInstanceAlpha = InstanceColour(instance).a;
	gl_Position = CasterPosition(position, offset);
}
