#version 450
#extension GL_GOOGLE_include_directive : require

#ifndef MAX_VOLUMES
#define MAX_VOLUMES 8
#endif

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D litImage;
layout(set = 2, binding = 1) uniform sampler2D depthImage;

struct Volume {
	// xyz: centre. w: fraction of each local half extent used to soften the edge.
	vec4 Origin;
	vec4 AxisX;
	vec4 AxisY;
	// xyz: local +Z axis. w: local Z half extent.
	vec4 AxisZ;
	// rgb: scattering colour. w: density multiplier.
	vec4 ColourDensity;
	// x: extinction. y: noise scale. z: noise strength. w: seed.
	vec4 ExtinctionNoise;
	// x: march steps. y: shadow steps. z: X half extent. w: Y half extent.
	vec4 Steps;
};

struct CloudNode {
	uvec4 ChildrenLow;
	uvec4 ChildrenHigh;
	vec4 Values;
};

layout(set = 2, binding = 2, std430) readonly buffer CloudNodes {
	CloudNode nodes[];
} cloud;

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
	vec4 SeamCentre[2];
	vec4 SeamOutward[2];
	vec4 SeamFirst[2];
	vec4 SeamSecond[2];
	Volume Volumes[MAX_VOLUMES];
	vec4 VolumeCount;
	vec4 CloudMinimumNodeCount;
	vec4 CloudSizeDepth;
	vec4 CloudCentreEnabled;
} pass;

#define MEDIUM_LIGHTS_BINDING 1
#include "medium-lighting.glsl"

float Hash(vec3 point) {
	return fract(sin(dot(point, vec3(127.1, 311.7, 74.7))) * 43758.5453123);
}

