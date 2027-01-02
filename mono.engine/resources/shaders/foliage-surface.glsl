// The planes `gbuffer.frag` writes, as every foliage pass fills them.
layout(location = 0) out vec4 outAlbedo;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out vec4 outMaterial;
layout(location = 3) out vec4 outEmissive;
layout(location = 4) out uint outObjectId;
layout(location = 5) out uint outSemanticId;
layout(location = 6) out uint outPartId;
layout(location = 7) out vec2 outMeshUv;

// `openness` is how much of the sky it sees, `shaded` the share of the sun the rest
// of its plant takes, and `through` the share of light that passes from behind. A leaf
// is marked for the last two by a normal alpha of 2/3 and carries `through` where
// metalness goes; see `surface-planes.glsl`.
void WriteFoliage(vec3 albedo, vec3 normal, float roughness, float openness, float shaded, float through, vec2 uv) {
	bool leaf = through > 0.0 || shaded > 0.0;
	outAlbedo = vec4(albedo, 1.0);
	outNormal = vec4(normalize(normal) * 0.5 + 0.5, leaf ? 2.0 / 3.0 : 1.0);
	outMaterial = vec4(clamp(roughness, 0.045, 1.0), clamp(through, 0.0, 1.0), openness, 0.5 - 0.5 * shaded);
	outEmissive = vec4(0.0);
	outObjectId = 0u;
	outSemanticId = 0u;
	outPartId = 0u;
	outMeshUv = uv;
}
