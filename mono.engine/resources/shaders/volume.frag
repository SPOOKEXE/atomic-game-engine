#version 450
#extension GL_GOOGLE_include_directive : require

// Fog volumes and clouds over the lit image: ambient, sun and every local
// light, with shadow-casting lights tested against the frame's shadow atlas.

#include "volume.glsl"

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
	// Local light changes slowly along a ray, so it is sampled on every other
	// step inside a medium and held between. Each sample loops every light.
	vec3 heldLocal = vec3(0.0);
	bool held = false;
	for (uint stepIndex = 0u; stepIndex < 64u; stepIndex++) {
		if (stepIndex >= steps) break;
		float distanceAlongRay = first + (float(stepIndex) + 0.5) * delta;
		vec3 point = pass.Eye.xyz + ray * distanceAlongRay;
		float extinction = 0.0;
		vec3 source = vec3(0.0);
		bool localSampled = false;
		vec3 local = heldLocal;
		bool refresh = !held || (stepIndex & 1u) == 0u;
		for (uint volumeIndex = 0u; volumeIndex < MAX_VOLUMES; volumeIndex++) {
			if (volumeIndex >= uint(pass.VolumeCount.x)) break;
			Volume volume = pass.Volumes[volumeIndex];
			float enter;
			float exit;
			if (!Interval(volume, pass.Eye.xyz, ray, maximum, enter, exit) || distanceAlongRay < enter ||
				distanceAlongRay > exit) continue;
			float density = DensityAt(volume, volumeIndex, point);
			float light = hasDirectLight ? LightTransmittance(volume, volumeIndex, point) : 1.0;
			extinction += volume.ExtinctionNoise.x * density;
			if (refresh && !localSampled && density > 0.0) {
				local = LocalInScatter(point);
				localSampled = true;
				heldLocal = local;
				held = true;
			}
			source += volume.ColourDensity.rgb * (pass.Ambient.rgb + pass.Direct.rgb * light + local) * density;
		}
		float cloudDensity = CloudDensityAt(point);
		extinction += cloudDensity * 0.012;
		if (refresh && cloudDensity > 0.0 && !localSampled) {
			local = LocalInScatter(point);
			localSampled = true;
			heldLocal = local;
			held = true;
		}
		source += mix(pass.FogColour.rgb, vec3(0.85), 0.35) * (pass.Ambient.rgb + local) * cloudDensity * 0.22;
		scattering += transmittance * source * delta;
		transmittance *= exp(-extinction * delta);
	}
	outColour = vec4(base.rgb * transmittance + scattering, base.a);
}
