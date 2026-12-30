// The local fog volumes and cloud density field `volume.frag` marches.

#ifndef MAX_VOLUMES
#define MAX_VOLUMES 8
#endif

#include "projection.glsl"
#include "weather-vortex.glsl"
#include "medium-scatter.glsl"

// rgb: light the media scatter toward the eye. a: transmittance to the surface.
layout(location = 0) out vec4 outMedium;

layout(set = 2, binding = 0) uniform sampler2D depthImage;

struct Volume {
	// xyz: centre. w: fraction of each local half extent used to soften the edge.
	vec4 Origin;
	vec4 AxisX;
	// xyz: local +Y axis. w: 1 when the medium follows its vortex's cloud, 2 its debris.
	vec4 AxisY;
	// xyz: local +Z axis. w: local Z half extent.
	vec4 AxisZ;
	// rgb: scattering colour. w: density multiplier.
	vec4 ColourDensity;
	// x: extinction. y: noise scale. z: noise strength. w: seed.
	vec4 ExtinctionNoise;
	// x: march steps. y: shadow steps. z: X half extent. w: Y half extent.
	vec4 Steps;
	// x: how far light spreads, 0 to 1.
	vec4 Scatter;
};

struct CloudNode {
	uvec4 ChildrenLow;
	uvec4 ChildrenHigh;
	vec4 Values;
};

// The weather before the same depth, light and transmittance, where `VolumeCount.y` is over 0.
layout(set = 2, binding = 2) uniform sampler2D weatherImage;

// SDL places storage buffers after every sampler: depth, shadow atlas, weather.
layout(set = 2, binding = 3, std430) readonly buffer CloudNodes {
	CloudNode nodes[];
} cloud;
// `render::LampGlow`, a shared-exponent colour for each cell.
layout(set = 2, binding = 4, std430) readonly buffer LampGlow {
	uint cells[];
} glow;

layout(set = 3, binding = 0) uniform Pass {
	mat4 InverseViewProjection;
	mat4 LightViewProjection;
	vec4 Planes;
	vec4 Target;
	vec4 Direction;
	vec4 Ambient;
	vec4 OutdoorAmbient;
	vec4 Direct;
	vec4 Eye;
	vec4 CameraDepth;
	vec4 FogColour;
	vec4 Fog;
	vec4 Shadow;
	// `CrownFrame`.
	vec4 Crowns[4];
	Volume Volumes[MAX_VOLUMES];
	// x: how many. yz: the share of `weatherImage` that is filled, or 0 without one. w: 1 where
	// the depth image has the size of the media.
	vec4 VolumeCount;
	vec4 CloudMinimumNodeCount;
	vec4 CloudSizeDepth;
	vec4 CloudCentreEnabled;
	// xyz: the corner of the first glow cell. w: how wide a cell is, or zero without a grid.
	vec4 GlowMinimum;
	// xyz: glow cells along each axis.
	vec4 GlowCells;
} pass;

// The vortex each volume follows, in volume order.
layout(set = 3, binding = 3) uniform Vortices {
	VortexField Fields[MAX_VOLUMES];
} vortices;

#define MEDIUM_LIGHTS_BINDING 1
#define MEDIUM_SHADOW_BINDING 2
#define MEDIUM_SHADOW_SAMPLER 1
#include "medium-lighting.glsl"

// A value from 0 to 1 for a corner of the noise's cells. It is worked out in whole numbers, as the cells
// that share a corner have to agree on it to the last bit, or their sides show as straight steps.
float Hash(ivec3 corner) {
	uvec3 key = uvec3(corner) * uvec3(0x8da6b343u, 0xd8163841u, 0xcb1ab31fu);
	uint h = key.x ^ key.y ^ key.z;
	h ^= h >> 16;
	h *= 0x7feb352du;
	h ^= h >> 15;
	h *= 0x846ca68bu;
	return float(h >> 8) * (1.0 / 16777216.0);
}

