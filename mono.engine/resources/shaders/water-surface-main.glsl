// One water pixel, from above or from below.
//
// The scene drawn so far is copied before this runs, colour and linear depth, so
// the water bends and absorbs what is behind it, mirrors what is beside it, and
// foams where its bed is close. It writes its own depth over the scene's: sky,
// fog, particles and lenses after it treat it as the solid thing they see.

#include "projection.glsl"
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

// Alpha is how much of it covers the water a river has run into.
layout(location = 0) out vec4 outColour;
// The distance in x and one in w: Mesa's processor driver blends this target like the first one.
layout(location = 1) out vec4 outDepth;

layout(set = 2, binding = 0) uniform sampler2D sceneImage;
layout(set = 2, binding = 1) uniform sampler2D sceneDepth;
layout(set = 2, binding = 2) uniform sampler2D environmentImage;
layout(set = 2, binding = 3) uniform sampler2D shadowImage;
layout(set = 2, binding = 4) uniform sampler2DArray shoreNow;
layout(set = 2, binding = 5) uniform sampler2DArray shoreLast;
layout(set = 2, binding = 6) uniform sampler2D shoreMemory;
// Of painted water, which has no shore, metres along the view to where sight leaves it.
layout(set = 2, binding = 7) uniform sampler2D shoreDrift;
layout(set = 2, binding = 8) uniform sampler2D causticsImage;
layout(set = 2, binding = 9) uniform sampler2D sunTintImage;
// What the scene behind is made of, where `view.Row.Wind.w` is over 0.
layout(set = 2, binding = 10) uniform sampler2D albedoImage;
layout(set = 2, binding = 11) uniform sampler2D normalImage;
layout(set = 2, binding = 12) uniform sampler2D materialImage;
layout(set = 2, binding = 13) uniform sampler2D emissiveImage;
// What clear things behind this water take, as `eye-tint.frag` says it, or an alpha of 1 for none.
layout(set = 2, binding = 14) uniform sampler2D takesImage;
// The depth of what is solid, where `sceneDepth` has the water that was drawn before this too.
layout(set = 2, binding = 15) uniform sampler2D groundDepth;

#ifdef WATER_ROUND
// Where clouds shade the water their map is bound here, and what clear things tint is left out.
#define WATER_CLOUD_MAP sunTintImage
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

#define WATER_SUN_TINT
#include "light-scatter.glsl"
#include "surface-planes.glsl"
#ifndef WATER_ROUND
#define CROWN_ROWS_BINDING 16
#endif
#include "water-lighting.glsl"
#include "water-solids.glsl"
#include "water-level.glsl"
#include "water-shore-memory.glsl"
#include "water-caustics.glsl"
#include "water-face.glsl"

// The foam the waves of a shore left at `rest` and the place of its pattern, for `WaterFoam`.
vec3 WaterLeft(WaterShoreSurface over, vec2 rest) {
	if (!over.IsShore || WaterShoreInside(body.Row.Shore, rest).x <= 0.0) return vec3(0.0);
	vec2 at = WaterShorePlace(body.Row.Shore, rest);
	return vec3(textureLod(shoreMemory, at, 0.0).r, rest - textureLod(shoreDrift, at, 0.0).rg);
}

// The furthest any solid is taken to be behind the water, in metres.
const float DEEPEST = 400.0;
// Metres of water over the bed that show in full. A flood spreads in a thinner film.
const float FILM = 0.04, FLOOD_FILM = 0.01;
// Steps a mirrored ray takes over the picture, each so many times the last.
const int REFLECTED_STEPS = 20;
const float REFLECTED_GROWTH = 1.4;
// So many steps go this times the first, times one less than their number's power of the growth.
const float REFLECTED_START = 1.0 / (REFLECTED_GROWTH - 1.0);
// How far all of them go, in lengths of the first.
const float REFLECTED_REACH = 2089.2;
// How steeply a mirrored ray climbs at least over the picture. One that hardly climbs would meet
// the next wave, and that one mirrors what stands over it.
const float REFLECTED_RISE = 0.06;

// The way out of the water that mirrors: up, but for the faces of a box and painted water.
vec3 mirrorsUp = vec3(0.0, 1.0, 0.0);

