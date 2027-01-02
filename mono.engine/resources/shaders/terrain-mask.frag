#version 450

// Marks the pixels the smooth ground covers, as `instance-mask.frag` does for the
// rows of a draw list.
layout(set = 3, binding = 0) uniform Group {
	// x: the mark over 255.
	vec4 Mark;
} group;

layout(location = 0) out vec4 outMask;

void main() {
	outMask = vec4(group.Mark.x, 0.0, 0.0, 0.0);
}
