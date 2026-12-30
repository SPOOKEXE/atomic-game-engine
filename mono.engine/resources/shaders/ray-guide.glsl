// What the denoiser knows of the surface behind a traced pixel, and how a pixel
// of an image traced small stands for the scene's.
//
// A guide pixel is the normal folded into xy, the roughness, and the distance
// along the camera's own axis; zero distance is no surface to light.

// A near mirror's roughness is this and how rough what it shows is, as that says how much noise
// is in its picture. Only `ray-lighting.glsl` can tell, for the jobs that follow reflections.
const float SEEN_IN_MIRROR = 2.0;
// And this more where chance chose what it shows: a leaf or the sky behind it, in haze. How far
// off that was then says nothing of what the next frame or the pixel beside it will find.
const float SEEN_BY_CHANCE = 2.0;
float SkinRoughness(float guided) {
	return guided >= SEEN_IN_MIRROR ? 0.0 : guided;
}
float ShownRoughness(float guided) {
	if (guided >= SEEN_IN_MIRROR + SEEN_BY_CHANCE) return guided - SEEN_IN_MIRROR - SEEN_BY_CHANCE;
	return guided >= SEEN_IN_MIRROR ? guided - SEEN_IN_MIRROR : guided;
}
// Whether how far off a thing in a near mirror is tells it from the others there.
bool SeenByReach(float guided) {
	return guided >= SEEN_IN_MIRROR && guided < SEEN_IN_MIRROR + SEEN_BY_CHANCE;
}

// Whether what rays found at glass is a flat doorway, which is none. They take it for glass that
// lets all by, so its guide says how rough what it shows is, as a mirror's does.
bool IsDoorway(vec4 guide) {
	return guide.w > 0.0 && guide.z >= SEEN_IN_MIRROR;
}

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

// What of white light a surface seen in glass or a mirror gives back, eight bits a colour in one float,
// which holds that many exactly.
float PackShare(vec3 share) {
	uvec3 bits = uvec3(clamp(share, 0.0, 1.0) * 255.0 + 0.5);
	return float(bits.r << 16 | bits.g << 8 | bits.b);
}
vec3 UnpackShare(float packed_) {
	uint bits = uint(packed_);
	return vec3(bits >> 16, bits >> 8 & 255u, bits & 255u) / 255.0;
}
