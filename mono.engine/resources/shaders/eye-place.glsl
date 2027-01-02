// Vertices placed from the eye and not from the origin of the world, `PassAnchor` in
// SceneDepth.hpp. A sum of world places kilometres out rounds each vertex by up to a
// millimetre and each its own way, so sheets that lie closer than that trade places.
// The passes that draw one thing twice and compare depths go through here with the same
// matrix, so they round alike.
#ifndef EYE_PLACE
#define EYE_PLACE
struct PassAnchor {
	// A place near the eye. w: 1 for a pass that wants colours without the instance's tint.
	vec4 Place;
	// Where the matrix puts it.
	vec4 Clip;
};

bool AnchorLeavesTint(PassAnchor anchor) {
	return anchor.Place.w > 0.5;
}

// @param place Where the thing is in the world.
// @param offset From there to the vertex.
vec3 SeenFrom(PassAnchor anchor, vec3 place, vec3 offset) {
	precise vec3 seen = (place - anchor.Place.xyz) + offset;
	return seen;
}

// The clip position of what `SeenFrom` gives.
vec4 ClipOfSeen(mat4 viewProjection, PassAnchor anchor, vec3 seen) {
	precise vec4 clip = viewProjection * vec4(seen, 0.0) + anchor.Clip;
	return clip;
}
#endif
