// The sun's wide maps, read from the shared shadow atlas.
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
	// x 1 while the cascade is live. y one texel of a wide map in its own 0..1.
	// z 1 while the middle map is live.
	vec4 SunCascade;
	// The middle map, and where it sits like `SunFarRegion`.
	mat4 SunMiddle;
	vec4 SunMiddleRegion;
} beams;

#include "sun-cascade-coverage.glsl"

// What one of the wide maps says of a receiver, 1 where it does not reach.
//
// The bias is counted in texels, because a wide map is as deep as it is wide: a fixed
// share of the depth is thirty metres in a world of sixteen kilometres, and nothing
// smaller than that would shadow the ground it stands on. The four taps read up to one
// texel to either side, and over so far a slanted surface rises by the slant.
//
// @param projected The receiver in the map's clip space.
// @param slope     1 - N.L.
float SunWideLit(vec3 projected, vec4 region, float slope) {
	vec2 uv = vec2(projected.x * 0.5 + 0.5, 0.5 - projected.y * 0.5);
	if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0 || projected.z > 1.0) return 1.0;
	float texel = beams.SunCascade.y;
	float facing = clamp(1.0 - slope, 0.1, 1.0);
	float slant = sqrt(1.0 - facing * facing) / facing;
	float bias = texel * min(0.5 + 1.5 * slant, 12.0);
	// Taps stay inside the map's own block.
	vec2 lowest = vec2(texel);
	vec2 highest = vec2(1.0 - texel);
	float lit = 0.0;
	for (int index = 0; index < 4; index++) {
		vec2 offset = vec2((index & 1) == 0 ? -0.5 : 0.5, (index & 2) == 0 ? -0.5 : 0.5) * texel;
		vec2 tap = clamp(uv + offset, lowest, highest);
		float closest = texture(beamMap, tap * region.xy + region.zw).r;
		lit += (projected.z - bias) <= closest ? 1.0 : 0.0;
	}
	return lit * 0.25;
}

// The sun's visibility once the wide maps are folded in.
//
// While the cascade is live the world's own map is the near one, fitted to a cube
// around the eye. A receiver outside it reads the middle map, and outside that the
// whole-world far map, with a short blend across each edge. Without a cascade the near
// answer is the whole answer, and a world with fine enough a far map has no middle one.
//
// @param nearVisibility What the near map answered, 1 outside it.
// @param nearProjected  The receiver in the near map's clip space.
// @param world          The receiver.
// @param slope          1 - N.L.
float SunCascade(float nearVisibility, vec3 nearProjected, vec3 world, float slope) {
	if (beams.SunCascade.x < 0.5) {
		return nearVisibility;
	}
	float coverage = SunNearCoverage(nearProjected);
	if (coverage >= 1.0) {
		return nearVisibility;
	}
	float middle = 1.0, held = 0.0;
	if (beams.SunCascade.z > 0.5) {
		vec3 projected = (beams.SunMiddle * vec4(world, 1.0)).xyz;
		held = SunNearCoverage(projected);
		if (held > 0.0) middle = SunWideLit(projected, beams.SunMiddleRegion, slope);
	}
	float beyond = middle;
	if (held < 1.0)
		beyond = mix(SunWideLit((beams.SunFar * vec4(world, 1.0)).xyz, beams.SunFarRegion, slope), middle, held);
	return mix(beyond, nearVisibility, coverage);
}
