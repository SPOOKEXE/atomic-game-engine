// What a caster depth pass draws with: `ShadowCasterUniforms`.
#include "eye-place.glsl"

layout(set = 1, binding = 0) uniform Light {
	mat4 ViewProjection;
	// The centre of the part a lamp sits inside, and how near an instance's
	// centre must be to it to be that part. A zero w leaves no instance out.
	vec4 Housing;
	PassAnchor Anchor;
} light;

// Where a caster's vertex lands in the map, `offset` from the instance's place. The
// lamp's own housing collapses to a point behind the far plane, so it does not shut its
// light in.
vec4 CasterPosition(vec3 centre, vec3 offset) {
	if (light.Housing.w > 0.0 && distance(centre, light.Housing.xyz) < light.Housing.w)
		return vec4(0.0, 0.0, 2.0, 1.0);
	return ClipOfSeen(light.ViewProjection, light.Anchor, SeenFrom(light.Anchor, centre, offset));
}
