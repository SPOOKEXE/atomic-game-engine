// One water pixel in a picture that draws the world itself: a mirror's, a doorway's or
// a face of a wormhole's cube. `water-surface.vert` places it, on the same waves as the
// view's own surface.
//
// It also draws the falls of rivers into the copy of the picture that `water-surface.frag`
// mirrors in all other water.
//
// Nothing is bent. What the water lets through is worked out from its depth at rest, and the
// blend unit takes that share of what the picture holds behind it. Where there is a copy of the
// picture before its water, as in a doorway and round a planet, flat water, seas and round lakes
// mirror what stands there, as they do once the eye is through. All other water mirrors only the
// sky. Round water also finds its bed in that copy, for its depth at rest is that of the open sea.
//
// Flat and painted water is drawn in two steps, `view.Row.Wind.x`. Step 1 multiplies the
// picture by what the water lets through of each colour, with the net of light on the bed.
// Step 2 adds the water's own light. Round water and the copy with the falls take one step, 0,
// and one share for every colour.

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
layout(location = 8) in float inLuck;
#endif

// Premultiplied: a is the share of the picture behind that it hides.
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D environmentImage;
layout(set = 2, binding = 1) uniform sampler2D shadowImage;
layout(set = 2, binding = 2) uniform sampler2DArray shoreNow;
layout(set = 2, binding = 3) uniform sampler2DArray shoreLast;
layout(set = 2, binding = 4) uniform sampler2D shoreMemory;
layout(set = 2, binding = 5) uniform sampler2D shoreDrift;
#ifdef WATER_ROUND_RIVER
#define WATER_MIRRORS_SKY
#else
layout(set = 2, binding = 6) uniform sampler2D causticsImage;
// The picture before its water, and its stored depth. Read only where `view.Row.Screen.z` is not 0.
layout(set = 2, binding = 7) uniform sampler2D sceneImage;
layout(set = 2, binding = 8) uniform sampler2D sceneDepth;
#endif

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
#define CROWN_ROWS_BINDING 9
#endif
#include "water-lighting.glsl"
#include "water-shore-memory.glsl"
#include "water-face.glsl"
#ifndef WATER_MIRRORS_SKY
#include "water-caustics.glsl"
#include "scene-depth.glsl"

bool MirrorsSkyOnly() {
	return view.Row.Screen.z <= 0.0;
}

// The near plane may lie aslant, in the plane of the doorway, so the depth is read back with the
// matrix it was stored with, and at the middle of its pixel: with the eye a hand from the
// doorway half a pixel aside is metres.
float SceneDepthAt(vec2 uv) {
	ivec2 size = textureSize(sceneDepth, 0);
	ivec2 pixel = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
	float raw = texelFetch(sceneDepth, pixel, 0).r;
	uv = (vec2(pixel) + 0.5) / vec2(size);
	if (NothingDrawn(raw)) return view.Row.Screen.z;
	mat4 back = view.Row.InverseViewProjection;
	vec4 at = vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, raw, 1.0);
	return 1.0 / dot(vec4(back[0].w, back[1].w, back[2].w, back[3].w), at);
}

// The copy was made before the water.
float GroundDepthAt(vec2 uv) {
	return SceneDepthAt(uv);
}

// Unknown. Counting it for a doorway of the Oasis took as long as it saved.
bool OpenBetween(vec2 one, vec2 other) {
	return false;
}

#endif
#include "water-mirrored.glsl"

// The foam the waves of a shore left at `rest` and the place of its pattern, for `WaterFoam`.
vec3 WaterLeft(WaterShoreSurface over, vec2 rest) {
	if (!over.IsShore || WaterShoreInside(body.Row.Shore, rest).x <= 0.0) return vec3(0.0);
	vec2 at = WaterShorePlace(body.Row.Shore, rest);
	return vec3(textureLod(shoreMemory, at, 0.0).r, rest - textureLod(shoreDrift, at, 0.0).rg);
}

const float STEP_TINT = 1.0;
// Light a bed sends back, for want of the bed itself: it only tints what passes in one step.
const float BED = 0.3;
// Metres of water over a bed that show in full, and how deep the sea is taken to be where the picture holds no bed.
const float FILM = 0.04, DEEPEST = 400.0;
// How steeply a lake's bed is taken to fall from its shore.
const float BANK = 0.7;

