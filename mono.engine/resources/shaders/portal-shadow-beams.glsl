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
#include "sun-margin.glsl"

// What one of the wide maps says of a receiver, 1 where it does not reach.
//
// Each of the four texels around it is compared by itself and the answers are blended.
// Depths are not: where rays shade the ground the map holds plants alone, and a leaf
// blended with the empty texel beside it lies far behind the ground.
//
// @param normal The receiver's, of either side.
float SunWideLit(mat4 light, vec4 region, vec3 world, vec3 normal) {
	vec3 projected = (light * vec4(world, 1.0)).xyz;
	if (any(greaterThan(abs(projected.xy), vec2(1.0))) || projected.z > 1.0) return 1.0;
	float texel = beams.SunCascade.y;
	vec3 at = SunReceiver(light, projected, normal, texel);
	// Counted in texels of this map, from the middle of its first one.
	vec2 own = vec2(at.x * 0.5 + 0.5, 0.5 - at.y * 0.5) / texel - 0.5;
	vec2 share = fract(own);
	// The corner the four meet at, where rounding cannot pick others. They stay inside
	// the map's own block.
	vec2 corner = clamp(floor(own) + 1.0, vec2(1.0), vec2(1.0 / texel - 1.0));
	// Where the receiver's own plane lies nearer to the sun at one of them than here, it
	// is compared there, so that a slope does not shade itself. Where it lies deeper it is
	// not: below the foot of a wall there is the floor, and no wall.
	vec3 facing = SunFacing(light, normal);
	vec2 slope = vec2(-facing.x, facing.y) / (abs(facing.z) < 0.01 ? 0.01 : facing.z) * texel;
	vec4 receiver = at.z + min(slope.x * (vec4(0.0, 1.0, 1.0, 0.0) - share.x) +
		slope.y * (vec4(1.0, 1.0, 0.0, 0.0) - share.y), 0.0);
	vec4 lit = step(receiver, textureGather(beamMap, corner * texel * region.xy + region.zw));
	vec2 across = mix(lit.wx, lit.zy, share.x);
	return mix(across.x, across.y, share.y);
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
// @param normal         Its normal, of either side.
float SunCascade(float nearVisibility, vec3 nearProjected, vec3 world, vec3 normal) {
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
	if (held < 1.0)
		beyond = mix(SunWideLit(beams.SunFar, beams.SunFarRegion, world, normal), middle, held);
	return mix(beyond, nearVisibility, coverage);
}
