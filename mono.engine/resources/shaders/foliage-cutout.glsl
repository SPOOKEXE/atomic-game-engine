// One material run of a plant's mesh.
//
// A pass with other blocks before this one defines FOLIAGE_MATERIAL_BINDING.
#include "foliage-coverage.glsl"
#include "foliage-spray.glsl"

#ifndef FOLIAGE_MATERIAL_BINDING
#define FOLIAGE_MATERIAL_BINDING 0
#endif
layout(set = 2, binding = 0) uniform sampler2D colourMap;
layout(set = 3, binding = FOLIAGE_MATERIAL_BINDING) uniform Material {
	// The run's own colour.
	vec4 Colour;
	// Roughness, the alpha below which there is a hole, how much light passes
	// through from behind, and two switches: one when `colourMap` is this run's, and
	// two more when the leaves are flat, see `FoliageSide`.
	vec4 Surface;
} material;

// Whether the run has a picture of its own, which shows its veins and its bark.
bool FoliagePictured() {
	return (int(material.Surface.w) & 1) != 0;
}

vec4 FoliageSample(vec2 uv) {
	if (!FoliagePictured()) return material.Colour;
	vec4 texel = texture(colourMap, uv);
	texel.a *= FoliageAlphaGain(uv, vec2(textureSize(colourMap, 0)));
	return texel * material.Colour;
}

// Whether the fade of a plant has taken this pixel.
//
// Two levels share the pixels out by a pattern on the screen, so together they cover each one
// once. A plant that ends has nothing to share them with, and that pattern would crawl over it
// as the eye moves and break it into single pixels. It loses whole leaves instead, always the
// same ones, and its wood by the pattern.
//
// `skin` is `FoliageVertex::Skin`.
bool FoliageGone(uint fade, vec3 skin) {
	// `FOLIAGE_ENDS`.
	if ((fade & 256u) == 0u || skin.x <= 0.95) return FoliageFaded(fade);
	return FoliageLeafDraws(2.0, 0.0, skin.z).x * 63.0 < float(fade & 63u);
}

// Whether a pixel is a hole, for the passes that only ask that. `skin` is
// `FoliageVertex::Skin`. Call it before any `discard`.
bool FoliageCutOut(vec2 uv, vec3 skin) {
	bool pictured = FoliagePictured(), hole = false;
	if (!pictured && IsFoliageCut(skin.x)) hole = !FoliageCutAt(uv, skin.x, skin.z).Covered;
	return hole || FoliageSample(uv).a < material.Surface.y;
}

// The normal of the side one sees. Only leaves with the normals of their own triangles
// have two sides to light; a grown crown's are bent out of it and hold for both.
vec3 FoliageSide(vec3 normal) {
	return (int(material.Surface.w) & 2) != 0 && !gl_FrontFacing ? -normal : normal;
}
