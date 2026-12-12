#version 450

// One colour over the viewport: how a capture atlas page clears one cell
// before a capture draws into it, without clearing the cells beside it.

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 3, binding = 0) uniform Clear {
	vec4 Colour;
} clear;

void main() {
	outColour = clear.Colour;
}
