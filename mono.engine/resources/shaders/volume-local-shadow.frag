#version 450
#extension GL_GOOGLE_include_directive : require

// One shadow-casting local light scattered in the fog volumes and clouds,
// added over what `volume.frag` wrote. `mediumLights` row 0 is the light and
// the sampler at binding 2 is its depth map for one face (`pass.Shadow.z` is
// the cube face, or -1 for a spot). Geometry and the media between both dim it,
// so walls throw shafts through the fog.

#define MEDIUM_LIGHTS_BINDING 1
#define VOLUME_CLOUD_BINDING 3
#include "volume.glsl"
#include "directional-shadow.glsl"

layout(set = 2, binding = 2) uniform sampler2D shadowImage;

// A point light's six faces each own the samples on their dominant axis.
bool OnShadowFace(vec3 fromLight) {
	if (pass.Shadow.z < 0.0) return true;
	int face = int(pass.Shadow.z + 0.5);
	vec3 axis = abs(fromLight);
	if (axis.x >= axis.y && axis.x >= axis.z) return face == (fromLight.x >= 0.0 ? 0 : 1);
	if (axis.y >= axis.z) return face == (fromLight.y >= 0.0 ? 2 : 3);
	return face == (fromLight.z >= 0.0 ? 4 : 5);
}

void main() {
	outColour = vec4(0.0);
	vec3 surface = WorldAt(inUv, texture(depthImage, inUv * pass.Target.zw).r);
	vec3 ray = normalize(surface - pass.Eye.xyz);
	float maximum = length(surface - pass.Eye.xyz);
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
	// Only the stretch the light reaches needs marching.
	vec3 lightPosition = mediumLights.Position[0].xyz;
	float range = mediumLights.Position[0].w;
	float along = dot(lightPosition - pass.Eye.xyz, ray);
	float miss = length(pass.Eye.xyz + ray * along - lightPosition);
	if (!(last > first) || miss > range) return;
	float reach = sqrt(max(range * range - miss * miss, 0.0));
	float marchedFirst = first;
	first = max(first, along - reach);
	last = min(last, along + reach);
	if (!(last > first)) return;

	// Transmittance from the eye to where the lit stretch begins.
	float delta = (last - first) / float(steps);
	float transmittance = 1.0;
	if (first > marchedFirst) {
		float leadDelta = (first - marchedFirst) / 8.0;
		float leadDepth = 0.0;
		for (uint index = 0u; index < 8u; index++) {
			vec3 point = pass.Eye.xyz + ray * (marchedFirst + (float(index) + 0.5) * leadDelta);
			for (uint volumeIndex = 0u; volumeIndex < MAX_VOLUMES; volumeIndex++) {
				if (volumeIndex >= uint(pass.VolumeCount.x)) break;
				leadDepth += pass.Volumes[volumeIndex].ExtinctionNoise.x * DensityAt(pass.Volumes[volumeIndex], point);
			}
			leadDepth += CloudDensityAt(point) * 0.012;
		}
		transmittance = exp(-leadDepth * leadDelta);
	}

	vec3 scattering = vec3(0.0);
	for (uint stepIndex = 0u; stepIndex < 64u; stepIndex++) {
		if (stepIndex >= steps) break;
		vec3 point = pass.Eye.xyz + ray * (first + (float(stepIndex) + 0.5) * delta);
		float extinction = 0.0;
		vec3 albedo = vec3(0.0);
		for (uint volumeIndex = 0u; volumeIndex < MAX_VOLUMES; volumeIndex++) {
			if (volumeIndex >= uint(pass.VolumeCount.x)) break;
			Volume volume = pass.Volumes[volumeIndex];
			float density = DensityAt(volume, point);
			extinction += volume.ExtinctionNoise.x * density;
			albedo += volume.ColourDensity.rgb * density;
		}
		float cloudDensity = CloudDensityAt(point);
		extinction += cloudDensity * 0.012;
		albedo += mix(pass.FogColour.rgb, vec3(0.85), 0.35) * cloudDensity * 0.22;
		if (any(greaterThan(albedo, vec3(0.0))) && OnShadowFace(point - lightPosition)) {
			float falloff = MediumLightFalloff(0, point);
			if (falloff > 0.0) {
				vec3 toLight = normalize(lightPosition - point);
				float visibility =
					DirectionalShadowVisibility(shadowImage, pass.LightViewProjection, pass.Shadow, point, toLight, toLight);
				if (visibility > 0.0)
					scattering += transmittance * albedo * mediumLights.Colour[0].rgb * falloff * visibility *
						LocalLightTransmittance(point, lightPosition) * delta;
			}
		}
		transmittance *= exp(-extinction * delta);
	}
	outColour = vec4(scattering, 0.0);
}
