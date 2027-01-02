// What a mesh particle's pixel is made of, for every pass that draws one.

layout(set = 2, binding = 0) uniform sampler2D colourMap;

// Interleaved gradient noise against the particle's opacity, so a solid thing can
// fade without being sorted.
bool Dissolved(float opacity, vec2 pixel) {
	return opacity < 1.0 &&
		fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715)))) >= opacity;
}
