// Local lights for things with no surface normal: participating media
// (volumes, clouds) and camera-facing particles.
//
// The includer defines MEDIUM_LIGHTS_BINDING to the fragment uniform slot the
// pass pushes `LightUniforms` into. The block layout matches `surface-shading.glsl`
// so the same C++ struct feeds both.

#ifndef MAX_LIGHTS
	#define MAX_LIGHTS 16
#endif

layout(set = 3, binding = MEDIUM_LIGHTS_BINDING) uniform MediumLights {
	vec4 Position[MAX_LIGHTS];
	vec4 Colour[MAX_LIGHTS];
	vec4 Direction[MAX_LIGHTS];
	vec4 Count;
	vec4 SeamCentre[2];
	vec4 SeamOutward[2];
	vec4 SeamFirst[2];
	vec4 SeamSecond[2];
	vec4 SeamAtlas[2];
} mediumLights;

// How much of light `index` reaches `world`, before any occlusion: the windowed
// inverse square and the soft spot cone the surface path uses, with no Lambert
// term because a medium scatters the same in every direction.
float MediumLightFalloff(int index, vec3 world) {
	vec3 offset = mediumLights.Position[index].xyz - world;
	float range = mediumLights.Position[index].w;
	float distanceToLight = length(offset);
	if (range <= 0.0 || distanceToLight > range) return 0.0;
	float ratio = distanceToLight / range;
	float window = max(1.0 - ratio * ratio, 0.0);
	float falloff = window * window / (1.0 + distanceToLight * distanceToLight);
	float cosine = mediumLights.Direction[index].w;
	if (cosine > -1.0) {
		float aligned = dot(-offset / max(distanceToLight, 1e-4), normalize(mediumLights.Direction[index].xyz));
		if (aligned < cosine) return 0.0;
		falloff *= smoothstep(cosine, mix(cosine, 1.0, 0.1), aligned);
	}
	return falloff;
}

#ifdef MEDIUM_SHADOW_BINDING
// The particle shadow atlas `RecordParticleShadowAtlas` fills: one tile per
// cube face (column) and light row (row). The includer also defines
// MEDIUM_SHADOW_SAMPLER to the sampler slot holding it.
layout(set = 3, binding = MEDIUM_SHADOW_BINDING) uniform MediumShadows {
	vec4 Near[MAX_LIGHTS];
	vec4 Atlas;
} mediumShadows;
layout(set = 2, binding = MEDIUM_SHADOW_SAMPLER) uniform sampler2D mediumShadowAtlas;

// How much of light `index` reaches `world` past the scene's casters. The
// face views match `LocalShadowFace` on the C++ side: glm's right-handed
// look-at and zero-to-one perspective, rebuilt here from the light row.
float MediumShadowVisibility(int index, vec3 world) {
	if (mediumShadows.Atlas.x < 0.5 || mediumShadows.Near[index].y < 0.5) return 1.0;
	vec3 eye = mediumLights.Position[index].xyz;
	float range = mediumLights.Position[index].w;
	float near = clamp(mediumShadows.Near[index].x, 0.05, max(range * 0.5, 0.05));
	vec3 offset = world - eye;
	vec3 forward;
	vec3 up;
	float tanHalf;
	int face = 0;
	if (mediumLights.Direction[index].w <= -1.0) {
		vec3 axis = abs(offset);
		if (axis.x >= axis.y && axis.x >= axis.z) {
			face = offset.x >= 0.0 ? 0 : 1;
			forward = vec3(sign(offset.x + 1e-9), 0.0, 0.0);
			up = vec3(0.0, -1.0, 0.0);
		} else if (axis.y >= axis.z) {
			face = offset.y >= 0.0 ? 2 : 3;
			forward = vec3(0.0, sign(offset.y + 1e-9), 0.0);
			up = vec3(0.0, 0.0, offset.y >= 0.0 ? 1.0 : -1.0);
		} else {
			face = offset.z >= 0.0 ? 4 : 5;
			forward = vec3(0.0, 0.0, sign(offset.z + 1e-9));
			up = vec3(0.0, -1.0, 0.0);
		}
		tanHalf = 1.0;
	} else {
		forward = normalize(mediumLights.Direction[index].xyz);
		up = abs(forward.y) > 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
		float cosine = clamp(mediumLights.Direction[index].w, -0.999, 0.999);
		tanHalf = tan(acos(cosine));
	}
	vec3 side = normalize(cross(forward, up));
	vec3 trueUp = cross(side, forward);
	vec3 view = vec3(dot(side, offset), dot(trueUp, offset), -dot(forward, offset));
	if (view.z >= -near) return 1.0;
	float w = -view.z;
	vec2 ndc = view.xy / (tanHalf * w);
	float depth = (range * view.z / (near - range) - range * near / (range - near)) / w;
	vec2 uv = vec2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
	if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))) || depth > 1.0) return 1.0;
	// Kept a texel inside the tile so filtering never reads a neighbour.
	vec2 texel = mediumShadows.Atlas.yz;
	vec2 tile = vec2(1.0 / 6.0, 1.0 / float(MAX_LIGHTS));
	vec2 local = clamp(uv * tile, texel, tile - texel);
	vec2 atlasUv = vec2(float(face), float(index)) * tile + local;
	return depth - 0.002 <= texture(mediumShadowAtlas, atlasUv).r ? 1.0 : 0.0;
}
#else
float MediumShadowVisibility(int index, vec3 world) {
	return 1.0;
}
#endif

// The summed local light at `world`, shadowed by the scene's casters when the
// includer binds the particle shadow atlas.
vec3 MediumLocalLight(vec3 world) {
	vec3 total = vec3(0.0);
	for (int index = 0; index < MAX_LIGHTS; index++) {
		if (index >= int(mediumLights.Count.x)) break;
		float falloff = MediumLightFalloff(index, world);
		if (falloff > 0.0) total += mediumLights.Colour[index].rgb * falloff * MediumShadowVisibility(index, world);
	}
	return total;
}
