// The planes `gbuffer.frag` writes, as every foliage pass fills them.
layout(location = 0) out vec4 outAlbedo;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out vec4 outMaterial;
layout(location = 3) out vec4 outEmissive;
layout(location = 4) out uint outObjectId;
layout(location = 5) out uint outSemanticId;
layout(location = 6) out uint outPartId;
layout(location = 7) out vec2 outMeshUv;

// Whether the fade between two levels gives this pixel to the other one.
//
// Interleaved gradient noise. Both levels of a plant read the same value here,
// so together they cover every pixel once.
bool FoliageFaded(uint fade) {
	if (fade == 0u) return false;
	float noise = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
	bool below = noise * 63.0 < float(fade & 63u);
	return below != ((fade & 64u) != 0u);
}

// `openness` is how much of the sky it sees, and `through` the share of light
// that passes from behind. A leaf is marked for
// it by a normal alpha of 2/3 and carries it where metalness goes; see
// `surface-planes.glsl`.
void WriteFoliage(vec3 albedo, vec3 normal, float roughness, float openness, float through, vec2 uv) {
	outAlbedo = vec4(albedo, 1.0);
	outNormal = vec4(normalize(normal) * 0.5 + 0.5, through > 0.0 ? 2.0 / 3.0 : 1.0);
	outMaterial = vec4(clamp(roughness, 0.045, 1.0), clamp(through, 0.0, 1.0), openness, 0.5);
	outEmissive = vec4(0.0);
	outObjectId = 0u;
	outSemanticId = 0u;
	outPartId = 0u;
	outMeshUv = uv;
}
