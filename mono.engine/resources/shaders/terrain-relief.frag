#version 450

// One smaller level of a slice of the ground's reliefs, from the level above it.
//
// Bumps too small to show still spread the light. What the normals of four texels differ
// by goes into the roughness, so ground does not turn into a mirror some metres off. The
// slopes a microfacet surface of roughness r stands for vary by r to the fourth, and
// variances add up, so it comes out the same however many levels lie between.
layout(location = 0) out vec4 outRelief;

layout(set = 2, binding = 0) uniform sampler2DArray reliefs;

layout(set = 3, binding = 0) uniform Source {
	// x: the slice, y: the level above.
	ivec4 From;
} source;

void main() {
	ivec2 first = ivec2(gl_FragCoord.xy) * 2;
	vec4 sum = vec4(0.0);
	float squares = 0.0, spread = 0.0;
	for (int corner = 0; corner < 4; ++corner) {
		vec4 relief = texelFetch(reliefs, ivec3(first + ivec2(corner & 1, corner >> 1), source.From.x), source.From.y);
		vec2 lean = relief.xy * 2.0 - 1.0;
		sum += relief;
		squares += dot(lean, lean);
		spread += relief.z * relief.z * relief.z * relief.z;
	}
	sum *= 0.25;
	vec2 lean = sum.xy * 2.0 - 1.0;
	spread = spread * 0.25 + max(squares * 0.25 - dot(lean, lean), 0.0);
	outRelief = vec4(sum.xy, sqrt(sqrt(min(spread, 1.0))), sum.w);
}