struct NoiseCache {
	ivec3 Cell;
	float Corner000;
	float Corner100;
	float Corner010;
	float Corner110;
	float Corner001;
	float Corner101;
	float Corner011;
	float Corner111;
	bool Valid;
};

float Noise(vec3 point, inout NoiseCache cache) {
	ivec3 cell = ivec3(floor(point));
	vec3 fraction = fract(point);
	fraction = fraction * fraction * (3.0 - 2.0 * fraction);
	if (!cache.Valid || cell != cache.Cell) {
		cache.Corner000 = Hash(cell + ivec3(0, 0, 0));
		cache.Corner100 = Hash(cell + ivec3(1, 0, 0));
		cache.Corner010 = Hash(cell + ivec3(0, 1, 0));
		cache.Corner110 = Hash(cell + ivec3(1, 1, 0));
		cache.Corner001 = Hash(cell + ivec3(0, 0, 1));
		cache.Corner101 = Hash(cell + ivec3(1, 0, 1));
		cache.Corner011 = Hash(cell + ivec3(0, 1, 1));
		cache.Corner111 = Hash(cell + ivec3(1, 1, 1));
		cache.Cell = cell;
		cache.Valid = true;
	}
	float a = cache.Corner000;
	float b = cache.Corner100;
	float c = cache.Corner010;
	float d = cache.Corner110;
	float e = cache.Corner001;
	float f = cache.Corner101;
	float g = cache.Corner011;
	float h = cache.Corner111;
	float low = mix(mix(a, b, fraction.x), mix(c, d, fraction.x), fraction.y);
	float high = mix(mix(e, f, fraction.x), mix(g, h, fraction.x), fraction.y);
	return mix(low, high, fraction.z);
}

vec3 WorldAt(vec2 uv, float depth) {
	vec2 clip = vec2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
	vec4 world = pass.InverseViewProjection * vec4(clip, depth, 1.0);
	return world.xyz / max(abs(world.w), 1e-6);
}

bool Interval(Volume volume, vec3 origin, vec3 direction, float maximum, out float enter, out float exit) {
	vec3 offset = origin - volume.Origin.xyz;
	vec3 localOrigin = vec3(dot(offset, volume.AxisX.xyz), dot(offset, volume.AxisY.xyz), dot(offset, volume.AxisZ.xyz));
	vec3 localDirection = vec3(dot(direction, volume.AxisX.xyz), dot(direction, volume.AxisY.xyz), dot(direction, volume.AxisZ.xyz));
	vec3 extent = vec3(volume.Steps.z, volume.Steps.w, volume.AxisZ.w);
	if (volume.AxisX.w > 0.5) {
		// An ellipsoid is a unit sphere in extent-scaled local space. Solving its
		// ray interval here keeps the later march and self-shadow loop unchanged.
		vec3 scaledOrigin = localOrigin / extent;
		vec3 scaledDirection = localDirection / extent;
		float a = dot(scaledDirection, scaledDirection);
		float b = dot(scaledOrigin, scaledDirection);
		float c = dot(scaledOrigin, scaledOrigin) - 1.0;
		float discriminant = b * b - a * c;
		if (!(a > 0.0) || discriminant < 0.0) {
			return false;
		}
		float root = sqrt(discriminant);
		enter = max((-b - root) / a, 0.0);
		exit = min((-b + root) / a, maximum);
		return exit > enter;
	}
	vec3 inverse = 1.0 / max(abs(localDirection), vec3(1e-5)) * sign(localDirection + vec3(1e-5));
	vec3 first = (-extent - localOrigin) * inverse;
	vec3 second = (extent - localOrigin) * inverse;
	vec3 low = min(first, second);
	vec3 high = max(first, second);
	enter = max(max(low.x, low.y), max(low.z, 0.0));
	exit = min(min(high.x, high.y), min(high.z, maximum));
	return exit > enter;
}

// The thickness of a storm's lump of cloud as a share of that of its funnel.
const float LUMP_SHARE = 0.35;

