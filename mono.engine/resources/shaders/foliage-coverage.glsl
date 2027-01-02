// Which pixels a plant covers: the fade between its levels, and the holes of a
// leaf texture. Shared by every pass that draws one.
#include "foliage-fade.glsl"

// What to multiply a leaf texture's alpha by. Mips average alpha away, which
// thins a distant crown to nothing, so the further down the mip the more of it
// counts. `size` is the texture's, in texels.
float FoliageAlphaGain(vec2 uv, vec2 size) {
	// The mip the sampler takes, worked out by hand: older Metal cannot say.
	vec2 across = dFdx(uv) * size, down = dFdy(uv) * size;
	float level = 0.5 * log2(max(max(dot(across, across), dot(down, down)), 1.0));
	return 1.0 + level * 0.25;
}
