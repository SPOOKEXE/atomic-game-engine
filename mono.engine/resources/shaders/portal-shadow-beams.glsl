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
	// The outer map, as wide as far woods cast. A region of zero while there is none.
	mat4 SunOuter;
	vec4 SunOuterRegion;
	// The fine map close round the eye. A region of zero while there is none.
	mat4 SunFine;
	vec4 SunFineRegion;
} beams;

#include "sun-cascade-coverage.glsl"
#include "engine-place.glsl"
#include "sun-margin.glsl"

// What one of these maps says of a receiver, 1 where it does not reach.
//
// A texel is a metre and more, and meets a crown of small leaves at one point: of four texels
// the shade would be patches of chance, which show where the near map takes over.
//
// @param normal The receiver's, of either side.
// @param apart  See `SunTexelsBlended`.
float SunWideLit(mat4 light, vec4 region, vec3 world, vec3 normal, float apart) {
	vec3 projected = (light * vec4(world, 1.0)).xyz;
	if (any(greaterThan(abs(projected.xy), vec2(1.0))) || projected.z > 1.0) return 1.0;
	float texel = beams.SunCascade.y;
	return SunTexelsBlended(
		beamMap, region, SunReceiver(light, projected, normal, texel), SunFacing(light, normal), texel, apart
	);
}

float SunWideLit(mat4 light, vec4 region, vec3 world, vec3 normal) {
	return SunWideLit(light, region, world, normal, 1.0);
}

// The sun's visibility once the wide maps are folded in.
//
// While the cascade is live the world's own map is the near one, fitted to a cube
// around the eye. A receiver outside it reads the middle map, outside that the outer one if
// there is one, and else the whole-world far map, with a short blend across each edge. Without a cascade the near
// answer is the whole answer, and a world with fine enough a far map has no middle one.
//
// @param nearVisibility What the near map answered, 1 outside it.
// @param nearProjected  The receiver in the near map's clip space.
// @param world          The receiver.
// @param normal         Its normal, of either side.
float SunBeyondFine(float nearVisibility, vec3 nearProjected, vec3 world, vec3 normal) {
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
		if (held > 0.0) middle = SunWideLit(beams.SunMiddle, beams.SunMiddleRegion, world, normal);
	}
	float beyond = middle;
	if (held < 1.0) {
		float outer = 1.0, woods = 0.0;
		if (beams.SunOuterRegion.x > 0.0) {
			woods = SunNearCoverage((beams.SunOuter * vec4(world, 1.0)).xyz);
			if (woods > 0.0) outer = SunWideLit(beams.SunOuter, beams.SunOuterRegion, world, normal);
		}
		if (woods < 1.0)
			outer = mix(SunWideLit(beams.SunFar, beams.SunFarRegion, world, normal), outer, woods);
		beyond = mix(outer, middle, held);
	}
	return mix(beyond, nearVisibility, coverage);
}

// The same with the fine map close round the eye, which answers wherever it reaches. In a small
// world it may be there while the cascade is not.
float SunCascade(float nearVisibility, vec3 nearProjected, vec3 world, vec3 normal) {
	float held = 0.0;
	if (beams.SunFineRegion.x > 0.0) held = SunNearCoverage((beams.SunFine * vec4(world, 1.0)).xyz);
	// Its texels are small enough to blend more of them, which leaves less of the stairs of an edge.
	float fine = held > 0.0 ? SunWideLit(beams.SunFine, beams.SunFineRegion, world, normal, 2.0) : 1.0;
	if (held >= 1.0) return fine;
	return mix(SunBeyondFine(nearVisibility, nearProjected, world, normal), fine, held);
}
