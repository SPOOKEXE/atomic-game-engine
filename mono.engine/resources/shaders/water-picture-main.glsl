// One water pixel in a picture that draws the world itself: a mirror's, a doorway's or
// a face of a wormhole's cube. `water-surface.vert` places it, on the same waves as the
// view's own surface.
//
// It also draws the falls of rivers into the copy of the picture that `water-surface.frag`
// mirrors in all other water.
//
// There is no copy of the picture to read, so nothing is bent and only the sky is
// mirrored. What the water lets through is worked out from its depth at rest, and the
// blend unit takes that share of what the picture holds behind it.

#include "water-common.glsl"
#include "water-micro-normal.glsl"

#ifndef WATER_ROUND
layout(location = 0) in vec3 inWorld;
layout(location = 1) in vec2 inRest;
layout(location = 2) in vec4 inFlow;
layout(location = 3) in vec3 inWater;
layout(location = 4) in vec3 inNormal;
layout(location = 5) in vec4 inChannel;
layout(location = 6) in float inWidth;
#endif

// Premultiplied: a is the share of the picture behind that it hides.
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D environmentImage;
layout(set = 2, binding = 1) uniform sampler2D shadowImage;
layout(set = 2, binding = 2) uniform sampler2DArray shoreNow;
layout(set = 2, binding = 3) uniform sampler2DArray shoreLast;
layout(set = 2, binding = 4) uniform sampler2D shoreMemory;
layout(set = 2, binding = 5) uniform sampler2D shoreDrift;

#ifdef WATER_ROUND
#include "water-round.glsl"
#else
layout(set = 3, binding = 0) uniform View {
	WaterView Row;
} view;
layout(set = 3, binding = 1) uniform Body {
	WaterBodyRow Row;
} body;
layout(set = 3, binding = 2) uniform Waves {
	WaterWaveRow Row[WATER_MAXIMUM_WAVES];
} waves;
#endif
layout(set = 3, binding = 3) uniform Wakes {
	WaterWake Row[WATER_MAXIMUM_WAKES];
} wakes;

#ifndef WATER_ROUND
#define CROWN_ROWS_BINDING 6
#endif
#include "water-lighting.glsl"
#include "water-shore-memory.glsl"
#include "water-face.glsl"

// The foam the waves of a shore left at `rest` and the place of its pattern, for `WaterFoam`.
vec3 WaterLeft(WaterShoreSurface over, vec2 rest) {
	if (!over.IsShore || WaterShoreInside(body.Row.Shore, rest).x <= 0.0) return vec3(0.0);
	vec2 at = WaterShorePlace(body.Row.Shore, rest);
	return vec3(textureLod(shoreMemory, at, 0.0).r, rest - textureLod(shoreDrift, at, 0.0).rg);
}

// Light a bed sends back, for want of the bed itself: it only tints what passes.
const float BED = 0.3;
// How steeply a lake's bed is taken to fall from its shore.
const float BANK = 0.7;

