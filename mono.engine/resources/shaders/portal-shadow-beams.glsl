// The far sun cascade, read from the shared shadow atlas.
//
// The caller selects its sampler slot because forward materials and deferred
// lighting use different material layouts. The `Beams` block keeps its layout
// because authored shaders declare it: the `Light`, `Back`, `Plane` and
// `Region` arrays and `Count` are unused and always zero.

#ifndef PORTAL_BEAM_SAMPLER_BINDING
	#error "PORTAL_BEAM_SAMPLER_BINDING must name the portal beam sampler slot"
#endif

// A compute shader names its own sets.
#ifndef PORTAL_BEAM_SAMPLER_SET
	#define PORTAL_BEAM_SAMPLER_SET 2
	#define PORTAL_BEAM_UNIFORM_SET 3
	#define PORTAL_BEAM_UNIFORM_BINDING 2
#endif

#define MAX_BEAMS 6

layout(set = PORTAL_BEAM_SAMPLER_SET, binding = PORTAL_BEAM_SAMPLER_BINDING) uniform sampler2D beamMap;

layout(set = PORTAL_BEAM_UNIFORM_SET, binding = PORTAL_BEAM_UNIFORM_BINDING) uniform Beams {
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
		// Taps stay inside the cascade's own block.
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
