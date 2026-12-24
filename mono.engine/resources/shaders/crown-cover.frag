#version 450

// How thick one crown is here straight down and on a slant, added to the others, and
// where it hangs, times the second.
layout(location = 0) in vec4 inAt;
layout(location = 1) flat in vec4 inCrown;
layout(location = 0) out vec4 outCover;

void main() {
	vec2 inside = 1.0 - vec2(dot(inAt.xy, inAt.xy), dot(inAt.zw, inAt.zw));
	vec2 thick = inCrown.xy * sqrt(max(inside, 0.0));
	if (thick.x + thick.y <= 0.0) discard;
	outCover = vec4(thick.x, thick.y * inCrown.zw, thick.y);
}
