#version 450
#extension GL_GOOGLE_include_directive : require

// Plants of a `FoliageField` in a sun shadow map.
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;

#include "foliage-common.glsl"
#include "foliage-plant.glsl"

layout(location = 0) out vec2 outTexCoord;
layout(location = 1) flat out vec3 outSkin;

void main() {
	outTexCoord = inTexCoord;
	FoliageVertex vertex = LoadFoliageVertex(inPosition, inNormal);
	outSkin = vertex.Skin;
	gl_Position = frame.ViewProjection * vec4(vertex.World, 1.0);
}
