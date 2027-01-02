#version 450
#extension GL_GOOGLE_include_directive : require

// Plants of a `FoliageField` again, for the `velocity` node: where the wind and
// whoever walks through them have each vertex and where they had it last frame.
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;

#define FOLIAGE_MOTION 1
#include "foliage-common.glsl"
#include "eye-place.glsl"
layout(set = 1, binding = 1) uniform Motion {
	// This frame's camera and the last one's, neither jittered.
	mat4 Current;
	mat4 Previous;
	// `Frame`'s, as they were last frame.
	vec4 Wind;
	vec4 Clock;
	vec4 Eye;
	vec4 Treads[3 * FOLIAGE_TREADS];
	vec4 Shakes[FOLIAGE_TREADS / 4u];
	vec4 Trail;
	vec4 TrailFrom;
	vec4 TrailTurn;
	// Of `Current` and `Previous`.
	PassAnchor CurrentAnchor;
	PassAnchor PreviousAnchor;
} motion;

#include "foliage-plant.glsl"

layout(location = 0) out vec4 outCurrent;
layout(location = 1) out vec4 outPrevious;
layout(location = 2) out vec2 outTexCoord;
layout(location = 3) flat out uint outFade;
layout(location = 4) flat out vec3 outSkin;

void main() {
	FoliageVertex vertex = LoadFoliageVertex(inPosition, inNormal);
	outCurrent = ClipOfSeen(motion.Current, motion.CurrentAnchor, SeenFrom(motion.CurrentAnchor, vertex.Root, vertex.Arm));
	outPrevious = ClipOfSeen(motion.Previous, motion.PreviousAnchor, SeenFrom(motion.PreviousAnchor, vertex.Root, vertex.Before));
	outTexCoord = inTexCoord;
	outFade = vertex.Fade;
	outSkin = vertex.Skin;
	gl_Position = ClipOfSeen(frame.ViewProjection, frame.Anchor, SeenFrom(frame.Anchor, vertex.Root, vertex.Arm));
}
