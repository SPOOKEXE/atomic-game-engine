#version 450
#extension GL_GOOGLE_include_directive : require

// A plant in a mirror's or a doorway's picture, for `foliage-forward.frag`.
#include "foliage-common.glsl"
#include "foliage-plant.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;

layout(location = 0) out vec3 outNormal;
layout(location = 1) out vec2 outTexCoord;
layout(location = 2) out vec4 outColour;
layout(location = 3) flat out uint outFade;
layout(location = 4) out float outLeaf;
layout(location = 5) out float outShaded;
layout(location = 6) out vec3 outWorld;
layout(location = 7) out vec3 outStill;
layout(location = 8) flat out vec3 outSkin;
layout(location = 9) flat out float outMiddle;

void main() {
	FoliageVertex vertex = LoadFoliageVertex(inPosition, inNormal);
	outNormal = vertex.Normal;
	outTexCoord = inTexCoord;
	outColour = vertex.Colour;
	outFade = vertex.Fade;
	outLeaf = vertex.Leaf;
	outShaded = vertex.Shaded;
	outWorld = vertex.World;
	outStill = vertex.Still;
	outSkin = vertex.Skin;
	outMiddle = vertex.Middle;
	gl_Position = ClipOfSeen(frame.ViewProjection, frame.Anchor, SeenFrom(frame.Anchor, vertex.Root, vertex.Arm));
}
