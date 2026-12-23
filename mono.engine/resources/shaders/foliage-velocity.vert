#version 450
#extension GL_GOOGLE_include_directive : require

// Plants of a `FoliageField` again, for the `velocity` node: where the wind has
// each vertex and where it had it last frame.
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;

#define FOLIAGE_MOTION 1
layout(set = 1, binding = 1) uniform Motion {
	// This frame's camera and the last one's, neither jittered.
	mat4 Current;
	mat4 Previous;
	// `Frame`'s, as they were last frame.
	vec4 Wind;
	vec4 Clock;
} motion;

#include "foliage-common.glsl"
#include "foliage-plant.glsl"

layout(location = 0) out vec4 outCurrent;
layout(location = 1) out vec4 outPrevious;
layout(location = 2) out vec2 outTexCoord;
layout(location = 3) flat out uint outFade;

void main() {
	FoliageVertex vertex = LoadFoliageVertex(inPosition, inNormal);
	outCurrent = motion.Current * vec4(vertex.World, 1.0);
	outPrevious = motion.Previous * vec4(vertex.Before, 1.0);
	outTexCoord = inTexCoord;
	outFade = vertex.Fade;
	gl_Position = frame.ViewProjection * vec4(vertex.World, 1.0);
}
