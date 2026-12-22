#version 450

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;
layout(set = 2, binding = 0) uniform sampler2D encodedImage;
// x: bit 0 decodes sRGB, and from bit 8 two bits name the channel each stored
// component of the target takes. yz: the source rectangle in pixels or zero for the whole
// image, w: write opaque alpha.
layout(set = 3, binding = 0, std140) uniform Publication {
	uvec4 Control;
}
publication;

vec3 Decode(vec3 encoded) {
	return mix(
		encoded / 12.92, pow((encoded + 0.055) / 1.055, vec3(2.4)), greaterThan(encoded, vec3(0.04045))
	);
}
void main() {
	ivec2 size = publication.Control.y == 0u ? textureSize(encodedImage, 0) : ivec2(publication.Control.yz);
	ivec2 pixel = clamp(ivec2(inUv * vec2(size)), ivec2(0), size - 1);
	vec4 encoded = texelFetch(encodedImage, pixel, 0);
	// The sRGB colour target encodes these linear values back into the authored
	// bytes. Ordinary image/material consumers then receive correct sampled colour.
	vec4 colour = (publication.Control.x & 1u) != 0u ? vec4(Decode(encoded.rgb), encoded.a) : encoded;
	if (publication.Control.w == 1u) colour.a = 1.0;
	uint stored = publication.Control.x >> 8;
	outColour = vec4(
		colour[stored & 3u], colour[(stored >> 2) & 3u], colour[(stored >> 4) & 3u], colour[(stored >> 6) & 3u]
	);
}