// Whether a vortex that hangs from a cloud base has no cloud at a point, for two comparisons: its funnel
// is within 4.5 cores of its middle and its lump within the lowest 0.36 of the way down.
bool ClearOfCloud(VortexField field, vec3 world) {
	vec3 offset = world - field.CentreRotation.xyz;
	if (field.Cloud.w <= 0.0 || offset.y > 0.64 * field.Cloud.w) return false;
	offset.xz -= VortexCentreline(field, max(offset.y, 0.0));
	return dot(offset.xz, offset.xz) > 20.25 * field.Size.x * field.Size.x;
}

// How thick the medium of a vortex is at a point, 0 to 1, with its noise left out.
float SmoothVortexMedium(Volume volume, uint index, vec3 world) {
	if (volume.AxisY.w < 1.5 && ClearOfCloud(vortices.Fields[index], world)) return 0.0;
	VortexSample air = SampleVortex(vortices.Fields[index], world);
	if (volume.AxisY.w > 1.5) return air.Debris;
	return vortices.Fields[index].Cloud.w > 0.0 ? max(air.Funnel, LUMP_SHARE * air.Lump) : air.Condensation;
}

// Two sizes of noise at once, 0 to 1.
float Lumps(vec3 point) {
	NoiseCache cache = NoiseCache(ivec3(0), 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, false);
	float coarse = Noise(point, cache);
	cache.Valid = false;
	return 0.68 * coarse + 0.32 * Noise(point * 2.7 + 19.0, cache);
}

// Noise that a vortex carries round and up. All of it turns with the storm, and nearer the middle the
// wind draws it out further. That part starts over every few seconds, in two layers by turns, as a
// pattern which is wound up for ever ends in threads.
float CarriedLumps(VortexField field, vec3 world, float scale, float seed) {
	vec3 offset = world - field.CentreRotation.xyz;
	offset.xz -= VortexCentreline(field, max(offset.y, 0.0));
	float core = length(offset.xz) / field.Size.x;
	float drawn = min(2.0 * field.Speeds.x / (field.Size.x * (1.0 + core * core)), 1.5);
	float rise = min(0.15 * field.Speeds.z, 9.0);
	float cycle = field.Phases[1].z / 6.2831853;
	float lumps = 0.0;
	for (int layer = 0; layer < 2; layer++) {
		float part = fract(cycle + 0.5 * float(layer));
		// Radians a second is 1.7 for this phase, so a whole cycle is 3.7 seconds.
		float seconds = (part - 0.5) * 3.7;
		float angle = -field.CentreRotation.w * (field.Phases[2].z + drawn * seconds);
		float c = cos(angle);
		float s = sin(angle);
		vec3 carried = vec3(c * offset.x - s * offset.z, offset.y - rise * seconds, s * offset.x + c * offset.z);
		lumps += (1.0 - abs(2.0 * part - 1.0)) * Lumps(carried * scale + seed + 41.0 * float(layer));
	}
	return lumps;
}

// Cloud that stays thick inside and is eaten away at its edge, where the noise is high.
float Eaten(float air, float lumps, float strength) {
	return clamp((air - strength * lumps) / max(1.0 - strength, 0.1), 0.0, 1.0);
}

