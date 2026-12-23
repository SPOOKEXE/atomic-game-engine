// One material run of a plant's mesh.
#include "foliage-coverage.glsl"

layout(set = 2, binding = 0) uniform sampler2D colourMap;
layout(set = 3, binding = 0) uniform Material {
	// The run's own colour.
	vec4 Colour;
	// Roughness, the alpha below which there is a hole, how much light passes
	// through from behind, and whether `colourMap` is this run's.
	vec4 Surface;
} material;

vec4 FoliageSample(vec2 uv) {
	if (material.Surface.w < 0.5) return material.Colour;
	vec4 texel = texture(colourMap, uv);
	texel.a *= FoliageAlphaGain(uv, vec2(textureSize(colourMap, 0)));
	return texel * material.Colour;
}
