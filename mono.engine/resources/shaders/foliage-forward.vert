#version 450
#extension GL_GOOGLE_include_directive : require

// A plant in a mirror's or a doorway's picture, for `foliage-forward.frag`.
#include "foliage-common.glsl"
#include "foliage-plant.glsl"

layout(set = 1, binding = 1) uniform Sun { mat4 LightViewProjection; } sun;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;

// The places `surface-shading.glsl` reads. Its pane position carries the share
// that is leaf here and the share of the sun its own plant leaves for it, and its
// appearance the fade.
layout(location = 0) out vec3 outNormal;
layout(location = 1) out vec4 outColour;
layout(location = 2) out vec4 outLightPosition;
layout(location = 3) out vec4 outLeaf;
layout(location = 4) out vec2 outTexCoord;
layout(location = 5) out vec3 outWorldPosition;
layout(location = 6) flat out uint outFade;
// Not used by a plant, but declared by the shading.
layout(location = 7) flat out vec3 outSurfaceColour;
layout(location = 8) flat out vec4 outEmission;
layout(location = 9) flat out uvec2 outFeaturePolicy;

void main() {
	FoliageVertex vertex = LoadFoliageVertex(inPosition, inNormal);
	outNormal = vertex.Normal;
	outColour = vertex.Colour;
	outLightPosition = sun.LightViewProjection * vec4(vertex.World, 1.0);
	outLeaf = vec4(vertex.Leaf, vertex.Sunlit, 0.0, 0.0);
	outTexCoord = inTexCoord;
	outWorldPosition = vertex.World;
	outFade = vertex.Fade;
	outSurfaceColour = vec3(1.0);
	outEmission = vec4(0.0);
	outFeaturePolicy = uvec2(0u);
	gl_Position = frame.ViewProjection * vec4(vertex.World, 1.0);
}