// How thick the medium of a vortex is, 0 to 1. The lump of cloud round a funnel is thinner than the
// funnel, its own lumps are larger and it is far more ragged. All of this goes by the vortex and by no
// box, so two volumes that share one vortex show one cloud, with no seam where they meet. `lumpy` false
// leaves the noise out, which is most of the cost, for what lies too deep in to be made out.
float VortexMedium(Volume volume, uint index, vec3 world, bool lumpy, inout float sky) {
	VortexField field = vortices.Fields[index];
	if (volume.AxisY.w < 1.5 && ClearOfCloud(field, world)) return 0.0;
	VortexSample air = SampleVortex(field, world);
	float scale = volume.ExtinctionNoise.y;
	float strength = volume.ExtinctionNoise.z;
	float seed = volume.ExtinctionNoise.w;
	if (volume.AxisY.w > 1.5) {
		if (air.Debris <= 0.0) return 0.0;
		return air.Debris * mix(1.0, lumpy ? CarriedLumps(field, world, scale, seed) : 0.5, strength);
	}
	if (field.Cloud.w <= 0.0) {
		if (air.Condensation <= 0.0) return 0.0;
		return Eaten(air.Condensation, lumpy ? CarriedLumps(field, world, scale, seed) : 0.5, strength);
	}
	float funnel = 0.0;
	float lump = 0.0;
	if (air.Funnel > 0.0) funnel = Eaten(air.Funnel, lumpy ? CarriedLumps(field, world, scale, seed) : 0.5, strength);
	// A funnel this thick hides the lump and its light, and a lump that is whole stays so whatever the noise.
	if (air.Lump > 0.0 && funnel < 2.0 * LUMP_SHARE) {
		float ragged = min(strength * 2.0, 0.8);
		// Noise of two layers and two sizes keeps near its middle, so it is drawn out to deep hollows.
		float torn = lumpy && air.Lump < 1.0 ? smoothstep(0.28, 0.7, CarriedLumps(field, world, scale * 0.3, seed)) : 0.5;
		lump = LUMP_SHARE * Eaten(air.Lump, torn, ragged);
		// The hollows lie deep in the smooth form of the lump. At its rim it is the storm cloud itself.
		sky = mix(1.0, mix(1.3, 0.45, clamp(air.Lump / ragged, 0.0, 1.0)), air.Depth);
	}
	// The funnel stands in the light that comes in under the cloud.
	if (funnel > lump) sky = mix(sky, mix(1.1, 0.55, air.Funnel), smoothstep(LUMP_SHARE, 2.0 * LUMP_SHARE, funnel));
	return max(funnel, lump);
}

// `sky` is the share of the light from all round that gets here. In cloud that hangs from a storm the
// hollows between its lumps get less than the lumps do, which is all that shows its form under an
// overcast sky. `lumpy` is that of `VortexMedium`.
float DensityAt(Volume volume, uint index, vec3 world, bool lumpy, out float sky, inout NoiseCache cache) {
	sky = 1.0;
	vec3 offset = world - volume.Origin.xyz;
	vec3 local = vec3(dot(offset, volume.AxisX.xyz), dot(offset, volume.AxisY.xyz), dot(offset, volume.AxisZ.xyz));
	float fade = 1.0;
	if (volume.Origin.w > 0.0) {
		vec3 extent = vec3(volume.Steps.z, volume.Steps.w, volume.AxisZ.w);
		float edge = volume.AxisX.w > 0.5
			? 1.0 - length(local / extent)
			: min(min(1.0 - abs(local.x) / extent.x, 1.0 - abs(local.y) / extent.y), 1.0 - abs(local.z) / extent.z);
		fade = smoothstep(0.0, volume.Origin.w, edge);
	}
	if (fade <= 0.0) return 0.0;
	if (volume.AxisY.w > 0.5) {
		return volume.ColourDensity.w * fade * VortexMedium(volume, index, world, lumpy, sky);
	}
	// The noise is the dearest part of a sample, and its mean is one half.
	float signal = Noise(local * volume.ExtinctionNoise.y + volume.ExtinctionNoise.www, cache);
	return volume.ColourDensity.w * fade * mix(1.0, signal, volume.ExtinctionNoise.z);
}

float DensityAt(Volume volume, uint index, vec3 world, bool lumpy, out float sky) {
	NoiseCache cache = NoiseCache(ivec3(0), 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, false);
	return DensityAt(volume, index, world, lumpy, sky, cache);
}

