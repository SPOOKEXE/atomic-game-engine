// The holes of a leaf texture. Mips average alpha away, which thins a distant
// crown to nothing, so the further down the mip the more of it counts.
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
	// The mip the read above took, worked out by hand: older Metal cannot say.
	vec2 texels = vec2(textureSize(colourMap, 0));
	vec2 across = dFdx(uv) * texels, down = dFdy(uv) * texels;
	float level = 0.5 * log2(max(max(dot(across, across), dot(down, down)), 1.0));
	texel.a *= 1.0 + level * 0.25;
	return texel * material.Colour;
}
