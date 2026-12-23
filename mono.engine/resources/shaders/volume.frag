#version 450
#extension GL_GOOGLE_include_directive : require

// Fog volumes and clouds along each view ray: ambient, sun and every local
// light, with shadow-casting lights tested against the frame's shadow atlas.
//
// Marched at half resolution: each texel stands for the full-size pixel at
// twice its coordinates and stores what the media add and let through.
// `volume-composite.frag` widens that over the lit image. The march is the
// whole cost of fog, and the media change slowly across the screen.

#include "volume.glsl"

void main() {
	outMedium = vec4(0.0, 0.0, 0.0, 1.0);
	if (pass.VolumeCount.x < 0.5 && pass.CloudCentreEnabled.w < 0.5) return;

	ivec2 pixel = ivec2(gl_FragCoord.xy) * 2;
	vec2 uv = (vec2(pixel) + 0.5) / pass.Target.xy;
	vec3 surface = WorldAt(uv, texelFetch(depthImage, pixel, 0).r);
	vec3 origin = RayOrigin(pass.InverseViewProjection, uv, pass.Eye.xyz);
	vec3 ray = normalize(surface - origin);
	float maximum = length(surface - origin);
	// All active media share one march. Compositing each volume independently
	// makes two overlapping volumes change colour when their entity order changes.
	float first = maximum;
	float last = 0.0;
	uint steps = 1u;
	for (uint volumeIndex = 0u; volumeIndex < MAX_VOLUMES; volumeIndex++) {
		if (volumeIndex >= uint(pass.VolumeCount.x)) break;
		float enter;
		float exit;
		if (!Interval(pass.Volumes[volumeIndex], origin, ray, maximum, enter, exit)) continue;
		first = min(first, enter);
		last = max(last, exit);
		steps = max(steps, uint(clamp(pass.Volumes[volumeIndex].Steps.x, 1.0, 64.0)));
	}
	float cloudEnter;
	float cloudExit;
	if (CloudInterval(origin, ray, maximum, cloudEnter, cloudExit)) {
		first = min(first, cloudEnter);
		last = max(last, cloudExit);
		steps = max(steps, 64u);
	}
	if (!(last > first)) return;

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
	// Negative until a volume's sun march first runs.
	float sunHeld[MAX_VOLUMES];
	for (uint index = 0u; index < MAX_VOLUMES; index++) sunHeld[index] = -1.0;
	uint lights = MarchedLights(origin, ray, first, last);
	for (uint stepIndex = 0u; stepIndex < 64u; stepIndex++) {
		if (stepIndex >= steps) break;
		float distanceAlongRay = first + (float(stepIndex) + 0.5) * delta;
		vec3 point = origin + ray * distanceAlongRay;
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
			if (!Interval(volume, origin, ray, maximum, enter, exit) || distanceAlongRay < enter ||
				distanceAlongRay > exit) continue;
			float density = DensityAt(volume, volumeIndex, point);
			// The sun's march through this volume runs on even steps and is held
			// for the odd one after, as local light is. A volume is one stretch
			// of the ray, so the held value is always its own from the step before.
			if ((stepIndex & 1u) == 0u || !(sunHeld[volumeIndex] >= 0.0))
				sunHeld[volumeIndex] = hasDirectLight ? LightTransmittance(volume, volumeIndex, point) : 1.0;
			float light = sunHeld[volumeIndex];
			extinction += volume.ExtinctionNoise.x * density;
			if (refresh && !localSampled && density > 0.0) {
				local = LocalInScatter(point, lights);
				localSampled = true;
				heldLocal = local;
				held = true;
			}
			source += volume.ColourDensity.rgb * (pass.Ambient.rgb + pass.Direct.rgb * light + local) * density;
		}
		float cloudDensity = CloudDensityAt(point);
		extinction += cloudDensity * 0.012;
		if (refresh && cloudDensity > 0.0 && !localSampled) {
			local = LocalInScatter(point, lights);
			localSampled = true;
			heldLocal = local;
			held = true;
		}
		source += mix(pass.FogColour.rgb, vec3(0.85), 0.35) * (pass.Ambient.rgb + local) * cloudDensity * 0.22;
		scattering += transmittance * source * delta;
		transmittance *= exp(-extinction * delta);
		// What lies further adds at most this fraction of its own light, so a
		// ray the media have made opaque stops. Inside LightingStress's dense
		// fog this is most rays, and the march costs 1.7 ms instead of 2.6 ms.
		if (transmittance < 1e-5) break;
	}
	outMedium = vec4(scattering, transmittance);
}