bool CloudInterval(vec3 origin, vec3 direction, float maximum, out float enter, out float exit) {
	vec3 minimum = pass.CloudCentreEnabled.xyz + pass.CloudMinimumNodeCount.xyz;
	vec3 maximumPoint = minimum + pass.CloudSizeDepth.xyz;
	vec3 inverse = 1.0 / max(abs(direction), vec3(1e-5)) * sign(direction + vec3(1e-5));
	vec3 first = (minimum - origin) * inverse;
	vec3 second = (maximumPoint - origin) * inverse;
	vec3 low = min(first, second);
	vec3 high = max(first, second);
	enter = max(max(low.x, low.y), max(low.z, 0.0));
	exit = min(min(high.x, high.y), min(high.z, maximum));
	return exit > enter;
}

float CloudDensityAt(vec3 world) {
	if (pass.CloudCentreEnabled.w < 0.5 || pass.CloudMinimumNodeCount.w < 1.0) return 0.0;
	vec3 minimum = pass.CloudMinimumNodeCount.xyz;
	vec3 size = pass.CloudSizeDepth.xyz;
	vec3 point = world - pass.CloudCentreEnabled.xyz;
	if (any(lessThan(point, minimum)) || any(greaterThanEqual(point, minimum + size))) return 0.0;
	uint nodeIndex = 0u;
	uint count = uint(pass.CloudMinimumNodeCount.w);
	uint depth = uint(pass.CloudSizeDepth.w);
	for (uint level = 0u; level < 8u; ++level) {
		if (nodeIndex >= count) return 0.0;
		CloudNode node = cloud.nodes[nodeIndex];
		if (all(equal(node.ChildrenLow, uvec4(0xffffffffu))) &&
			all(equal(node.ChildrenHigh, uvec4(0xffffffffu)))) return node.Values.x;
		if (level >= depth) return node.Values.x;
		vec3 halfSize = size * 0.5;
		vec3 middle = minimum + halfSize;
		uint octant = uint(point.x >= middle.x) | (uint(point.y >= middle.y) << 1u) |
			(uint(point.z >= middle.z) << 2u);
		nodeIndex = octant < 4u ? node.ChildrenLow[octant] : node.ChildrenHigh[octant - 4u];
		if ((octant & 1u) != 0u) minimum.x = middle.x;
		if ((octant & 2u) != 0u) minimum.y = middle.y;
		if ((octant & 4u) != 0u) minimum.z = middle.z;
		size = halfSize;
	}
	return 0.0;
}

float LightTransmittance(Volume volume, uint volumeIndex, vec3 point) {
	vec3 toLight = normalize(-pass.Direction.xyz);
	// What hangs out of a storm cloud has it overhead, so only a low sun reaches it, in under the edge.
	bool vortex = volume.AxisY.w > 0.5;
	float open = vortex && vortices.Fields[volumeIndex].Cloud.w > 0.0
		? mix(1.0, 0.1, smoothstep(0.1, 0.35, toLight.y)) : 1.0;
	float enter;
	float exit;
	if (!Interval(volume, point + toLight * 0.01, toLight, pass.Planes.y, enter, exit)) {
		return open;
	}
	uint steps = uint(clamp(volume.Steps.y, 1.0, 32.0));
	float along = exit - enter;
	float opticalDepth = 0.0;
	float sky;
	// Reuse only one cell's corners within this volume's light ray. Each
	// density sample still evaluates its own interpolation and edge fade.
	NoiseCache cache = NoiseCache(ivec3(0), 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, false);
	for (uint index = 0u; index < 32u; index++) {
		if (index >= steps) {
			break;
		}
		vec2 share = vec2(index, index + 1u) / float(steps);
		// A funnel is thin in a wide volume and even steps go past it, so there they grow from short to long.
		if (vortex) share *= share;
		vec3 shaded = point + toLight * (enter + 0.5 * (share.x + share.y) * along);
		// The lumps of a vortex are too small to show in its own shadow, and are most of its cost.
		float density = vortex ? volume.ColourDensity.w * mix(1.0, 0.5, volume.ExtinctionNoise.z) *
			SmoothVortexMedium(volume, volumeIndex, shaded)
			: DensityAt(volume, volumeIndex, shaded, true, sky, cache);
		opticalDepth += density * (share.y - share.x) * along;
		// No sun is left that a picture could show.
		if (volume.ExtinctionNoise.x * opticalDepth > 7.0) return 0.0;
	}
	return open * exp(-volume.ExtinctionNoise.x * opticalDepth);
}