// Looks along sight for where it meets the bed of a shore.
const int BED_LOOKS = 4;

// Metres of water before the bed of the shore along sight that goes in at `world`, and in `below`
// those straight over the bed there. Where the bed drops away sight goes on far past it, and there
// the bed has to be as dark as it is deep.
float WaterToBed(WaterShoreSurface over, vec3 world, vec3 eye, inout float below) {
	WaterShore shore = WaterShoreOf(body.Row.Shore);
	float stands = over.Film + over.Ground, steep = max(eye.y, 0.05), thickness = below / steep;
	for (int look = 0; look < BED_LOOKS; look++) {
		vec2 place = world.xz - eye.xz * thickness;
		if (!WaterOverShore(shore, place)) break;
		float depth = -ShoreCellsMixed(shore, place - shore.Corner).Row[0].x;
		float next = max(stands + depth, 0.0) / steep;
		// A bed that rises along sight would throw the looks to and fro.
		thickness = next < thickness ? 0.5 * (thickness + next) : next;
		below = max(depth, 0.0);
	}
	return thickness;
}

void main() {
#ifdef WATER_ROUND
	gl_FragDepth = WaterGoRound();
#endif
	float shown = WaterShown(inRest, inWater, inNormal.y, inWidth);
#ifdef WATER_ROUND_RIVER
	shown *= WaterRiverShown(inWater.y, 0.0);
#elif defined(WATER_ROUND)
	// Metres along sight from the surface to what lies behind it, and whether the picture can tell.
	float behind = DEEPEST;
	bool bedKnown = !MirrorsSkyOnly();
	// By the lens, for a mirror's picture lies somewhere in an image that holds others.
	vec2 uv = OverPicture(vec4((view.Row.ViewProjection * vec4(inWorld, 1.0)).xyw, 0.0), vec4(0.0), 0.0).xy;
	if (bedKnown) {
		float ground = SceneDepthAt(uv), before = AxialDepth(inWorld);
		shown *= WaterClearsGround(ground, before);
		if (ground < view.Row.Screen.z * 0.99) behind = max(ground / before - 1.0, 0.0) * distance(inWorld, view.Row.Eye.xyz);
	}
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
	WaterSheet sheet = SheetAt(inNormal, inFlow, inChannel, inWater.y, inWater.x, inWater.z, WaterAway(distance_) * view.Row.Images.z, inWidth, inLuck, eye);
	shown *= sheet.Cover;
	// For the mirror of other water in the same view only what falls is wanted.
	if (view.Row.Wind.y > 0.0) shown *= smoothstep(0.2, 0.6, sheet.Share);
	if (shown < 0.004) discard;
	bool under = face || painted ? !fromAir : WaterFromInside(waveNormal, eye, inWorld, inWater.y, sheet, below);
	if (enclosed && under && !eyeIn) discard;
	vec3 channel = WaterChannel(inChannel, inWater);
	// What lets light through needs neither the ripples nor the light that is in the water.
	bool tints = view.Row.Wind.x == STEP_TINT;
	// The ripples a pixel cannot hold, on top of what else is in it.
	float ripples = 0.0;
	vec3 normal = waveNormal;
	if (face)
		normal = WaterFaceNormal(inWorld, inNormal, footprint, ripples);
	else if (!tints)
		normal = WaterMicroNormal(WATER_PATTERN(inWorld), waveNormal, inFlow.xz, channel, body.Row.Wind.xy, view.Row.Images.y,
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
	// Of what is behind: its light, and the share of that without the net.
	vec3 pictured, clear;
	// The light of what the water mirrors, and how much of what it mirrors that is.
	vec4 mirrored = vec4(0.0);
	// The light of the bed, as far as it comes through. It has the air of its whole way already.
	vec3 bedLight = vec3(0.0);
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
		pictured = clear = vec3(1.0 - hidden);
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
		// Foam goes by the water under this place, and light by that over what is seen through it.
		float foams = below;
		float thickness = kind == WATER_RIVER ? WaterSightLength(below, lit)
						  : over.IsShore	  ? WaterToBed(over, inWorld, eye, below)
											  : below / max(eye.y, 0.05);
#if defined(WATER_ROUND) && !defined(WATER_ROUND_RIVER)
		if (bedKnown) {
			thickness = behind;
			foams = below = behind * eye.y;
			// As the main surface has them: a film of water ends in no line, and far off the bed is not known that well.
			shown *= mix(smoothstep(0.0, FILM, below), 1.0, smoothstep(20.0, 60.0, WaterAway(distance_)));
			farSea.White *= mix(smoothstep(0.75, 1.0, WaterHeightLeft(below)), 1.0, waterBall);
		}
#endif
		thickness = mix(thickness, sheet.Thickness, sheet.Share);
		below *= 1.0 - sheet.Share;
		foams *= 1.0 - sheet.Share;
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
		if (!tints) within = WaterWithin(WaterSunlightWithin(inWorld, eye, toSun, thickness, gl_FragCoord.xy), toSun);
		vec3 share = WaterSunShare(sunlight, toSun.y);
		float left = (1.0 - scattered) * (1.0 - fresnel);
		vec3 passed = WaterPassed(thickness, below, toSun, share, vec3(1.0)) * left;
		float least = min(passed.r, min(passed.g, passed.b));
		hidden = 1.0 - least;
		pictured = clear = passed;
		colour = vec3(0.0);
#ifndef WATER_ROUND
		if (tints && body.Row.Drying.w > 0.0) {
			vec3 bed = inWorld - eye * thickness;
			pictured = WaterPassed(thickness, below, toSun, share, WaterCaustics(bed, below, toSun)) * left;
		}
#endif
		// One share for every colour is all one blend can take. The rest of the light a
		// bed would send through is added as light.
#if defined(WATER_ROUND) && !defined(WATER_ROUND_RIVER)
		if (bedKnown) {
			vec3 net = body.Row.Drying.w > 0.0 && below > 0.0
						   ? WaterCaustics(WATER_PATTERN((inWorld - eye * thickness)), below, toSun)
						   : vec3(1.0);
			bedLight = textureLod(sceneImage, uv, 0.0).rgb * WaterPassed(thickness, below, toSun, share, net) * left;
			hidden = 1.0;
		} else
#endif
		if (view.Row.Wind.x == 0.0) {
			pictured = clear = vec3(least);
			colour = (passed - least) * BED * (view.Row.Ambient.rgb + sunlight * max(toSun.y, 0.0));
		}
		if (!tints) {
			colour += within * scattered * (1.0 - fresnel);
			vec3 mirror = reflect(-eye, normal);
			float shade = WaterShade(sunlight);
			vec3 level = SkyMirrored(normalize(vec3(mirror.x, max(abs(mirror.y), 0.004), mirror.z)), toSun, shade);
			vec3 sky = mix(level, SkyAlong(mirror), painted ? sideways : float(face));
#ifndef WATER_ROUND
			if (!MirrorsSkyOnly() && !face && !painted)
				sky = Reflected(inWorld, mirror, WaterAway(distance_), spread, toSun, shade, mirrored);
#else
			mirrorShare = fresnel;
			sky = Reflected(inWorld, mirror, WaterAway(distance_), spread, toSun, shade, mirrored);
#endif
			colour += sky * fresnel;
			colour += sunlight * SunGlitter(normal, eye, toSun, lit, roughness);
#ifndef WATER_MIRRORS_SKY
			if (!MirrorsSkyOnly()) colour += LampGlitter(normal, eye, lit, roughness);
#endif
		}

		vec4 foam = WaterFoam(inWorld, inWater.x, inFlow, inChannel, sheet, waveNormal, over,
			WaterLeft(over, inRest), footprint, lake || enclosed || painted ? inWater.y : foams, inWidth, sunlight, toSun);
		foam.a = max(foam.a * (1.0 - sideways), farSea.White);
		colour = mix(colour, foam.rgb, foam.a);
		hidden = mix(hidden, 1.0, foam.a);
		pictured *= 1.0 - foam.a;
		bedLight *= 1.0 - foam.a;
		mirrored *= fresnel * (1.0 - foam.a);
		clear = clear * (1.0 - foam.a) + mirrored.a;
	}
	if (tints) {
		outColour = vec4(mix(vec3(1.0), pictured, shown), 1.0);
		return;
	}
	colour = mix(colour, view.Row.FogColour.rgb * (1.0 - clear), WaterHaze(distance_));
#ifdef WATER_ROUND
	colour = ThroughAir(colour, (waterThere * vec4(inWorld, 1.0)).xyz, 1.0 - clear);
#endif
	colour += mirrored.rgb + bedLight;
	outColour = vec4(colour, hidden) * shown;
}
