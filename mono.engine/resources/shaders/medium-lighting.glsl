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

// The summed unoccluded local light at `world`.
vec3 MediumLocalLight(vec3 world) {
	vec3 total = vec3(0.0);
	for (int index = 0; index < MAX_LIGHTS; index++) {
		if (index >= int(mediumLights.Count.x)) break;
		float falloff = MediumLightFalloff(index, world);
		if (falloff > 0.0) total += mediumLights.Colour[index].rgb * falloff;
	}
	return total;
}
