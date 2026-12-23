// What the denoiser knows of the surface behind a traced pixel, and how a pixel
// of an image traced small stands for the scene's.
//
// A guide pixel is the normal folded into xy, the roughness, and the distance
// along the camera's own axis; zero distance is no surface to light.

// The distance a pixel says that sent no ray this frame.
const float NO_RAY = -2.0;

vec2 FoldNormal(vec3 normal) {
	normal /= abs(normal.x) + abs(normal.y) + abs(normal.z);
	if (normal.z >= 0.0) return normal.xy;
	return (1.0 - abs(normal.yx)) * vec2(normal.x >= 0.0 ? 1.0 : -1.0, normal.y >= 0.0 ? 1.0 : -1.0);
}
vec3 UnfoldNormal(vec2 folded) {
	vec3 normal = vec3(folded, 1.0 - abs(folded.x) - abs(folded.y));
	float fold = max(-normal.z, 0.0);
	normal.x += normal.x >= 0.0 ? -fold : fold;
	normal.y += normal.y >= 0.0 ? -fold : fold;
	return normalize(normal);
}

// The one scene pixel a traced pixel looks at: `scale` scene pixels a side.
ivec2 ScenePixel(ivec2 traced, int scale, ivec2 scene) {
	return min(traced * scale + scale / 2, scene - 1);
}
// Where a scene position in pixels falls among the traced ones, whole numbers
// being their middles.
vec2 TracedPosition(vec2 scene, float scale) {
	return (scene - 0.5 - floor(scale * 0.5)) / scale;
}

// `value`, none of it below zero, as numbers a half float holds exactly: the one below
// or the one above, by chance, so that it is right on average. A store may round
// down, and an average that is stored again every frame would darken by it.
vec4 FairHalf(vec4 value, uvec2 seed) {
	uvec4 bits = floatBitsToUint(value);
	uint mixed = (seed.x * 1664525u + seed.y) * 1013904223u ^ bits.x ^ (bits.y << 7) ^ (bits.z >> 5);
	mixed = (mixed ^ (mixed >> 16)) * 0x7feb352du;
	mixed = (mixed ^ (mixed >> 15)) * 0x846ca68bu;
	mixed ^= mixed >> 16;
	vec4 chance = vec4((uvec4(mixed) >> uvec4(0u, 8u, 16u, 24u)) & 255u) / 256.0;
	// The step between neighbouring half floats of this size.
	uvec4 power = max((bits >> 23) & 255u, uvec4(113u)) - 10u;
	vec4 step = uintBitsToFloat(power << 23);
	return min(floor(value / step + chance) * step, vec4(65504.0));
}
