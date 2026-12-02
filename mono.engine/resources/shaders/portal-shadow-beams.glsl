// Directional shadow occlusion carried through local portal seams.
//
// The caller selects its sampler slot because forward materials and deferred
// lighting use different material layouts. The projection itself stays here so
// both paths map receivers back through a seam in exactly the same way.

#ifndef PORTAL_BEAM_SAMPLER_BINDING
	#error "PORTAL_BEAM_SAMPLER_BINDING must name the portal beam sampler slot"
#endif

#define MAX_BEAMS 6

layout(set = 2, binding = PORTAL_BEAM_SAMPLER_BINDING) uniform sampler2D beamMap;

layout(set = 3, binding = 2) uniform Beams {
	mat4 Light[MAX_BEAMS];
	mat4 Back[MAX_BEAMS];
	// xyz the near pane normal, w its offset along that normal.
	vec4 Plane[MAX_BEAMS];
	// xy the atlas scale, zw the atlas offset.
	vec4 Region[MAX_BEAMS];
	// x the number of live portal beams.
	vec4 Count;
	// The far sun cascade, in the same atlas. See `SunCascade` below.
	mat4 SunFar;
	// xy the atlas scale, zw the atlas offset.
	vec4 SunFarRegion;
	// x 1 while the cascade is live. y one far-map texel in its own 0..1.
	vec4 SunCascade;
} beams;

#include "sun-cascade-coverage.glsl"

// The sun's visibility once the far cascade is folded in.
//
// While the cascade is live the world's own map is the near cascade, fitted to
// a cube around the eye. A receiver outside it reads the whole-world far map
// instead, with a short blend across the near map's edge. Without a cascade the
// near answer is the whole answer.
//
// @param nearVisibility What the near map answered, 1 outside it.
// @param nearProjected  The receiver in the near map's clip space.
// @param world          The receiver.
// @param slope          1 - N.L, for the same bias the near lookup uses.
float SunCascade(float nearVisibility, vec3 nearProjected, vec3 world, float slope) {
	if (beams.SunCascade.x < 0.5) {
		return nearVisibility;
	}
	float coverage = SunNearCoverage(nearProjected);
	if (coverage >= 1.0) {
		return nearVisibility;
	}

	vec4 lightPosition = beams.SunFar * vec4(world, 1.0);
	vec3 projected = lightPosition.xyz / max(lightPosition.w, 1e-6);
	vec2 uv = vec2(projected.x * 0.5 + 0.5, 0.5 - projected.y * 0.5);
	float far = 1.0;
	if (uv.x >= 0.0 && uv.x <= 1.0 && uv.y >= 0.0 && uv.y <= 1.0 && projected.z <= 1.0) {
		float bias = 0.0015 + 0.0045 * slope;
		float texel = beams.SunCascade.y;
		// Taps stay inside the cascade's own block so none reads a beam tile.
		vec2 lowest = vec2(texel);
		vec2 highest = vec2(1.0 - texel);
		float lit = 0.0;
		for (int index = 0; index < 4; index++) {
			vec2 offset = vec2((index & 1) == 0 ? -0.5 : 0.5, (index & 2) == 0 ? -0.5 : 0.5) * texel;
			vec2 tap = clamp(uv + offset, lowest, highest);
			float closest = texture(beamMap, tap * beams.SunFarRegion.xy + beams.SunFarRegion.zw).r;
			lit += (projected.z - bias) <= closest ? 1.0 : 0.0;
		}
		far = lit * 0.25;
	}
	return mix(far, nearVisibility, coverage);
}

// Returns the directional visibility carried through every portal that reaches
// this receiver. A receiver already in the source room stays with the native
// shadow map, so only its mapped point beyond a source pane can lower the term.
float PortalBeamFactor(vec3 world) {
	float lit = 1.0;
	int count = int(beams.Count.x);
	for (int index = 0; index < MAX_BEAMS; index++) {
		if (index >= count) {
			break;
		}

		vec4 back = beams.Back[index] * vec4(world, 1.0);
		vec3 near = back.xyz / max(back.w, 1e-6);
		// A mapped receiver beyond the source pane is in the destination room.
		// A point on its source side stays with the native directional map.
		if (dot(near, beams.Plane[index].xyz) <= beams.Plane[index].w) {
			continue;
		}

		vec4 lightPosition = beams.Light[index] * vec4(near, 1.0);
		vec3 projected = lightPosition.xyz / max(lightPosition.w, 1e-6);
		if (projected.z > 1.0 || projected.z < 0.0) {
			continue;
		}

		vec2 uv = vec2(projected.x * 0.5 + 0.5, 0.5 - projected.y * 0.5);
		if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
			continue;
		}
		vec2 atlas = uv * beams.Region[index].xy + beams.Region[index].zw;
		float closest = texture(beamMap, atlas).r;
		lit = min(lit, (projected.z - 0.0025) <= closest ? 1.0 : 0.0);
	}
	return lit;
}