// The fraction of light that crosses every medium between `point` and a local
// light at `lightPosition`. This is how a local light casts the shadow of a
// volume or a cloud onto the medium behind it. One sample at the middle of each
// medium's stretch keeps the cost bounded at sixteen lights and sixty-four view
// steps, and a second one shows no difference. It takes the mean of the noise,
// as one place of it says nothing about the whole way. Past an optical depth of `most` the
// light is as good as gone, and the answer is zero.
float LocalLightTransmittance(vec3 point, vec3 lightPosition, float most) {
	vec3 offset = lightPosition - point;
	float span = length(offset);
	if (span < 1e-3) return 1.0;
	vec3 toLight = offset / span;
	float opticalDepth = 0.0;
	for (uint index = 0u; index < MAX_VOLUMES; index++) {
		if (index >= uint(pass.VolumeCount.x)) break;
		// Both ends in the volume's own space, where its sides lie at 1.
		vec3 extent = vec3(pass.Volumes[index].Steps.zw, pass.Volumes[index].AxisZ.w);
		mat3 axes = mat3(pass.Volumes[index].AxisX.xyz, pass.Volumes[index].AxisY.xyz, pass.Volumes[index].AxisZ.xyz);
		vec3 near = ((point - pass.Volumes[index].Origin.xyz) * axes) / extent;
		vec3 way = (offset * axes) / extent;
		vec3 far = near + way;
		bool round = pass.Volumes[index].AxisX.w > 0.5;
		float enter = 0.0;
		float exit = span;
		// A volume has no hollows: with both ends inside, so is the whole way between them.
		bool whole = round ? max(dot(near, near), dot(far, far)) <= 1.0
			: all(lessThanEqual(max(abs(near), abs(far)), vec3(1.0)));
		if (!whole && !Interval(pass.Volumes[index], point, toLight, span, enter, exit)) continue;
		float middle = 0.5 * (enter + exit);
		float density = pass.Volumes[index].ColourDensity.w * mix(1.0, 0.5, pass.Volumes[index].ExtinctionNoise.z);
		if (pass.Volumes[index].Origin.w > 0.0) {
			vec3 local = near + way * (middle / span);
			vec3 inside = 1.0 - abs(local);
			density *= smoothstep(0.0, pass.Volumes[index].Origin.w,
				round ? 1.0 - length(local) : min(min(inside.x, inside.y), inside.z));
		}
		if (pass.Volumes[index].AxisY.w > 0.5) density *= SmoothVortexMedium(pass.Volumes[index], index, point + toLight * middle);
		opticalDepth += pass.Volumes[index].ExtinctionNoise.x * density * (exit - enter);
		if (opticalDepth > most) return 0.0;
	}
	if (pass.CloudCentreEnabled.w > 0.5) opticalDepth += CloudDensityAt(point + toLight * (0.5 * span)) * 0.012 * span;
	return exp(-opticalDepth);
}

// The local lights whose range reaches the view ray between `first` and
// `last`, one bit each. A light that misses the whole marched span gives every
// sample a falloff of zero, so it is dropped once per pixel instead of once per
// sample. The margin keeps a light whose range only grazes the span.
uint MarchedLights(vec3 origin, vec3 ray, float first, float last) {
	uint mask = 0u;
	for (int index = 0; index < MAX_LIGHTS; index++) {
		if (index >= int(mediumLights.Count.x)) break;
		float range = mediumLights.Position[index].w;
		if (range <= 0.0) continue;
		vec3 offset = mediumLights.Position[index].xyz - origin;
		vec3 nearest = offset - ray * clamp(dot(offset, ray), first, last);
		if (dot(nearest, nearest) <= range * range * 1.001 + 1e-3) mask |= 1u << uint(index);
	}
	return mask;
}

