#version 450
#extension GL_GOOGLE_include_directive : require

// Plants of a `FoliageField` in a sun shadow map.
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;

#include "foliage-common.glsl"
#include "foliage-plant.glsl"
#include "foliage-thin.glsl"

layout(location = 0) out vec2 outTexCoord;
layout(location = 1) flat out vec3 outSkin;
// For `FoliageThinned`.
layout(location = 2) out vec2 outAcross;
layout(location = 3) flat out vec3 outRoot;
layout(location = 4) flat out uint outFade;

void main() {
	outTexCoord = inTexCoord;
	FoliageVertex vertex = LoadFoliageVertex(inPosition, inNormal);
	outSkin = vertex.Skin;
	outAcross = SunAcross(frame.ViewProjection, vertex.World);
	outRoot = vertex.Root;
	outFade = vertex.Fade;
	gl_Position = frame.ViewProjection * vec4(vertex.World, 1.0);
}
