// What a caster depth pass draws with: `ShadowCasterUniforms`.

layout(set = 1, binding = 0) uniform Light {
	mat4 ViewProjection;
	// The centre of the part a lamp sits inside, and how near an instance's
	// centre must be to it to be that part. A zero w leaves no instance out.
	vec4 Housing;
} light;

// Where a caster's vertex lands in the map. The lamp's own housing collapses to
// a point behind the far plane, so it does not shut its light in.
vec4 CasterPosition(vec3 world, vec3 centre) {
	if (light.Housing.w > 0.0 && distance(centre, light.Housing.xyz) < light.Housing.w)
		return vec4(0.0, 0.0, 2.0, 1.0);
	return light.ViewProjection * vec4(world, 1.0);
}