void main() {
#ifdef WATER_ROUND
	gl_FragDepth = WaterGoRound();
#endif
	float shown = WaterShown(inRest, inWater, inNormal.y, inWidth);
#ifdef WATER_ROUND_RIVER
	shown *= WaterRiverShown(inWater.y, 0.0);
#endif
	if (shown < 0.004) discard;

	vec3 toEye = view.Row.Eye.xyz - inWorld;
	float distance_ = length(toEye);
	vec3 eye = toEye / max(distance_, 1e-4);
	bool enclosed = WaterEnclosed(body.Row), painted = WaterPainted(body.Row), eyeIn = body.Row.Rows.z > 0.5;
	bool fromAir = painted ? WaterFromAir() : dot(inNormal, eye) >= 0.0;
	bool below = WaterSeenBelow(inWorld, eye);
	// From the air the back of a box is hidden by its front.
	if ((enclosed || painted) && !eyeIn && !fromAir) discard;
	float sideways = WaterSideways(inNormal);
	bool face = !painted && sideways > 0.5;
	float footprint = WaterFootprint(distance_, eye), rippled = WaterRippleFootprint(distance_, eye);

	vec4 grain = WaterGrain(distance_, eye, footprint);
	WaterShoreSurface over = WaterWavesOver(inRest, inWater.x, grain, 0.0);
	vec3 waveNormal = face ? inNormal : WaterWaveNormal(inNormal, over.Wave.Normal);
	WaterSheet sheet = SheetAt(inNormal, inFlow, inChannel, inWater.y, inWater.x, inWater.z, WaterAway(distance_) * view.Row.Images.z, inWidth);
	shown *= sheet.Cover;
	// For the mirror of other water in the same view only what falls is wanted.
	if (view.Row.Wind.y > 0.0) shown *= smoothstep(0.2, 0.6, sheet.Share);
	if (shown < 0.004) discard;
	bool under = face || painted ? !fromAir : WaterFromInside(waveNormal, eye, inWorld, inWater.y, sheet, below);
	if (enclosed && under && !eyeIn) discard;
	vec3 channel = WaterChannel(inChannel, inWater);
	// The ripples a pixel cannot hold, on top of what else is in it.
	float ripples;
	vec3 normal = face
					  ? WaterFaceNormal(inWorld, inNormal, footprint, ripples)
					  : WaterMicroNormal(WATER_PATTERN(inWorld), waveNormal, inFlow.xz, channel, body.Row.Wind.xy, view.Row.Images.y,
							view.Row.Eye.w, rippled, body.Row.Look.z * (1.0 + inFlow.w * 2.0), ripples);
	float lost = under ? 0.0 : WaterLostSlope(over, int(body.Row.Flow.w), inWater.x, grain);
	WaterFarSea farSea = WaterFarOver(inWorld, inWater.x, lost);
	if (farSea.Share > 0.0) normal = WaterLeant(normal, eye, farSea.Lean);
	if (painted) {
		float leans = dot(normal, eye) * (under ? -1.0 : 1.0);
		normal = normalize(normal + eye * (under ? -1.0 : 1.0) * max(0.03 - leans, 0.0));
	}

	vec3 toSun = -normalize(view.Row.Sun.xyz);
	vec3 sunlight = WaterSunlight(inWorld, toSun);
	waterSky = WaterSkyOver(inWorld, inNormal);
	vec3 within = WaterWithin(sunlight, toSun);

	vec3 colour;
	float hidden;
	if (under) {
		// The world above through a window overhead, and the deep mirrored round it.
		vec3 inwards = -normal;
		vec3 leaving = refract(-eye, inwards, WATER_INDEX);
		if (dot(leaving, leaving) < 0.5) {
			colour = within * mix(0.6, 1.0, clamp(dot(eye, inwards), 0.0, 1.0));
			hidden = 1.0;
		} else {
			hidden = 0.02 + 0.98 * pow(1.0 - clamp(dot(leaving, normal), 0.0, 1.0), 5.0);
			colour = within * hidden;
		}
	} else {
		float stirred = WaterStirred(footprint);
		// These two are the main surface's.
		float spread = clamp(0.03 + 0.25 * body.Row.Look.y + 0.05 * sqrt(footprint) + 0.06 * stirred, 0.0, 0.18);
		spread = min(sqrt(spread * spread + 0.5 * ripples * ripples), 0.3);
		float roughness = WaterRoughness(inFlow.w, footprint, stirred,
			ripples * ripples + lost);
		float lit = max(dot(normal, eye), 0.03);
		float fresnel = WaterFresnel(lit, spread);

		// Of a lake's depth only the deepest is known, so its bed is taken to rise to its
		// shore, and where that lies is not known well enough to foam at.
		int kind = int(body.Row.Extent.w);
		bool lake = !enclosed && (kind == WATER_RECTANGLE || kind == WATER_ELLIPSE);
		float below = over.IsShore ? max(over.Film, 0.0) : inWater.y;
		if (lake) below = min(below, WaterEdge(body.Row, WaterToLocal(body.Row, inRest)) * BANK);
		float thickness = kind == WATER_RIVER ? WaterSightLength(below, lit) : below / max(eye.y, 0.05);
		thickness = mix(thickness, sheet.Thickness, sheet.Share);
		below *= 1.0 - sheet.Share;
		if (enclosed) {
			// Most of what is behind a box is behind all of it, in the air.
			vec3 leaves, onward;
			thickness = WaterAcross(inWorld, eye, inNormal, leaves, onward);
			below = 0.0;
		} else if (painted) {
			// How much there is behind its surface is not known here, so it is a few metres.
			thickness = min(inWater.y, 3.0) / max(lit, 0.4);
			below = min(inWater.y, 2.0) * (1.0 - sideways);
		}
		float scattered = 1.0 - exp(-body.Row.Colour.a * thickness);
		within = WaterWithin(WaterSunlightWithin(inWorld, eye, toSun, thickness, gl_FragCoord.xy), toSun);
		vec3 passed = WaterPassed(thickness, below, toSun, WaterSunShare(sunlight, toSun.y), vec3(1.0)) * (1.0 - scattered) * (1.0 - fresnel);
		// One share for every colour is all a blend can take. The rest of the light a
		// bed would send through is added as light.
		float least = min(passed.r, min(passed.g, passed.b));
		hidden = 1.0 - least;
		colour = (passed - least) * BED * (view.Row.Ambient.rgb + sunlight * max(toSun.y, 0.0));
		colour += within * scattered * (1.0 - fresnel);

		vec3 mirror = reflect(-eye, normal);
		vec3 level = SkyMirrored(normalize(vec3(mirror.x, max(abs(mirror.y), 0.004), mirror.z)), toSun, WaterShade(sunlight));
		colour += mix(level, SkyAlong(mirror), painted ? sideways : float(face)) * fresnel;
		colour += sunlight * SunGlitter(normal, eye, toSun, lit, roughness);

		vec4 foam = WaterFoam(inWorld, inWater.x, inFlow, inChannel, sheet, waveNormal, over,
			WaterLeft(over, inRest), footprint, lake || enclosed || painted ? inWater.y : below, inWidth, sunlight, toSun);
		foam.a = max(foam.a * (1.0 - sideways), farSea.White);
		colour = mix(colour, foam.rgb, foam.a);
		hidden = mix(hidden, 1.0, foam.a);
	}
	colour = mix(colour, view.Row.FogColour.rgb * hidden, WaterHaze(distance_));
	outColour = vec4(colour, hidden) * shown;
}
