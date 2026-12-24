#version 450

// From how thick the crowns are to the share of the light they stop, which unlike a
// thickness may be averaged over an area: half a wood lets half of the sky in.
layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outStops;
layout(set = 2, binding = 0) uniform sampler2D thickImage;

void main() {
	vec4 thick = texelFetch(thickImage, ivec2(gl_FragCoord.xy), 0);
	vec2 stops = 1.0 - exp(-thick.xw);
	outStops = vec4(stops.x, stops.y * thick.yz / max(thick.w, 1e-6), stops.y);
}
