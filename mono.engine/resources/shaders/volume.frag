#version 450
#extension GL_GOOGLE_include_directive : require

// Fog volumes and clouds along each view ray: ambient, sun and every local
// light, with shadow-casting lights tested against the frame's shadow atlas.
// Lamps over the frame's light cap come as the soft grid of `render::LampGlow`.
//
// Marched at half resolution: each texel stands for the full-size pixel at
// twice its coordinates and stores what the media add and let through.
// `glass-near.frag` has it marched again, up to coloured glass.
// `volume-composite.frag` widens that over the lit image. The march is the
// whole cost of fog, and the media change slowly across the screen.

#include "volume.glsl"

// The most short steps a ray takes at the edges of vortex media.
const uint MOST_BRIEFS = 48u;

void main() {
	ivec2 pixel = ivec2(gl_FragCoord.xy) * 2;
	vec2 uv = (vec2(pixel) + 0.5) / pass.Target.xy;
	vec4 weather = vec4(0.0, 0.0, 0.0, 1.0);
	if (pass.VolumeCount.y > 0.0) weather = textureLod(weatherImage, uv * pass.VolumeCount.yz, 0.0);
	outMedium = weather;
	if (pass.VolumeCount.x < 0.5 && pass.CloudCentreEnabled.w < 0.5) return;

	bool beforeGlass = pass.VolumeCount.w > 0.5;
	vec2 depths = texelFetch(depthImage, beforeGlass ? pixel / 2 : pixel, 0).rg;
	vec3 surface = WorldAt(uv, depths.r);
	vec3 origin = RayOrigin(pass.InverseViewProjection, uv, pass.Eye.xyz);
	vec3 ray = normalize(surface - origin);
	float maximum = length(surface - origin);
	// How far the march of the whole picture goes here. One that ends at glass takes steps twice
	// as long: only what the colour of the glass would have taken from its light is put back.
	float reach = beforeGlass ? max(length(WorldAt(uv, depths.g) - origin), maximum) : maximum;
	// All active media share one march. Compositing each volume independently
	// makes two overlapping volumes change colour when their entity order changes.
	float first = maximum;
	float last = 0.0;
	float wholeFirst = reach;
	float wholeLast = 0.0;
	uint steps = 1u;
	// The volumes this ray goes through, one bit each, and where it is in them.
	uint crossed = 0u;
	// Whether light spreads in one of them.
	bool spreads = false;
	// Whether one of them is the medium of a vortex, whose edge is sharp for steps through all of its box.
	bool sharp = false;
	float enters[MAX_VOLUMES];
	float exits[MAX_VOLUMES];
	for (uint volumeIndex = 0u; volumeIndex < MAX_VOLUMES; volumeIndex++) {
		if (volumeIndex >= uint(pass.VolumeCount.x)) break;
		float enter;
		float exit;
		if (!Interval(pass.Volumes[volumeIndex], origin, ray, reach, enter, exit)) continue;
		wholeFirst = min(wholeFirst, enter);
		wholeLast = max(wholeLast, exit);
		steps = max(steps, uint(clamp(pass.Volumes[volumeIndex].Steps.x, 1.0, 64.0)));
		exit = min(exit, maximum);
		if (!(exit > enter)) continue;
		crossed |= 1u << volumeIndex;
		sharp = sharp || pass.Volumes[volumeIndex].AxisY.w > 0.5;
		spreads = spreads || pass.Volumes[volumeIndex].Scatter.x > 0.0;
		enters[volumeIndex] = enter;
		exits[volumeIndex] = exit;
		first = min(first, enter);
		last = max(last, exit);
	}
	// Empty when the ray misses the cloud field.
	float cloudEnter = 0.0;
	float cloudExit = -1.0;
	if (pass.CloudCentreEnabled.w > 0.5 && CloudInterval(origin, ray, reach, cloudEnter, cloudExit)) {
		wholeFirst = min(wholeFirst, cloudEnter);
		wholeLast = max(wholeLast, cloudExit);
		steps = max(steps, 64u);
		cloudExit = min(cloudExit, maximum);
		if (cloudExit > cloudEnter) {
			first = min(first, cloudEnter);
			last = max(last, cloudExit);
		}
	} else {
		cloudExit = -1.0;
	}
	if (!(last > first)) return;
	if (beforeGlass) steps = max(4u, uint(ceil(0.5 * float(steps) * (last - first) / (wholeLast - wholeFirst))));

	float delta = (last - first) / float(steps);
	float transmittance = 1.0;
	vec3 scattering = vec3(0.0);
	// The sun has no directional contribution below the horizon. Its shadow
	// march cannot change the result then, even for a dense volume.
	bool hasDirectLight = any(notEqual(pass.Direct.rgb, vec3(0.0)));
	// Local light changes slowly along a ray, so it is sampled on every other
	// step inside a medium and held between. Each sample loops every light.
	vec3 heldLocal = vec3(0.0);
	vec3 heldSpread = vec3(0.0);
	float sunCosine = dot(ray, normalize(-pass.Direction.xyz));
	bool held = false;
	// Negative until a volume's sun march first runs.
	float sunHeld[MAX_VOLUMES];
	float densities[MAX_VOLUMES];
	float skies[MAX_VOLUMES];
	for (uint index = 0u; index < MAX_VOLUMES; index++) sunHeld[index] = -1.0;
	uint lights = MarchedLights(origin, ray, first, last);
	// Steps are even, but where one meets the edge of a vortex it is taken again as short ones, or the edge
	// would show the steps as rings. Short ones are as long for every ray, or it would show where the boxes
	// of its volumes begin. They stay until half the light is gone, which is what one sees, or are used up.
	float brief = delta / ceil(delta / 2.5);
	uint briefs = 0u;
	float along = first;
	float stride = delta;
	for (uint stepIndex = 0u; stepIndex < 160u; stepIndex++) {
		if (stepIndex >= steps + (sharp ? 2u * MOST_BRIEFS : 0u) || along >= last - 1e-3 * delta) break;
		float distanceAlongRay = along + 0.5 * stride;
		vec3 point = origin + ray * distanceAlongRay;
		float extinction = 0.0;
		// Behind most of the medium nobody makes out its lumps.
		bool lumpy = transmittance > 0.3;
		// The volumes with something in them here.
		uint filled = 0u;
		for (uint remaining = crossed; remaining != 0u; remaining &= remaining - 1u) {
			uint volumeIndex = uint(findLSB(remaining));
			if (distanceAlongRay < enters[volumeIndex]) continue;
			if (distanceAlongRay > exits[volumeIndex]) {
				// Behind the ray for good.
				crossed &= ~(1u << volumeIndex);
				continue;
			}
			densities[volumeIndex] = DensityAt(pass.Volumes[volumeIndex], volumeIndex, point, lumpy, skies[volumeIndex]);
			extinction += pass.Volumes[volumeIndex].ExtinctionNoise.x * densities[volumeIndex];
			if (densities[volumeIndex] > 0.0) filled |= 1u << volumeIndex;
			else sunHeld[volumeIndex] = -1.0;
		}
		// An edge is met by its thickness alone, before any light is worked out for a step to be taken again.
		bool edge = sharp && brief < delta && transmittance > 0.5 && extinction * delta > 0.04 && briefs < MOST_BRIEFS;
		if (edge) briefs++;
		if (edge && stride == delta) {
			stride = brief;
			held = false;
			continue;
		}
		vec3 source = vec3(0.0);
		// What the media here scatter of the lamps' light, which reaches them all alike.
		vec3 scatter = vec3(0.0);
		// The part of it in media that spread light.
		vec3 spreading = vec3(0.0);
		for (uint remaining = filled; remaining != 0u; remaining &= remaining - 1u) {
			uint volumeIndex = uint(findLSB(remaining));
			Volume volume = pass.Volumes[volumeIndex];
			// The sun's march through this volume runs on even steps and is held
			// for the odd one after, as local light is. A volume is one stretch
			// of the ray, so the held value is always its own from the step before.
			// Deep in the medium of a vortex the last one does.
			if (((stepIndex & 1u) == 0u && (lumpy || volume.AxisY.w < 0.5)) || !(sunHeld[volumeIndex] >= 0.0))
				sunHeld[volumeIndex] = hasDirectLight ? LightTransmittance(volume, volumeIndex, point) : 1.0;
			vec3 scattered = volume.ColourDensity.rgb * densities[volumeIndex];
			scatter += scattered;
			source += scattered * (pass.Ambient.rgb * skies[volumeIndex] + pass.Direct.rgb * sunHeld[volumeIndex]);
			if (volume.Scatter.x > 0.0) {
				spreading += scattered * volume.Scatter.x;
				float through = sunHeld[volumeIndex];
				source += scattered * volume.Scatter.x *
					(pass.Direct.rgb * 0.5 * MediumGlow(through, sunCosine) - pass.Ambient.rgb * (1.0 - MediumSky(through)));
			}
		}
		if (distanceAlongRay >= cloudEnter && distanceAlongRay <= cloudExit) {
			float cloudDensity = CloudDensityAt(point);
			extinction += cloudDensity * 0.012;
			vec3 scattered = mix(pass.FogColour.rgb, vec3(0.85), 0.35) * cloudDensity * 0.22;
			scatter += scattered;
			source += scattered * pass.Ambient.rgb;
		}
		if (scatter == vec3(0.0) && extinction == 0.0) {
			// Between two media there is nothing left to go through once the last is behind.
			if (crossed == 0u && distanceAlongRay > cloudExit) break;
			held = false;
			along += stride;
			stride = delta;
			continue;
		}
		if (!held || (stepIndex & 1u) == 0u) {
			vec3 many = LampGlowAt(point, extinction);
			heldLocal = LocalInScatter(point, ray, lights, many + pass.Ambient.rgb, spreads, heldSpread) + many;
			heldSpread += many;
			held = true;
		}
		source += scatter * heldLocal + spreading * heldSpread;
		// The light of the whole step, dimmed on its way through the step itself, so a thick medium is as
		// bright whether the steps through it are short or long.
		float through = exp(-extinction * stride);
		scattering += transmittance * source * (extinction * stride > 1e-3 ? (1.0 - through) / extinction : stride);
		transmittance *= through;
		along += stride;
		if (!edge) stride = delta;
		// What lies further adds at most this fraction of its own light, less than a picture
		// can show, so a ray the media have made opaque stops. In dense fog this is most rays.
		if (transmittance < 1e-3) break;
	}
	outMedium = vec4(scattering + transmittance * weather.rgb, transmittance * weather.a);
}
