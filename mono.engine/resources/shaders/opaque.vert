#version 450
#extension GL_GOOGLE_include_directive : require

// Instanced opaque geometry: attributes are the mesh; storage holds resident
// instance rows and this view's ordered indices.

#ifdef FIN_VERTEX
// A fin is drawn without a vertex buffer: `fin-corner.glsl` reads the mesh as storage.
vec3 inPosition, inNormal;
vec2 inTexCoord;
uvec4 inJoints;
vec4 inWeights;
#else
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;
layout(location = 3) in uvec4 inJoints;
layout(location = 4) in vec4 inWeights;
#endif

// The resident-row storage declarations and their decode.
#include "instance.glsl"
#include "editable-attributes.glsl"
#include "deformed-mesh.glsl"
#include "eye-place.glsl"

// SDL's GPU API puts vertex uniform buffers in set 1 for SPIR-V.
layout(set = 1, binding = 0) uniform Frame {
	mat4 ViewProjection;

	// World space to the light's clip space; matches the depth pass.
	mat4 LightViewProjection;

	// Surface-camera projection, or identity for ordinary geometry.
	mat4 SurfaceViewProjection;

	PassAnchor Anchor;
} frame;

layout(location = 0) out vec3 outNormal;
layout(location = 1) out vec4 outColour;
layout(location = 2) out vec4 outLightPosition;
layout(location = 3) out vec4 outSurfacePosition;
layout(location = 4) out vec2 outTexCoord;

// Where this fragment is, for the point and spot lights' falloff. **The world
// position and not the view one**, because a light's range is in metres and a
// view-space distance would make it depend on where the camera is.
layout(location = 5) out vec3 outWorldPosition;
layout(location = 6) flat out uint outAppearance;
layout(location = 7) flat out vec3 outSurfaceColour;
layout(location = 8) flat out vec4 outEmission;
layout(location = 9) flat out uvec2 outFeaturePolicy;
// Object, semantic and part labels share one location so 11 to 14 stay free
// for the editable mesh channels a `ShaderScript` may read.
layout(location = 10) flat out uvec3 outLabels;
layout(location = 11) out vec4 outAttribute0;
layout(location = 12) out vec4 outAttribute1;
layout(location = 13) out vec4 outAttribute2;
layout(location = 14) out vec4 outAttribute3;
#ifdef SURFACE_SHELLS
// Which layer this is, 0 the skin to 1; between two of them on a fin.
layout(location = 15) out float outShell;
#endif

#ifdef FIN_VERTEX
#include "fin-corner.glsl"
#endif

void main() {
#ifdef FIN_VERTEX
	bool piece = FinIsPiece();
	uint vertex = 0u;
	if (!piece) {
		vertex = LoadFinCorner();
		LoadFinVertex(vertex);
	}
#else
	uint vertex = uint(gl_VertexIndex);
#endif
	// **No model matrix is built.** The instance row carries the rotation, the
	// scale and the translation separately, so the position is one quaternion
	// rotate and an add - and the normal is the same rotate against a reciprocal
	// scale, which is what the old `inInverseScaleSquared` float4 was for.
	InstanceRow instance = LoadInstance();
	vec3 position = InstancePosition(instance);
	vec3 scale = InstanceScale(instance);
	vec4 rotation = InstanceRotation(instance);
	vec4 channels[4];
	vec3 paint = vec3(1.0);
#ifdef FIN_VERTEX
	if (piece) {
		channels = vec4[4](vec4(0.0), vec4(0.0), vec4(0.0), vec4(0.0));
		PlacePiece(scale, rotation, SeenFrom(frame.Anchor, position, vec3(0.0)), channels);
	} else
#endif
	paint = LoadEditableAttributes(vertex, channels);
	vec3 meshPosition = inPosition;
	vec3 meshNormal = inNormal;
	// A deformed part was skinned and deformed once by the post-skin stage.
#ifdef FIN_VERTEX
	if (!piece)
#endif
	if (!LoadDeformedVertex(vertex, meshPosition, meshNormal, channels))
		ApplySkin(inJoints, inWeights, meshPosition, meshNormal);

	outNormal = InstanceWorldNormal(rotation, scale, meshNormal);
	outColour = InstanceColour(instance);
	outColour.rgb = AnchorLeavesTint(frame.Anchor) ? paint : outColour.rgb * paint;
	outTexCoord = inTexCoord;
	outAppearance = InstanceAppearance(instance);
	outSurfaceColour = InstanceSurfaceColour(instance);
	outEmission = InstanceEmission(instance);
	outFeaturePolicy = uvec2(InstanceFeatureEnable(instance), InstanceFeatureDisable(instance));
	outLabels = uvec3(InstanceObjectLabel(instance), InstanceSemanticLabel(instance), InstancePartLabel(instance));

	vec3 offset = InstanceVertexOffset(rotation, scale, meshPosition);
	vec4 world = vec4(offset + position, 1.0);
#ifdef AUTHORED_VERTEX
	EngineRestVertex(inPosition, inNormal, scale, instance.Labels.w);
#ifdef FIN_VERTEX
	if (!piece) RaiseFin(outNormal, SeenFrom(frame.Anchor, position, offset));
#endif
	vec3 still = world.xyz;
	EngineAuthoredVertex(world.xyz, outNormal, outTexCoord, channels, position, rotation);
	offset += world.xyz - still;
#ifdef SURFACE_SHELLS
	outShell = engineShell;
#endif
#endif
	outAttribute0 = channels[0];
	outAttribute1 = channels[1];
	outAttribute2 = channels[2];
	outAttribute3 = channels[3];
	outWorldPosition = world.xyz;

	// Divide in the fragment to preserve perspective-correct interpolation.
	outLightPosition = frame.LightViewProjection * world;
	outSurfacePosition = frame.SurfaceViewProjection * world;

	vec3 seen = SeenFrom(frame.Anchor, position, offset);
	gl_Position = ClipOfSeen(frame.ViewProjection, frame.Anchor, seen);
#ifdef FIN_VERTEX
	if (piece) {
		// Further along the same lines from the eye, so on the screen nothing moves.
		vec4 behind = ClipOfSeen(frame.ViewProjection, frame.Anchor, seen * (1.0 + pieceBehind));
		gl_Position.z = behind.z * gl_Position.w / behind.w;
	}
#endif
}