// How much more than an even share of a lamp's light goes on toward the eye, at the cosine
// between the view ray and the way to the lamp. One on average over all directions. Half of
// it scatters evenly, for the light that bounces more than once in the fog.
float LampPhase(float cosine) {
	const float forward = 0.35;
	float shape = 1.0 + forward * forward - 2.0 * forward * cosine;
	return 0.5 + 0.5 * (1.0 - forward * forward) / (shape * sqrt(shape));
}

const float UNSEEN = 0.002;

// The local light scattered at `point` against the unit view `ray`, each light dimmed by the
// media between and, for shadow-casting lights, by the scene's casters in the shadow atlas.
// `lights` holds the lights `MarchedLights` kept, visited in index order. `spread` is what a
// medium that scatters light fully gets on top.
//
// Most lamps in reach are dim here or behind a lot of fog. One that adds under `UNSEEN` of
// `there`, the other light at the point, is left out as soon as that is known.
vec3 LocalInScatter(vec3 point, vec3 ray, uint lights, vec3 there, bool spreads, out vec3 spread) {
	vec3 total = vec3(0.0);
	spread = vec3(0.0);
	for (uint remaining = lights; remaining != 0u; remaining &= remaining - 1u) {
		int index = findLSB(remaining);
		float falloff = MediumLightFalloff(index, point);
		vec3 over = mediumLights.Colour[index].rgb * falloff / max(there * UNSEEN, vec3(1e-6));
		float most = log(max(max(over.r, max(over.g, over.b)), 1e-6));
		if (falloff <= 0.0 || most <= 0.0) continue;
		// What spreads goes with the fourth root of the straight beam at the least.
		if (spreads) most *= 4.0;
		// Geometry first: a blocked sample needs no march through the media.
		float visibility = MediumShadowVisibility(index, point);
		if (visibility <= 0.0) continue;
		vec3 toLamp = mediumLights.Position[index].xyz - point;
		float cosine = dot(ray, toLamp) / max(length(toLamp), 1e-4);
		vec3 light = mediumLights.Colour[index].rgb * falloff * visibility;
		float through = LocalLightTransmittance(point, mediumLights.Position[index].xyz, most);
		total += light * LampPhase(cosine) * through;
		spread += light * MediumGlow(through, cosine);
	}
	return total;
}

vec3 GlowCell(ivec3 cell, ivec3 cells) {
	uint bits = glow.cells[cell.x + cells.x * (cell.y + cells.y * cell.z)];
	return vec3(bits & 511u, (bits >> 9u) & 511u, (bits >> 18u) & 511u) * exp2(float(bits >> 27u) - 24.0);
}

// What the lamps over the light cap scatter at `point`, where the media take `extinction` of the
// light on every metre. A cell says nothing of where its lamps are, so their light is dimmed over
// half a cell. It ends softly at the grid's sides.
vec3 LampGlowAt(vec3 point, float extinction) {
	if (pass.GlowMinimum.w <= 0.0) return vec3(0.0);
	vec3 at = (point - pass.GlowMinimum.xyz) / pass.GlowMinimum.w - 0.5;
	vec3 inside = min(at, pass.GlowCells.xyz - 1.0 - at);
	float share = clamp(min(min(inside.x, inside.y), inside.z), 0.0, 1.0);
	if (share <= 0.0) return vec3(0.0);
	ivec3 cells = ivec3(pass.GlowCells.xyz);
	ivec3 low = clamp(ivec3(floor(at)), ivec3(0), cells - 2);
	vec3 blend = at - vec3(low);
	vec3 total = vec3(0.0);
	for (int corner = 0; corner < 8; corner++) {
		ivec3 next = ivec3(corner & 1, (corner >> 1) & 1, corner >> 2);
		vec3 weight = mix(1.0 - blend, blend, vec3(next));
		total += GlowCell(low + next, cells) * (weight.x * weight.y * weight.z);
	}
	return total * share * exp(-0.5 * pass.GlowMinimum.w * extinction);
}
