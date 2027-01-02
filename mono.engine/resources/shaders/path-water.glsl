// Water as rays meet it: a flat body of the size and depth its author gave it, with the waves
// and the colours the rasteriser draws it with. See `RayWater.hpp`, which packs the rows.
//
// The waves only tilt the surface where a ray meets it. How high they are would have to be
// searched for along the ray, for a difference one hardly sees in glass or a mirror.
//
// Included by path-common.glsl, before the pile of clear things.

const int MOST_WATERS = 6;

// Matched by `RayWater` in RayWater.hpp.
struct HeldWater {
	vec4 Place;	 // the middle of the surface at rest, metres to the bed
	vec4 Axes;	 // xy its X axis over X and Z, zw its Z axis
	vec4 Extent; // xy half its size, z metres its waves fade over near its edge, w its kind
	vec4 Lost;	 // nepers a metre of each colour, and of light scattered back
	vec4 Colour; // rgb of that light, w its waves
	vec4 Wind;	 // xy over X and Z, z how strong its ripples are, w its roughness
	vec4 Flow;	 // xy the current over X and Z
};

struct HeldWave {
	vec4 Shape;
	vec4 Motion;
};

layout(set = 2, binding = 2, std140) uniform Waters {
	uvec4 Counts; // x bodies
	vec4 Clock;	  // x seconds, y rain over 10 mm/h
	HeldWater Bodies[MOST_WATERS];
	HeldWave Waves[MOST_WATERS * 16];
} waters;

// The body whose waves are asked for.
int wavesOf = 0;
#define WATER_WAVE(index) WaterWave(waters.Waves[wavesOf * 16 + index].Shape, waters.Waves[wavesOf * 16 + index].Motion)
#include "engine-water.glsl"
#include "water-common.glsl"
#include "water-micro-normal.glsl"

const float WATER_BENDS = 1.333;
// Metres a ray is taken to go in water that has no other side.
const float WATER_ENDLESS = 1e4;

vec2 WaterPlace(HeldWater body, vec2 offset) {
	return vec2(dot(offset, body.Axes.xy), dot(offset, body.Axes.zw));
}

// From where to where a ray is in a body, the second before the first when it is not.
vec2 WaterSpan(HeldWater body, vec3 origin, vec3 direction) {
	const vec2 MISSES = vec2(1e30, -1e30);
	int kind = int(body.Extent.w);
	float over = origin.y - body.Place.y;
	vec2 span = vec2(-1e30, 1e30);
	if (kind == WATER_OCEAN) {
		// The sea goes down to whatever ground there is.
		if (abs(direction.y) < 1e-9) return over < 0.0 ? span : MISSES;
		float at = -over / direction.y;
		return direction.y < 0.0 ? vec2(at, 1e30) : vec2(-1e30, at);
	}
	if (abs(direction.y) < 1e-9) {
		if (over >= 0.0 || over <= -body.Place.w) return MISSES;
	} else {
		vec2 at = vec2(-over, -over - body.Place.w) / direction.y;
		span = vec2(min(at.x, at.y), max(at.x, at.y));
	}
	vec2 from = WaterPlace(body, origin.xz - body.Place.xz), along = WaterPlace(body, direction.xz);
	if (kind == WATER_ELLIPSE) {
		from /= body.Extent.xy;
		along /= body.Extent.xy;
		float a = dot(along, along), b = dot(from, along), c = dot(from, from) - 1.0;
		if (a < 1e-12) return c < 0.0 ? span : MISSES;
		float inside = b * b - a * c;
		if (inside <= 0.0) return MISSES;
		float root = sqrt(inside);
		return vec2(max(span.x, (-b - root) / a), min(span.y, (root - b) / a));
	}
	for (int axis = 0; axis < 2; ++axis) {
		if (abs(along[axis]) < 1e-9) {
			if (abs(from[axis]) >= body.Extent[axis]) return MISSES;
			continue;
		}
		vec2 at = vec2(-body.Extent[axis] - from[axis], body.Extent[axis] - from[axis]) / along[axis];
		span = vec2(max(span.x, min(at.x, at.y)), min(span.y, max(at.x, at.y)));
	}
	return span;
}

// The bodies a place is in, a bit each.
uint WatersRound(vec3 place) {
	uint round_ = 0u;
	for (int index = 0; index < int(waters.Counts.x); ++index) {
		HeldWater body = waters.Bodies[index];
		float under = body.Place.y - place.y;
		int kind = int(body.Extent.w);
		if (under <= 0.0 || (kind != WATER_OCEAN && under >= body.Place.w)) continue;
		if (WaterEdgeOf(kind, body.Extent.xy, WaterPlace(body, place.xz - body.Place.xz)) > 0.0) round_ |= 1u << index;
	}
	return round_;
}

// The way out of a body where a ray meets its border, waves and ripples included.
//
// @param pixel Metres a pixel of the picture covers there.
// @param level Takes the same without them.
vec3 WaterOutwards(int index, vec3 place, vec3 direction, float pixel, out vec3 level) {
	HeldWater body = waters.Bodies[index];
	int kind = int(body.Extent.w);
	vec2 local = WaterPlace(body, place.xz - body.Place.xz);
	float edge = WaterEdgeOf(kind, body.Extent.xy, local);
	float under = abs(place.y - body.Place.y);
	float bed = kind == WATER_OCEAN ? 1e30 : abs(place.y - body.Place.y + body.Place.w);
	if (under > min(bed, abs(edge))) {
		vec2 side = bed < abs(edge) ? vec2(0.0)
			: kind == WATER_ELLIPSE ? local / (body.Extent.xy * body.Extent.xy)
			: abs(local.x) / body.Extent.x > abs(local.y) / body.Extent.y ? vec2(sign(local.x), 0.0)
																		   : vec2(0.0, sign(local.y));
		side = body.Axes.xy * side.x + body.Axes.zw * side.y;
		return level = side == vec2(0.0) ? vec3(0.0, -1.0, 0.0) : normalize(vec3(side.x, 0.0, side.y));
	}
	level = vec3(0.0, 1.0, 0.0);
	// The pixel's shape on the water, as `WaterGrain` and `WaterFootprint` have it.
	vec2 away = direction.xz / max(length(direction.xz), 1e-4);
	float footprint = pixel / max(abs(direction.y), 0.08);
	wavesOf = index;
	vec3 normal = WaterWaves(place.xz, int(body.Colour.w), WaterShoreFade(edge, body.Extent.z),
		vec4(away, footprint, min(3.0 * pixel, footprint)), 0.0).Normal;
	float hidden;
	return WaterMicroNormal(place, normal, body.Flow.xy, vec3(0.0), body.Wind.xy, waters.Clock.y, waters.Clock.x,
		pixel / max(abs(direction.y), 0.0005), body.Wind.z, hidden);
}