struct NoiseCache {
	uvec3 CellBits;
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
	vec3 cell = floor(point);
	vec3 fraction = fract(point);
	fraction = fraction * fraction * (3.0 - 2.0 * fraction);
	uvec3 key = floatBitsToUint(cell);
	if (!cache.Valid || any(notEqual(key, cache.CellBits))) {
		cache.Corner000 = Hash(cell + vec3(0.0, 0.0, 0.0));
		cache.Corner100 = Hash(cell + vec3(1.0, 0.0, 0.0));
		cache.Corner010 = Hash(cell + vec3(0.0, 1.0, 0.0));
		cache.Corner110 = Hash(cell + vec3(1.0, 1.0, 0.0));
		cache.Corner001 = Hash(cell + vec3(0.0, 0.0, 1.0));
		cache.Corner101 = Hash(cell + vec3(1.0, 0.0, 1.0));
		cache.Corner011 = Hash(cell + vec3(0.0, 1.0, 1.0));
		cache.Corner111 = Hash(cell + vec3(1.0, 1.0, 1.0));
		cache.CellBits = key;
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

float DensityAt(Volume volume, vec3 world, inout NoiseCache cache) {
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
	float signal = Noise(local * volume.ExtinctionNoise.y + volume.ExtinctionNoise.www, cache);
	return volume.ColourDensity.w * fade * mix(1.0, signal, volume.ExtinctionNoise.z);
}

float DensityAt(Volume volume, vec3 world) {
	NoiseCache cache = NoiseCache(uvec3(0u), 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, false);
	return DensityAt(volume, world, cache);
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

float LightTransmittance(Volume volume, vec3 point) {
	vec3 toLight = normalize(-pass.Direction.xyz);
	float enter;
	float exit;
	if (!Interval(volume, point + toLight * 0.01, toLight, pass.Planes.y, enter, exit)) {
		return 1.0;
	}
	uint steps = uint(clamp(volume.Steps.y, 1.0, 32.0));
	float delta = (exit - enter) / float(steps);
	float opticalDepth = 0.0;
	// Reuse only one cell's corners within this volume's light ray. Each
	// density sample still evaluates its own interpolation and edge fade.
	NoiseCache cache = NoiseCache(uvec3(0u), 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, false);
	for (uint index = 0u; index < 32u; index++) {
		if (index >= steps) {
			break;
		}
		opticalDepth += DensityAt(volume, point + toLight * (enter + (float(index) + 0.5) * delta), cache) * delta;
	}
	return exp(-volume.ExtinctionNoise.x * opticalDepth);
}

// The fraction of light that crosses every medium between `point` and a local
// light at `lightPosition`. This is how a local light casts the shadow of a
// volume or a cloud onto the medium behind it. Four samples per light keep the
// cost bounded at sixteen lights and sixty-four view steps.
float LocalLightTransmittance(vec3 point, vec3 lightPosition) {
	const uint SHADOW_STEPS = 4u;
	vec3 offset = lightPosition - point;
	float span = length(offset);
	if (span < 1e-3) return 1.0;
	vec3 toLight = offset / span;
	float delta = span / float(SHADOW_STEPS);
	float opticalDepth = 0.0;
	for (uint volumeIndex = 0u; volumeIndex < MAX_VOLUMES; volumeIndex++) {
		if (volumeIndex >= uint(pass.VolumeCount.x)) break;
		Volume volume = pass.Volumes[volumeIndex];
		float enter;
		float exit;
		if (!Interval(volume, point, toLight, span, enter, exit)) continue;
		float volumeDelta = (exit - enter) / float(SHADOW_STEPS);
		float depth = 0.0;
		for (uint index = 0u; index < SHADOW_STEPS; index++)
			depth += DensityAt(volume, point + toLight * (enter + (float(index) + 0.5) * volumeDelta));
		opticalDepth += volume.ExtinctionNoise.x * depth * volumeDelta;
	}
	if (pass.CloudCentreEnabled.w > 0.5) {
		float depth = 0.0;
		for (uint index = 0u; index < SHADOW_STEPS; index++)
			depth += CloudDensityAt(point + toLight * ((float(index) + 0.5) * delta));
		opticalDepth += depth * 0.012 * delta;
	}
	return exp(-opticalDepth);
}

// The local light scattered at `point`, each light dimmed by the media between.
vec3 LocalInScatter(vec3 point) {
	vec3 total = vec3(0.0);
	for (int index = 0; index < MAX_LIGHTS; index++) {
		if (index >= int(mediumLights.Count.x)) break;
		float falloff = MediumLightFalloff(index, point);
		if (falloff <= 0.0) continue;
		total += mediumLights.Colour[index].rgb * falloff *
			LocalLightTransmittance(point, mediumLights.Position[index].xyz);
	}
	return total;
}

void main() {
	vec4 base = texture(litImage, inUv);
	if (pass.VolumeCount.x < 0.5 && pass.CloudCentreEnabled.w < 0.5) {
		outColour = base;
		return;
	}

	vec3 surface = WorldAt(inUv, texture(depthImage, inUv * pass.Target.zw).r);
	vec3 ray = normalize(surface - pass.Eye.xyz);
	float maximum = length(surface - pass.Eye.xyz);
	// All active media share one march. Compositing each volume independently
	// makes two overlapping volumes change colour when their entity order changes.
	float first = maximum;
	float last = 0.0;
	uint steps = 1u;
	for (uint volumeIndex = 0u; volumeIndex < MAX_VOLUMES; volumeIndex++) {
		if (volumeIndex >= uint(pass.VolumeCount.x)) break;
		float enter;
		float exit;
		if (!Interval(pass.Volumes[volumeIndex], pass.Eye.xyz, ray, maximum, enter, exit)) continue;
		first = min(first, enter);
		last = max(last, exit);
		steps = max(steps, uint(clamp(pass.Volumes[volumeIndex].Steps.x, 1.0, 64.0)));
	}
	float cloudEnter;
	float cloudExit;
	if (CloudInterval(pass.Eye.xyz, ray, maximum, cloudEnter, cloudExit)) {
		first = min(first, cloudEnter);
		last = max(last, cloudExit);
		steps = max(steps, 64u);
	}
	if (!(last > first)) {
		outColour = base;
		return;
	}

	float delta = (last - first) / float(steps);
	float transmittance = 1.0;
	vec3 scattering = vec3(0.0);
	// The sun has no directional contribution below the horizon. Its shadow
	// march cannot change the result then, even for a dense volume.
	bool hasDirectLight = any(notEqual(pass.Direct.rgb, vec3(0.0)));
	for (uint stepIndex = 0u; stepIndex < 64u; stepIndex++) {
		if (stepIndex >= steps) break;
		float distanceAlongRay = first + (float(stepIndex) + 0.5) * delta;
		vec3 point = pass.Eye.xyz + ray * distanceAlongRay;
		float extinction = 0.0;
		vec3 source = vec3(0.0);
		// Local lights are summed once per step, shared by every medium here.
		bool localSampled = false;
		vec3 local = vec3(0.0);
		for (uint volumeIndex = 0u; volumeIndex < MAX_VOLUMES; volumeIndex++) {
			if (volumeIndex >= uint(pass.VolumeCount.x)) break;
			Volume volume = pass.Volumes[volumeIndex];
			float enter;
			float exit;
			if (!Interval(volume, pass.Eye.xyz, ray, maximum, enter, exit) || distanceAlongRay < enter ||
				distanceAlongRay > exit) continue;
			float density = DensityAt(volume, point);
			float light = hasDirectLight ? LightTransmittance(volume, point) : 1.0;
			extinction += volume.ExtinctionNoise.x * density;
			if (!localSampled && density > 0.0) {
				local = LocalInScatter(point);
				localSampled = true;
			}
			source += volume.ColourDensity.rgb * (pass.Ambient.rgb + pass.Direct.rgb * light + local) * density;
		}
		float cloudDensity = CloudDensityAt(point);
		extinction += cloudDensity * 0.012;
		if (cloudDensity > 0.0 && !localSampled) {
			local = LocalInScatter(point);
			localSampled = true;
		}
		source += mix(pass.FogColour.rgb, vec3(0.85), 0.35) * (pass.Ambient.rgb + local) * cloudDensity * 0.22;
		scattering += transmittance * source * delta;
		transmittance *= exp(-extinction * delta);
	}
	outColour = vec4(base.rgb * transmittance + scattering, base.a);
}
