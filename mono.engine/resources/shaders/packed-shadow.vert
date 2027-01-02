#version 450
#extension GL_GOOGLE_include_directive : require

#include "instance.glsl"
#include "packed-mesh.glsl"

#include "shadow-caster.glsl"

layout(location = 0) out vec3 outWorldPosition;
layout(location = 1) out vec2 outTexCoord;
layout(location = 2) flat out uint outAppearance;
layout(location = 3) flat out float outInstanceAlpha;

void main() {
	InstanceRow instance = LoadInstance();
	vec4 rotation = InstanceRotation(instance);
	vec3 meshPosition = PackedPosition(uint(gl_VertexIndex));
	vec3 position = InstancePosition(instance);
	vec3 offset = InstanceVertexOffset(rotation, InstanceScale(instance), meshPosition);
	vec3 world = offset + position;
	outTexCoord = PackedUV(uint(gl_VertexIndex));
#ifdef AUTHORED_VERTEX
	vec4 channels[4] = vec4[4](vec4(0.0), vec4(0.0), vec4(0.0), vec4(0.0));
	vec3 meshNormal = PackedNormal(uint(gl_VertexIndex));
	vec3 normal = InstanceWorldNormal(rotation, InstanceScale(instance), meshNormal);
	EngineRestVertex(meshPosition, meshNormal, InstanceScale(instance), instance.Labels.w);
	vec3 still = world;
	EngineAuthoredVertex(world, normal, outTexCoord, channels, position, rotation);
	offset += world - still;
#endif
	outWorldPosition = world;
	outAppearance = InstanceAppearance(instance);
	outInstanceAlpha = InstanceColour(instance).a;
	gl_Position = CasterPosition(position, offset);
}
