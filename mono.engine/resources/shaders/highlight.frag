#version 450

// Lays highlights over the transparent pass's image from the highlight mask.
//
// A masked pixel takes its highlight's fill. An unmasked pixel within the
// outline radius of a masked one takes the nearest one's outline, so the line
// sits outside the silhouette. Everything else is left alone. Blended with
// straight alpha; the opacities ride in each colour's alpha.

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D highlightMask;

layout(set = 3, binding = 0) uniform Highlights {
	// rgb the colour, a its opacity, indexed by mask value minus one.
	vec4 Fill[32];
	vec4 Outline[32];
	// x the outline radius in pixels; yz the scene's size in pixels.
	vec4 Params;
} highlights;

uint MaskAt(ivec2 pixel) {
	return uint(texelFetch(highlightMask, pixel, 0).r * 255.0 + 0.5);
}

void main() {
	// Integer reads: the mask matches the target texel for texel.
	const ivec2 pixel = ivec2(gl_FragCoord.xy);
	const uint here = MaskAt(pixel);
	if (here != 0u) {
		const vec4 fill = highlights.Fill[min(here, 32u) - 1u];
		if (fill.a <= 0.0) discard;
		outColour = fill;
		return;
	}

	const int radius = int(highlights.Params.x);
	const ivec2 size = ivec2(highlights.Params.yz);
	int best = radius * radius + 1;
	uint found = 0u;
	for (int dy = -radius; dy <= radius; ++dy) {
		for (int dx = -radius; dx <= radius; ++dx) {
			const int distance = dx * dx + dy * dy;
			if (distance >= best) continue;
			const ivec2 near = pixel + ivec2(dx, dy);
			if (near.x < 0 || near.y < 0 || near.x >= size.x || near.y >= size.y) continue;
			const uint id = MaskAt(near);
			if (id != 0u) {
				best = distance;
				found = id;
			}
		}
	}
	if (found == 0u) discard;
	const vec4 outline = highlights.Outline[min(found, 32u) - 1u];
	if (outline.a <= 0.0) discard;
	outColour = outline;
}