#ifdef WATER_ROUND
layout(std430, set = 2, binding = 16) readonly buffer Solids {
#else
layout(std430, set = 2, binding = 17) readonly buffer Solids {
#endif
	// Zero while nobody knows.
	uint Ready;
	uint Counts[];
} solids;

// Whether the picture shows nothing but sky between two places.
bool OpenBetween(vec2 one, vec2 other) {
	if (solids.Ready == 0u) return false;
	vec2 tiles = vec2(SOLID_TILES);
	uvec2 low = uvec2(min(min(one, other) * tiles, tiles - 1.0));
	uvec2 high = uvec2(min(max(one, other) * tiles, tiles - 1.0)) + 1u;
	return solids.Counts[high.y * SOLID_ROW + high.x] + solids.Counts[low.y * SOLID_ROW + low.x] ==
		solids.Counts[low.y * SOLID_ROW + high.x] + solids.Counts[high.y * SOLID_ROW + low.x];
}

float AxialDepth(vec3 world) {
	return dot(view.Row.CameraDepth, vec4(world, 1.0));
}

// A place along a ray over the picture, its uv in xy and its AxialDepth in z.
//
// @param start Clip x, y, w and the axial depth where the ray begins.
// @param along What a metre of the ray adds to them.
vec3 OverPicture(vec4 start, vec4 along, float travelled) {
	vec4 at = start + along * travelled;
	vec2 ndc = at.xy / max(at.z, 1e-6);
	return vec3(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5, at.w);
}

float SceneDepthAt(vec2 uv) {
	return textureLod(sceneDepth, uv, 0.0).r;
}

// What a ray leaving the water meets on screen, over the sky it meets otherwise.
// How sure it is runs smoothly to nothing wherever the picture has no answer, so
// two pixels side by side never switch between the two. Past what it may have missed the
// ray goes on: behind a thin stem stands the bank, and the sky in its place would show
// as bright grain. One that never comes out again meets no sky, and shows what it went behind,
// if that is no nearer than the water. Returns the sky's share of the light and adds the picture's to
// `seen`, with how much of it there is. `shade` is how much of the sun is hidden there.
//
// Over its upper edge and its sides the picture is taken to go on as it ends there, for a pond in a
// wood mirrors crowns that the eye does not see, and no open sky. The surer the nearer to the edge.
vec3 ReflectedAlong(vec3 from, vec3 ray, float distance, vec3 toSun, float shade, inout vec4 seen) {
	// A wave's back turns the ray down into the next wave, which mirrors much the
	// same sky, and the same bank before it.
	float climbs = dot(ray, mirrorsUp);
	vec3 lifted = normalize(ray + mirrorsUp * (max(abs(climbs), 0.004) - climbs));
	vec3 sky = mirrorsUp.y > 0.5 ? SkyMirrored(lifted, toSun, shade) : SkyAlong(lifted);
	// What the picture does not hold of a river's banks is trees as well as sky.
	if (int(body.Row.Extent.w) == WATER_RIVER) sky *= waterSky;
	if (view.Row.Wind.x > 0.0) return sky;
#ifdef WATER_ROUND
	// Far round a ball what stands behind the water has sunk under its level, and is not in it.
	float held = 1.0 - waterBall;
	if (held <= 0.0) return sky;
#endif
	lifted = normalize(ray + mirrorsUp * (max(abs(climbs), REFLECTED_RISE) - climbs));
	float reach = 0.15 + distance * 0.01;
	vec4 start = vec4((view.Row.ViewProjection * vec4(from, 1.0)).xyw, AxialDepth(from));
	vec4 along = vec4((view.Row.ViewProjection * vec4(lifted, 0.0)).xyw, dot(view.Row.CameraDepth.xyz, lifted));
	// The share of the ray that has met nothing yet, and of what it met but shows as sky.
	float left = 1.0, open = 0.0;
	// The end of the last step, and how far behind a solid it was, at most 0 where it was not.
	float before = 0.0, behind = 0.0;
	vec2 last = OverPicture(start, along, 0.0).xy;
	// Where it leaves off: its last step, or where it comes to the eye.
	float whole = reach * REFLECTED_REACH;
	if (along.w < 0.0) whole = min(whole, max(start.w - view.Row.Screen.w, 0.0) / -along.w);
	if (along.z < 0.0) whole = min(whole, max(start.z - 1e-4, 0.0) / -along.z);
	vec2 end = clamp(OverPicture(start, along, whole).xy, 0.0, 1.0);
	// Where it last went behind something, and whether that may stand for what is there.
	vec2 into = vec2(0.0);
	float hidden = 0.0;
#ifdef WATER_ROUND
	// Over a sea most steps pass nothing at all. The first that may is found by halving.
	int first = 0;
	vec2 begins = clamp(last, 0.0, 1.0);
	if (!OpenBetween(begins, end) && OpenBetween(begins, begins))
		for (int most = REFLECTED_STEPS; first < most;) {
			int middle = (first + most + 1) / 2;
			float travelled = reach * REFLECTED_START * (pow(REFLECTED_GROWTH, float(middle)) - 1.0);
			if (travelled < whole && OpenBetween(begins, clamp(OverPicture(start, along, travelled).xy, 0.0, 1.0))) {
				first = middle;
				before = travelled;
			} else {
				most = middle - 1;
			}
		}
	reach *= pow(REFLECTED_GROWTH, float(first));
	last = OverPicture(start, along, before).xy;
#else
	const int first = 0;
#endif
	for (int index = first; index < REFLECTED_STEPS; index++) {
		// In the open with nothing ahead, it meets the sky.
		if (behind <= 0.0 && OpenBetween(clamp(last, 0.0, 1.0), end)) {
			hidden = 0.0;
			break;
		}
		float travelled = before + reach;
		vec3 at = OverPicture(start, along, travelled);
		if (at.z <= view.Row.Screen.w || abs(at.x - 0.5) > 1.0 || at.y > 1.0) break;
		float solid = SceneDepthAt(clamp(at.xy, 0.0, 1.0));
		// A long last step can pass the far plane, which is still open sky.
		float beyond = solid < view.Row.Screen.z * 0.99 ? at.z - solid : 0.0;
		if (beyond > 0.0) {
			float far = before, deep = behind;
			vec2 uv = last;
			// Halve the last step to find where it went behind, if it did not begin there.
			if (behind <= 0.0) {
				float near = before;
				far = travelled;
				for (int turn = 0; turn < 5; turn++) {
					float middle = (near + far) * 0.5;
					vec3 place = OverPicture(start, along, middle);
					if (SceneDepthAt(clamp(place.xy, 0.0, 1.0)) < place.z) far = middle;
					else near = middle;
				}
				vec3 place = OverPicture(start, along, far);
				uv = place.xy;
				deep = place.z - SceneDepthAt(clamp(uv, 0.0, 1.0));
				into = clamp(uv, 0.0, 1.0);
				hidden = smoothstep(0.7, 0.9, (place.z - deep) / start.w);
			}
			// Further behind than a step is the gap under something, not a face.
			float gap = deep / (reach * 0.5 + 0.3);
			if (gap < 1.0) {
				float aside = smoothstep(0.0, 0.5, abs(uv.x - 0.5) - 0.5), over = smoothstep(0.0, 1.0, -uv.y);
				float sure = smoothstep(0.0, 0.12, 1.0 - uv.y) * (1.0 - 0.7 * over) * (1.0 - aside);
#ifdef WATER_ROUND
				sure *= held;
#endif
				// A solid under the surface is seen through it, not in it.
				float met = left * (1.0 - smoothstep(0.5, 1.0, gap)) * smoothstep(-0.05, 0.05, dot(lifted, mirrorsUp) * far);
				seen += vec4(textureLod(sceneImage, clamp(uv, 0.0, 1.0), 0.0).rgb, 1.0) * met * sure;
				open += met * (1.0 - sure);
				left -= met;
				if (left < 0.02) break;
			}
		} else {
			hidden = 0.0;
		}
		before = travelled;
		behind = beyond;
		last = at.xy;
		reach *= REFLECTED_GROWTH;
	}
#ifdef WATER_ROUND
	hidden *= held;
#endif
	seen += vec4(textureLod(sceneImage, into, 0.0).rgb, 1.0) * left * hidden;
	return sky * (open + left * (1.0 - hidden));
}

#ifdef WATER_ROUND_RIVER
// The share of the water's light that `Reflected` gives.
float mirrorShare = 1.0;
#endif

// What the slopes inside one pixel mirror between them. `spread` is how far those
// slopes stray, as a standard deviation: a pixel far off holds whole ripples, and
// they draw a reflection out up and down.
vec3 Reflected(vec3 from, vec3 mirror, float distance, float spread, vec3 toSun, float shade, out vec4 seen) {
	vec3 total = vec3(0.0);
	seen = vec4(0.0);
#ifdef WATER_ROUND_RIVER
	// Seen from above it mirrors little, and one ray does.
	float second = 0.5 * smoothstep(0.05, 0.1, mirrorShare);
	// The lower one stops at the horizon: turned back up from under it, it would pass over the bank that far water mirrors.
	float apart = 3.2 * second * spread, lower = min(apart, max(dot(mirror, mirrorsUp), 0.0));
	for (int index = 0; index < (second > 0.0 ? 2 : 1); index++) {
		vec3 ray = normalize(mirror + mirrorsUp * (index == 0 ? -lower : apart));
		vec4 met = vec4(0.0);
		float weight = index == 0 ? 1.0 - second : second;
		total += ReflectedAlong(from, ray, distance, toSun, shade, met) * weight;
		seen += met * weight;
	}
	return total;
#else
#ifdef WATER_ROUND
	// A sea fills more of the picture than a pond, and its waves blur what it mirrors.
	const int RAYS = 2;
#else
	const int RAYS = 4;
#endif
	for (int index = 0; index < RAYS; index++) {
		// The middles of equal shares of the slopes. A slope turns a ray twice as far.
#ifdef WATER_ROUND
		float share = index == 0 ? -0.8 : 0.8;
#else
		float share = index == 0 ? -1.15 : index == 1 ? -0.32 : index == 2 ? 0.32 : 1.15;
#endif
		vec3 ray = normalize(mirror + mirrorsUp * (share * spread * 2.0));
		total += ReflectedAlong(from, ray, distance, toSun, shade, seen);
	}
	seen *= 1.0 / float(RAYS);
	return total * (1.0 / float(RAYS));
#endif
}

// Metres of water straight up from a place on the bed that is seen through this pixel.
// Water that climbs away from the eye has that place further up its slope, often higher
// than the pixel itself, so the surface goes on at its slope from here.
float WaterOverBed(vec3 bed) {
	return dot(inWorld - bed, inNormal) / max(inNormal.y, 0.1);
}

// The sun's share of the light a bed sends to the eye. The deferred light is worked out again
// for the sun alone, so lamps, light a thing sends itself and the shine on it have no part in it.
//
// @param shown The light the picture has there.
// @param facing The way the ground faces, for a bed whose own normal is not known.
vec3 SunShareOf(vec2 seen, vec3 shown, vec3 bed, vec3 facing, vec3 sunlight, vec3 toSun) {
	if (view.Row.Wind.w > 0.0) {
		ivec2 texel = ivec2(seen / view.Row.Screen.xy * view.Row.Wind.w);
		vec4 packed_ = texelFetch(normalImage, texel, 0);
		if (packed_.a >= 0.5) {
			float metalness = SurfaceMetalness(packed_.a, texelFetch(materialImage, texel, 0).g);
			vec3 matte = 0.96 * (1.0 - metalness) * texelFetch(albedoImage, texel, 0).rgb;
			float lambert = max(dot(normalize(packed_.xyz * 2.0 - 1.0), toSun), 0.0);
			vec3 direct = matte * lambert * sunlight * (1.0 - WaterHaze(distance(bed, view.Row.Eye.xyz)));
			return min(direct / max(shown, vec3(1e-5)), vec3(1.0));
		}
	}
	return WaterSunShare(sunlight, dot(facing, toSun));
}

// The picture without the flash of single grains, in water that the lighting of the scene does not
// know, `QuietWater`.
vec3 QuietAt(vec2 seen) {
	vec3 shown = textureLod(sceneImage, seen, 0.0).rgb;
	int kind = int(body.Row.Extent.w);
	if (view.Row.Wind.w <= 0.0 || (kind != WATER_RIVER && kind != WATER_CELLS)) return shown;
	vec2 share = view.Row.Wind.w / view.Row.Screen.xy;
	if (texelFetch(normalImage, ivec2(seen * share), 0).a < 0.85) return shown;
	vec4 kept = textureGather(emissiveImage, seen * share / vec2(textureSize(emissiveImage, 0)), 3);
	float most = max(max(kept.x, kept.y), max(kept.z, kept.w));
	if (UnpackScatter(most).Spark <= 1.5 * SCATTER_DUST) return shown;
	// A grain is at most two pixels wide, and no two that flash lie side by side for long.
	for (int side = 0; side < 4; ++side) {
		vec2 off = 2.5 * vec2(side < 2 ? side * 2 - 1 : 0, side < 2 ? 0 : side * 2 - 5);
		shown = min(shown, textureLod(sceneImage, seen + off * view.Row.Screen.xy, 0.0).rgb);
	}
	return shown;
}

// Nepers the clear things behind this water take at `seen`.
vec3 TakesAt(vec2 seen) {
	vec4 takes = texelFetch(takesImage, min(ivec2(seen / view.Row.Screen.xy), textureSize(takesImage, 0) - 1), 0);
	return takes.a > 0.5 ? vec3(0.0) : max(takes.rgb, vec3(0.0));
}

// The sky along `way`, through the clear things that stand before it at `seen`.
vec3 SkyBehind(vec2 seen, vec3 way) {
	return SkyAlong(way) * exp(-TakesAt(seen));
}

// What lamps send to the eye off the water: a path under each, broken by the waves. How strong a lamp
// is says how far it lights the ground, and its glint is seen from further. Only a lamp that is
// seen has one, for what hides it from the eye mostly hides it from the water before the eye too.
vec3 LampGlitter(vec3 normal, vec3 eye, float lit, float roughness) {
	// Metres of lantern round a flame, which do not hide it.
	const float HOUSING = 1.5;
	vec3 sent = vec3(0.0);
	for (int index = 0; index < WATER_MAXIMUM_LAMPS && view.Row.LampPlace[index].w > 0.0; index++) {
		vec4 lamp = view.Row.LampPlace[index];
		vec4 seen = view.Row.ViewProjection * vec4(lamp.xyz, 1.0);
		if (seen.w <= view.Row.Screen.w) continue;
		vec2 at = vec2(seen.x, -seen.y) / seen.w * 0.5 + 0.5, edge = min(at, 1.0 - at);
		float shows = smoothstep(0.0, 0.02, min(edge.x, edge.y));
		if (shows <= 0.0 || textureLod(groundDepth, at, 0.0).r < AxialDepth(lamp.xyz) - HOUSING) continue;
		vec3 way = lamp.xyz - inWorld;
		float squared = dot(way, way);
		sent += view.Row.LampColour[index].rgb * SunGlitter(normal, eye, way / sqrt(squared), lit, roughness) * shows /
				(1.0 + squared);
	}
	return sent;
}

void main() {
#ifdef WATER_ROUND
	gl_FragDepth = WaterGoRound();
	// Most of the ground of a planet lies over its sea, and hides it.
	float clears = WaterClearsGround(texelFetch(groundDepth, ivec2(gl_FragCoord.xy), 0).r, AxialDepth(inWorld));
	if (clears <= 0.0) discard;
#endif
	vec2 uv = gl_FragCoord.xy * view.Row.Screen.xy;
	float shown = WaterShown(inRest, inWater, inNormal.y, inWidth);
#ifdef WATER_ROUND
	shown *= clears;
#endif
	// What a fall beat up goes on over the lake it falls into: there the river gives way to the
	// lake, and its foam alone is left. The banks and the last of it fade.
	float carries = int(body.Row.Extent.w) == WATER_RIVER && shown < 1.0
						? smoothstep(0.02, 0.12, inChannel.w) *
							  smoothstep(0.0, 0.2, inWater.x)
						: 0.0;
	if (max(shown, carries) < 0.004) discard;

	vec3 toEye = view.Row.Eye.xyz - inWorld;
	float distance_ = length(toEye);
	vec3 eye = toEye / max(distance_, 1e-4);
	bool enclosed = WaterEnclosed(body.Row), painted = WaterPainted(body.Row), eyeIn = body.Row.Rows.z > 0.5;
	bool fromAir = painted ? WaterFromAir() : dot(inNormal, eye) >= 0.0;
	bool below = WaterSeenBelow(inWorld, eye);
	// From the air the back of a box is hidden by its front.
	if ((enclosed || painted) && !eyeIn && !fromAir) discard;
	// Painted water bends from level to steep, and all below goes with it. A box has edges.
	float sideways = WaterSideways(inNormal);
	bool face = !painted && sideways > 0.5;
	if (face) mirrorsUp = inNormal;
	else if (painted) mirrorsUp = normalize(mix(mirrorsUp, inNormal, sideways));
	float axial = AxialDepth(inWorld);
	// What is behind, unbent, and the way it faces.
	vec2 middle = LensMiddle(view.Row.ViewProjection);
	float straight = SceneDepthAt(uv);
	vec3 seenBed = WorldAtLinearDepth(view.Row.InverseViewProjection, view.Row.CameraDepth, middle, uv, straight);
	vec3 facing = cross(dFdx(seenBed), dFdy(seenBed));
	facing /= max(length(facing), 1e-12) * (dot(facing, view.Row.Eye.xyz - seenBed) < 0.0 ? -1.0 : 1.0);
	float footprint = WaterFootprint(distance_, eye), rippled = WaterRippleFootprint(distance_, eye);

	vec4 grain = WaterGrain(distance_, eye, footprint);
	WaterShoreSurface over = WaterWavesOver(inRest, inWater.x, grain, 0.0);
	vec3 waveNormal = face ? inNormal : WaterWaveNormal(inNormal, over.Wave.Normal);
	WaterSheet sheet = SheetAt(inNormal, inFlow, inChannel, inWater.y, inWater.x, inWater.z, WaterAway(distance_) * view.Row.Images.z, inWidth, inLuck);
	shown *= sheet.Cover;
	carries *= 1.0 - sheet.Share;
	if (max(shown, carries) < 0.004) discard;
	bool under = face || painted ? !fromAir : WaterFromInside(waveNormal, eye, inWorld, inWater.y, sheet, below);
	if (enclosed && under && !eyeIn) discard;

	vec2 flow = inFlow.xz;
	vec3 channel = WaterChannel(inChannel, inWater);
	// The ripples a pixel cannot hold, on top of what else is in it.
	float ripples;
	vec3 normal = face
					  ? WaterFaceNormal(inWorld, inNormal, footprint, ripples)
					  : WaterMicroNormal(WATER_PATTERN(inWorld), waveNormal, flow, channel, body.Row.Wind.xy, view.Row.Images.y,
							view.Row.Eye.w, rippled, body.Row.Look.z * (1.0 + inFlow.w * 2.0), ripples);
	float choppy = face ? 0.0 : WaterChopShare(over) * body.Row.Look.z;
	if (choppy > 0.0) {
		vec2 chop = WaterChop(inWorld.xz, body.Row.Wind.xy, view.Row.Eye.w, rippled, choppy);
		normal = normalize(normal - vec3(chop.x, 0.0, chop.y));
	}
	float lost = under ? 0.0 : WaterLostSlope(over, int(body.Row.Flow.w), inWater.x, grain);
	WaterFarSea farSea = WaterFarOver(inWorld, inWater.x, lost);
	if (farSea.Share > 0.0) normal = WaterLeant(normal, eye, farSea.Lean);
	if (painted) {
		if (sideways > 0.0) {
			float steep;
			normal = mix(normal, WaterFaceNormal(inWorld, inNormal, footprint, steep), sideways);
			ripples = mix(ripples, steep, sideways);
		}
		// Between the corners of a triangle it may lean away from the eye.
		float leans = dot(normal, eye) * (under ? -1.0 : 1.0);
		normal = normalize(normal + eye * (under ? -1.0 : 1.0) * max(0.03 - leans, 0.0));
	}

	vec3 toSun = -normalize(view.Row.Sun.xyz);
	vec3 sunlight = WaterSunlight(inWorld, toSun);
	waterSky = WaterSkyOver(inWorld, inNormal);
	vec3 within = WaterWithin(sunlight, toSun);

	float refraction = body.Row.Look.x * (1.0 - view.Row.Wind.y);
	// The light the water sends itself, which the fog in front of it lies over.
	vec3 colour, floating = vec3(0.0);
	if (under) carries = 0.0;
	// What the finished picture shows through it and mirrored in it, and its share of the
	// pixel. That has the fog of its whole way already.
	vec3 pictured = vec3(0.0), clear = vec3(0.0);
	if (under) {
		vec3 inwards = -normal;
		vec3 leaving = refract(-eye, inwards, WATER_INDEX);
		float cosine = clamp(dot(eye, inwards), 0.0, 1.0);
		if (dot(leaving, leaving) < 0.5) {
			// Past the critical angle the surface is a mirror of the deep.
			colour = within * mix(0.6, 1.0, cosine);
		} else {
			float bend = pow(1.0 - clamp(dot(leaving, normal), 0.0, 1.0), 5.0);
			vec2 bend_ = normal.xz;
			if (face || painted) {
				// Only its ripples bend what stands behind a face.
				vec3 off = normal - inNormal;
				mat4 lens = view.Row.ViewProjection;
				bend_ = vec2(dot(off, normalize(vec3(lens[0][0], lens[1][0], lens[2][0]))),
					-dot(off, normalize(vec3(lens[0][1], lens[1][1], lens[2][1]))));
			}
			vec2 seen = clamp(uv + bend_ * 0.06 * refraction, vec2(0.0), vec2(1.0));
			float solid = SceneDepthAt(seen);
			float mirrored = 0.02 + 0.98 * bend;
			colour = within * mirrored;
			if (solid < view.Row.Screen.z * 0.99 && solid > axial) {
				clear = vec3(1.0 - mirrored);
				pictured = QuietAt(seen) * clear;
			} else {
				colour += SkyBehind(seen, leaving) * (1.0 - mirrored);
			}
		}
	} else {
		float stirred = WaterStirred(footprint);
		float spread = clamp(0.03 + 0.25 * body.Row.Look.y + 0.05 * sqrt(footprint) + 0.06 * stirred, 0.0, 0.18);
		spread = min(sqrt(spread * spread + 0.5 * ripples * ripples), 0.3);
		float lit = max(dot(normal, eye), 0.03);
		float fresnel = WaterFresnel(lit, spread);

		// How far the bend may go.
		float behind = max(straight - axial, 0.0), towards = max(dot(view.Row.CameraDepth.xyz, -eye), 1e-4);
		// Metres until sight comes out of a box again, and whether what is behind is past that.
		float exit = enclosed ? WaterExit(body.Row, inWorld, -eye) : DEEPEST * 4.0;
		if (painted) exit = min(max(textureLod(shoreDrift, uv, 0.0).r - axial, 0.0) / towards, exit);
		bool beyond = behind / towards > exit + 0.02;
		// Its bent way through all of a box.
		vec3 leaves = inWorld, onward = -eye;
		float across = enclosed ? WaterAcross(inWorld, eye, inNormal, leaves, onward) : 0.0;
		if (painted) {
			across = exit;
			leaves = inWorld - eye * exit;
		}
		bool river = int(body.Row.Extent.w) == WATER_RIVER;
		float shoreDepth = DEEPEST, levels = 0.0, risen = 1.0;
		if (straight < view.Row.Screen.z * 0.99 && !beyond && !face) {
			shoreDepth = WaterOverBed(seenBed);
			// The bed goes on under the surface as it lies where it is seen.
			vec2 before = inWorld.xz - seenBed.xz;
			float rises = -dot(facing.xz, before) / max(facing.y, 0.2);
			levels = WaterLevels(inRest, facing, inWater.z - seenBed.y - rises, inWater.x) *
					 (1.0 - smoothstep(20.0, 80.0, length(before)));
			if (levels > 0.0) {
				shoreDepth = mix(shoreDepth, inWater.z + WaterLap(seenBed.xz) - seenBed.y, levels);
				risen = mix(1.0, WaterTakesOver(inWorld.y - seenBed.y - rises), levels);
			}
		}
		// The bed of a river that `Terrain` dug has the same section all along. Stones and mud
		// lie on it, and the rim of the water winds between them: in bends of some metres, with
		// smaller ones on them. They go by the way along the river, which stays the same when the
		// world's zero moves. Foam thins out before it gets there. A fall keeps its
		// own edge, down to where it has landed, for the rock behind it is no shore.
		float foamy = 1.0;
		float near = (1.0 - smoothstep(40.0, 60.0, distance_)) * (1.0 - max(sheet.Share, sheet.Bent));
		if (river && inWidth > 0.0 && near > 0.0) {
			float side = min(abs(inChannel.y) * 2.0 / inWidth, 1.0);
			float deep = inWater.y / max(1.0 - side * side, 0.05);
			float lies = 0.62 * LookNoise(vec3(inChannel.xy * 0.17, 3.0)) +
						 0.28 * LookNoise(vec3(inChannel.xy * 0.55, 7.0)) +
						 0.1 * LookNoise(vec3(inChannel.xy * 2.6, 11.0));
			// Past its last edge the sight goes on to lower ground, which is not under this water.
			shoreDepth = min(shoreDepth, inWater.y);
			shoreDepth -= near * min(0.25, 0.5 * deep) * smoothstep(0.25, 0.75, lies) * smoothstep(0.5, 0.8, side);
			foamy = mix(1.0, smoothstep(0.1, 0.8, shoreDepth / clamp(0.5 * deep, 0.02, 0.2)), near);
		}
		// A film of water ends in no line. Far off the bed is not known that well, and the
		// film is under a pixel wide.
		float film = int(body.Row.Extent.w) == WATER_CELLS ? FLOOD_FILM : FILM;
#ifdef WATER_ROUND_RIVER
		shown *= mix(WaterRiverShown(shoreDepth, film), inCarries.y, max(sheet.Share, sheet.Bent));
#else
		shown *= risen * mix(smoothstep(0.0, film, shoreDepth), 1.0,
			max(smoothstep(20.0, 60.0, WaterAway(distance_)) * (1.0 - levels), max(sheet.Share, sheet.Bent)));
#endif
		vec4 foam = WaterFoam(inWorld, inWater.x, inFlow, inChannel, sheet, waveNormal, over,
			WaterLeft(over, inRest), footprint, shoreDepth, inWidth, sunlight, toSun);
#ifdef WATER_ROUND
		// Far off the bed is not known that well.
		farSea.White *= mix(smoothstep(0.75, 1.0, WaterHeightLeft(shoreDepth)), 1.0, waterBall);
#endif
		foam.a = max(foam.a * foamy * (1.0 - sideways), farSea.White);
		carries *= foam.a;
		// The foam of two falls lies one over the other, and the clear water of the upper would hide the lower.
		if (shown < 0.004 && carries < 0.12) discard;
		floating = foam.rgb;
		// Thick foam hides the rest, which is then worked out no closer than it shows.
		bool hidden = foam.a > 0.85;

		// A wave bends the bed as a whole. A ripple shifts it as light bends, by a quarter of its
		// slope and the water behind it, but by no more than a hand of water would: a ripple is
		// that short, and shifted further than its length the bed is torn into teeth. 0.18 is
		// that quarter for a view 70 degrees high. A longer lens gets too little bend, not too much.
		float bends = 0.12 * min(behind, 2.0) / (1.0 + WaterAway(axial) * 0.12);
		float shifts = min(bends, 0.18 * min(behind, 0.25) / max(WaterAway(axial), 0.5));
		vec2 bend = (waveNormal.xz * bends + (normal.xz - waveNormal.xz) * shifts) * refraction;
		if (face || (painted && sideways > 0.0)) {
			float all = min(behind / towards, exit + 200.0);
			vec3 inside = refract(-eye, normal, 1.0 / 1.333);
			// The ripples move what is behind the box as they move the place sight comes out at.
			vec3 place = beyond ? leaves + onward * (all - exit) + (inside - refract(-eye, inNormal, 1.0 / 1.333)) * across
								: inWorld + inside * all;
			vec4 shows = view.Row.ViewProjection * vec4(place, 1.0);
			vec2 through = shows.w > view.Row.Screen.w
							   ? (vec2(shows.x, -shows.y) / shows.w * 0.5 + 0.5 - uv) * refraction
							   : vec2(0.0);
			bend = painted ? mix(bend, through, sideways) : through;
		}
		vec2 seen = clamp(uv + bend, vec2(0.001), vec2(0.999));
		float solid = SceneDepthAt(seen);
		if (solid < axial) {
			// The bend reached something in front of the water.
			seen = uv;
			solid = straight;
		}
		bool open = solid >= view.Row.Screen.z * 0.99;
		// Sight that a side of the box threw another way goes through the glass where it comes out,
		// and the picture has the colour of what stands before `seen`.
		vec3 changes = vec3(1.0);
		if (enclosed && beyond && dot(onward, eye) > -0.999) {
			vec4 out_ = view.Row.ViewProjection * vec4(leaves, 1.0);
			vec2 at = vec2(out_.x, -out_.y) / max(out_.w, 1e-4) * 0.5 + 0.5;
			changes = min(exp(TakesAt(seen) - TakesAt(clamp(at, vec2(0.0), vec2(0.999)))), vec3(8.0));
		}
		// Tens of kilometres off the depth image is hundreds of metres coarse, and a bed can
		// read as before the water over it.
		float thickness =
			open ? DEEPEST : max(solid - axial, 0.0) / towards;
		vec3 bed =
			WorldAtLinearDepth(view.Row.InverseViewProjection, view.Row.CameraDepth, middle, seen, solid);
		float below = open ? DEEPEST : max(WaterOverBed(bed), 0.0);
		// The straight line to what is behind a river runs on far longer than its light does, and
		// what is much further off is past the edge of its bed, with air before it.
		bool past = river && thickness > 6.0 * inWater.y + 1.0;
		if (river) {
			thickness = min(thickness, WaterSightLength(inWater.y, lit));
			below = past ? inWater.y : min(below, inWater.y);
		} else if (enclosed || painted) {
			// Light has not gone through the water to what is behind it.
			past = thickness > exit + 0.02;
			if (past) thickness = across;
			// Nor does it gather in a net on the top of other water, which lets it through to the ground.
			bool onWater = solid < textureLod(groundDepth, seen, 0.0).r;
			// Seen through its side, painted water stands about as high over the bed as it is thick.
			float stands = painted ? max(inWater.z - bed.y, min(thickness, 4.0) * sideways) : inWater.z - bed.y;
			below = past || open || onWater ? 0.0 : clamp(stands, 0.0, inWater.y);
		}
		// Past the back of a fall there is air up to the rock.
		thickness = mix(thickness, min(thickness, sheet.Thickness), sheet.Share);
		below *= 1.0 - sheet.Share;
		float scattered = 1.0 - exp(-body.Row.Colour.a * thickness);
#ifdef WATER_ROUND_RIVER
		// Sight does not get so far into brown water that the light there is another.
		if (!hidden && body.Row.Colour.a < 1.5)
#else
		if (!hidden && !face)
#endif
			within = WaterWithin(WaterSunlightWithin(inWorld, eye, toSun, thickness, gl_FragCoord.xy), toSun);
		vec3 sky = vec3(0.0);
		float left = (1.0 - scattered) * (1.0 - fresnel);
		if (open && past) sky = SkyBehind(seen, -eye) * changes * WaterPassed(thickness, below, toSun, vec3(0.0), vec3(1.0)) * left;
#ifdef WATER_ROUND_RIVER
		if (!open && left > 0.004) {
#else
		if (!open) {
#endif
			vec3 shown_ = QuietAt(seen) * changes;
			vec3 sun = SunShareOf(seen, shown_, bed, facing, WaterSunlight(bed, toSun), toSun);
			clear = WaterPassed(thickness, below, toSun, sun, vec3(1.0)) * left;
			vec3 net = body.Row.Drying.w > 0.0 && !hidden && below > 0.0 ? WaterCaustics(WATER_PATTERN(bed), below, toSun) : vec3(1.0);
			pictured = shown_ * WaterPassed(thickness, below, toSun, sun, net) * left;
		}

		vec4 mirrored;
		vec3 mirror = reflect(-eye, normal);
		float shade = WaterShade(sunlight);
		if (hidden) {
			mirrored = vec4(0.0);
			sky += SkyMirrored(vec3(mirror.x, max(abs(mirror.y), 0.004), mirror.z), toSun, shade) * fresnel;
		} else {
#ifdef WATER_ROUND_RIVER
			mirrorShare = fresnel;
#endif
			sky += Reflected(inWorld, mirror, WaterAway(distance_), spread, toSun, shade, mirrored) * fresnel;
		}
		colour = within * scattered * (1.0 - fresnel) + sky;
		pictured += mirrored.rgb * fresnel;
		clear += mirrored.a * fresnel;

		// The sun's glitter: ripples and waves a pixel cannot hold spread it instead.
		float roughness = WaterRoughness(inFlow.w, footprint, stirred,
			ripples * ripples + lost);
		colour += sunlight * SunGlitter(normal, eye, toSun, lit, roughness) + LampGlitter(normal, eye, lit, roughness);

		colour = mix(colour, foam.rgb, foam.a);
		pictured *= 1.0 - foam.a;
		clear *= 1.0 - foam.a;
	}

	float haze = WaterHaze(distance_);
	colour = mix(colour, view.Row.FogColour.rgb * (1.0 - clear), haze) + pictured;
	if (carries > 0.0) {
		float covers = shown + (1.0 - shown) * carries;
		colour = mix(mix(floating, view.Row.FogColour.rgb, haze), colour, shown / covers);
		shown = covers;
	}
	outColour = vec4(colour, shown);
	outDepth = vec4(axial, 0.0, 0.0, 1.0);
}
