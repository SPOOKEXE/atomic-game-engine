#version 450
#extension GL_GOOGLE_include_directive : require

// One view of a plant's mesh for its impostor's atlas.
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;

#define EDITABLE_ATTRIBUTES_BINDING 0
#include "editable-attributes.glsl"
#include "foliage-paint.glsl"
#include "foliage-spray-id.glsl"

// From the mesh to the tile's clip space.
layout(set = 1, binding = 0) uniform Bake { mat4 Clip; } bake;

layout(location = 0) out vec3 outNormal;
layout(location = 1) out vec2 outTexCoord;
layout(location = 2) out vec4 outPaint;
layout(location = 3) out float outLeaf;
layout(location = 4) flat out vec3 outSkin;

void main() {
	FoliagePaint paint = LoadFoliagePaint(uint(gl_VertexIndex));
	outPaint = paint.Colour;
	outLeaf = paint.Leaf;
	outSkin = vec3(paint.Tissue, 0.0, FoliageSprayId(gl_VertexIndex));
	outNormal = inNormal;
	outTexCoord = inTexCoord;
	gl_Position = bake.Clip * vec4(inPosition, 1.0);
}
