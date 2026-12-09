#version 450
#extension GL_GOOGLE_include_directive : require

// A part's mesh laid over its own UVs, posed, deformed and placed as it is
// drawn, for its `SurfaceWetness` update: each texel learns where on the
// surface it is.
// UDIM tiles along U share one image, `Tiles` of them side by side.

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;
layout(location = 3) in uvec4 inJoints;
layout(location = 4) in vec4 inWeights;

// Bindings 0 to 3, the editable channels at 4 and the post-skin stage's
// output at 5, as the opaque stage binds them.
#include "instance.glsl"
#include "editable-attributes.glsl"
#include "deformed-mesh.glsl"

layout(set = 1, binding = 0) uniform Unwrap {
	// x the UDIM tiles along U.
	vec4 Tiles;
} unwrap;

layout(location = 0) out vec3 outWorldPosition;
layout(location = 1) out vec3 outNormal;

void main() {
	InstanceRow instance = LoadInstance();
	vec3 position = InstancePosition(instance);
	vec3 scale = InstanceScale(instance);
	vec4 rotation = InstanceRotation(instance);
	vec3 meshPosition = inPosition;
	vec3 meshNormal = inNormal;
	// A deformed part (cloth, a WrinkleMesh's split copy) comes from the
	// post-skin stage, whose copy of the mesh is the one that moved.
	vec4 deformedChannels[4];
	if (!LoadDeformedVertex(uint(gl_VertexIndex), meshPosition, meshNormal, deformedChannels))
		ApplySkin(inJoints, inWeights, meshPosition, meshNormal);
	outNormal = InstanceWorldNormal(rotation, scale, meshNormal);
	outWorldPosition = InstanceWorldPosition(rotation, scale, position, meshPosition);
	// Never taken; it keeps the editable channel storage declared.
	if (gl_VertexIndex < 0) {
		vec4 channels[4];
		LoadEditableAttributes(0u, channels);
		outNormal += channels[0].xyz;
	}
	vec2 uv = vec2(inTexCoord.x / max(unwrap.Tiles.x, 1.0), inTexCoord.y);
	// UV 0,0 at the image's top left, as `bake.vert` lays a mesh out.
	gl_Position = vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.5, 1.0);
}
