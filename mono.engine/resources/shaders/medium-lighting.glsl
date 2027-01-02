// Local lights for things with no surface normal: participating media
// (volumes, clouds) and camera-facing particles.
//
// The includer defines MEDIUM_LIGHTS_BINDING to the uniform slot the pass pushes
// `LightUniforms` into. The block layout matches `surface-shading.glsl` so the
// same C++ struct feeds both. One whose own block has them defines `mediumLights` as what they are
// called there.
//
// Fragment stages take samplers in set 2 and uniforms in set 3; a compute
// includer defines MEDIUM_SAMPLER_SET 0 and MEDIUM_UNIFORM_SET 2.

#ifndef MAX_LIGHTS
	#define MAX_LIGHTS 16
#endif

#ifndef MEDIUM_UNIFORM_SET
	#define MEDIUM_UNIFORM_SET 3
#endif
#ifndef MEDIUM_SAMPLER_SET
	#define MEDIUM_SAMPLER_SET 2
#endif

#ifndef mediumLights
layout(set = MEDIUM_UNIFORM_SET, binding = MEDIUM_LIGHTS_BINDING) uniform MediumLights {
	vec4 Position[MAX_LIGHTS];
	vec4 Colour[MAX_LIGHTS];
	vec4 Direction[MAX_LIGHTS];
	vec4 Count;
} mediumLights;
#endif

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

// The part of `enter` to `exit` along a unit ray that light `index` can reach:
// inside its range, and for a spot inside its cone. False when there is none.
bool MediumLightInterval(int index, vec3 origin, vec3 ray, inout float enter, inout float exit) {
	vec3 offset = origin - mediumLights.Position[index].xyz;
	float range = mediumLights.Position[index].w;
	float along = dot(offset, ray);
	float reach = range * range - dot(offset, offset) + along * along;
	if (range <= 0.0 || reach <= 0.0) return false;
	reach = sqrt(reach);
	enter = max(enter, -along - reach);
	exit = min(exit, -along + reach);
	if (exit <= enter) return false;
	float cosine = mediumLights.Direction[index].w;
	if (cosine <= -1.0) return true;
	// A point is in the cone when it is ahead of the lamp and the square of its
	// forward part is at least cosine squared of its own square.
	vec3 forward = normalize(mediumLights.Direction[index].xyz);
	float squared = cosine > 0.0 ? cosine * cosine : 0.0;
	float rayForward = dot(ray, forward);
	float offsetForward = dot(offset, forward);
	float a = rayForward * rayForward - squared;
	float b = rayForward * offsetForward - squared * along;
	float c = offsetForward * offsetForward - squared * dot(offset, offset);
	if (abs(a) < 1e-6) {
		// The ray runs along the cone's side, so it crosses it once.
		if (abs(b) < 1e-6) return c >= 0.0 && offsetForward > 0.0;
		float crossing = -0.5 * c / b;
		if (b > 0.0) enter = max(enter, crossing);
		else exit = min(exit, crossing);
	} else {
		float discriminant = b * b - a * c;
		if (discriminant < 0.0) return false;
		float root = sqrt(discriminant);
		float first = min((-b - root) / a, (-b + root) / a);
		float second = max((-b - root) / a, (-b + root) / a);
		if (a < 0.0) {
			enter = max(enter, first);
			exit = min(exit, second);
		} else if (rayForward > 0.0) {
			enter = max(enter, second);
		} else {
			exit = min(exit, first);
		}
	}
	return exit > enter && offsetForward + rayForward * 0.5 * (enter + exit) > 0.0;
}

// The mean of `MediumLightFalloff` over `enter` to `exit` along a unit ray, and
// `at`, the distance whose shadow stands for the whole stretch. A march whose
// steps are longer than a lamp is wide would miss it between two samples, so the
// inverse square is integrated in closed form instead.
float MediumLightSegment(int index, vec3 origin, vec3 ray, float enter, float exit, out float at) {
	float span = exit - enter;
	at = 0.5 * (enter + exit);
	if (!MediumLightInterval(index, origin, ray, enter, exit)) return 0.0;
	vec3 offset = origin - mediumLights.Position[index].xyz;
	float range = mediumLights.Position[index].w;
	float nearest = -dot(offset, ray);
	bool spot = mediumLights.Direction[index].w > -1.0;
	// The closest approach may lie on a cone's edge, so a spot uses the middle.
	at = spot ? 0.5 * (enter + exit) : clamp(nearest, enter, exit);
	vec3 closest = offset + ray * clamp(nearest, enter, exit);
	float missed = dot(offset, offset) - nearest * nearest;
	float width = sqrt(1.0 + max(missed, 0.0));
	float integral = (atan((exit - nearest) / width) - atan((enter - nearest) / width)) / width;
	float window = max(1.0 - dot(closest, closest) / (range * range), 0.0);
	float falloff = window * window * integral / max(span, 1e-4);
	if (spot) {
		vec3 point = offset + ray * at;
		float cosine = mediumLights.Direction[index].w;
		float aligned = dot(point / max(length(point), 1e-4), normalize(mediumLights.Direction[index].xyz));
		falloff *= smoothstep(cosine, mix(cosine, 1.0, 0.1), aligned);
	}
	return falloff;
}

#ifdef MEDIUM_SHADOW_BINDING
// The local shadow atlas `RecordLocalShadowAtlas` fills: one tile per
// cube face (column) and light row (row). The includer also defines
// MEDIUM_SHADOW_SAMPLER to the sampler slot holding it.
layout(set = MEDIUM_UNIFORM_SET, binding = MEDIUM_SHADOW_BINDING) uniform MediumShadows {
	vec4 Near[MAX_LIGHTS];
	vec4 Atlas;
} mediumShadows;
layout(set = MEDIUM_SAMPLER_SET, binding = MEDIUM_SHADOW_SAMPLER) uniform sampler2D mediumShadowAtlas;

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
// includer binds the local shadow atlas.
vec3 MediumLocalLight(vec3 world) {
	vec3 total = vec3(0.0);
	for (int index = 0; index < MAX_LIGHTS; index++) {
		if (index >= int(mediumLights.Count.x)) break;
		float falloff = MediumLightFalloff(index, world);
		if (falloff > 0.0) total += mediumLights.Colour[index].rgb * falloff * MediumShadowVisibility(index, world);
	}
	return total;
}
