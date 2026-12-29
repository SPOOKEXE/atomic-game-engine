#version 450
#extension GL_GOOGLE_include_directive : require

// The ground of a shore between two waves: dark where it is wet, shining where water still
// stands or runs on it, and the thin sheet of the wave itself, which is thinner than the
// ground of the map is exact. Drawn over the lit scene before the surface, on whatever
// solid is there: sand, a rock, a part or the wall of a cliff.

#include "projection.glsl"
#include "water-common.glsl"
#include "water-micro-normal.glsl"
#include "water-shore-memory.glsl"

layout(location = 0) flat in int inPiece;
// Light to add, and in alpha the share of the picture that stays.
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D sceneDepth;
layout(set = 2, binding = 1) uniform sampler2D environmentImage;
layout(set = 2, binding = 2) uniform sampler2D shadowImage;
layout(set = 2, binding = 3) uniform sampler2D reliefImage;
layout(set = 2, binding = 4) uniform sampler2DArray shoreNow;
layout(set = 2, binding = 5) uniform sampler2DArray shoreLast;
layout(set = 2, binding = 6) uniform sampler2D shoreMemory;
layout(set = 2, binding = 7) uniform sampler2D shoreDrift;

layout(set = 3, binding = 0) uniform View {
	WaterView Row;
} view;
layout(set = 3, binding = 1) uniform Body {
	WaterBodyRow Row;
} body;
layout(set = 3, binding = 2) uniform Waves {
	WaterWaveRow Row[WATER_MAXIMUM_WAVES];
} waves;
layout(set = 3, binding = 3) uniform Wakes {
	WaterWake Row[WATER_MAXIMUM_WAKES];
} wakes;

#include "water-lighting.glsl"

// What wet sand sends back of the light that dry sand does.
const float WET_LIGHT = 0.52;
// Metres of water that look like water and no more like wet ground.
const float SHEET = 0.05;
// Share of the ripples of open water that a sheet this thin still has.
const float SHEET_RIPPLES = 0.6;
// How wet ground has to be before the water between its grains closes into a mirror.
const float CLOSES = 0.35;
// Share that freshly wet sand has of the mirror of a sheet of water, and how rough its own is
// once the sheet has drained, and when it is about to break up.
const float SAND_MIRRORS = 0.75, SAND_FRESH = 0.24, SAND_DULL = 0.45;
// How far its grains lean.
const float GRAINS = 0.12;

vec3 PlaceAt(ivec2 pixel) {
	pixel = clamp(pixel, ivec2(0), textureSize(sceneDepth, 0) - 1);
	vec2 uv = (vec2(pixel) + 0.5) * view.Row.Screen.xy;
	return WorldAtLinearDepth(view.Row.InverseViewProjection, view.Row.CameraDepth,
		LensMiddle(view.Row.ViewProjection), uv, texelFetch(sceneDepth, pixel, 0).r);
}

// The way the solid at a pixel faces, from the nearer of its neighbours on each side, so
// that an edge does not bend it.
vec3 FacingAt(ivec2 pixel, vec3 world, vec3 eye) {
	vec3 left = world - PlaceAt(pixel - ivec2(1, 0)), right = PlaceAt(pixel + ivec2(1, 0)) - world;
	vec3 above = world - PlaceAt(pixel - ivec2(0, 1)), below = PlaceAt(pixel + ivec2(0, 1)) - world;
	vec3 across = dot(left, left) < dot(right, right) ? left : right;
	vec3 down = dot(above, above) < dot(below, below) ? above : below;
	vec3 facing = cross(across, down);
	float size = length(facing);
	if (size < 1e-12) return vec3(0.0, 1.0, 0.0);
	facing /= size;
	return dot(facing, eye) < 0.0 ? -facing : facing;
}

// The way the ground at a pixel faces with its ripples, and with grains too fine for its maps:
// a wet beach breaks the sun up into glints. They fade out where a pixel holds many.
vec3 ReliefAt(ivec2 pixel, vec3 facing, vec3 world, float distance_) {
	vec3 relief = facing;
	if (body.Row.Drying.z > 0.5) {
		// It may be of another size than this picture.
		vec2 uv = (vec2(pixel) + 0.5) * view.Row.Screen.xy;
		relief = texelFetch(reliefImage, ivec2(uv * vec2(textureSize(reliefImage, 0))), 0).rgb * 2.0 - 1.0;
		relief = dot(relief, relief) > 0.25 ? normalize(relief) : facing;
	}
	float seen = 1.0 - smoothstep(0.004, 0.03, WaterAway(distance_) * view.Row.Images.z);
	if (seen > 0.0)
		relief.xz += (RippleNoise(world.xz * 60.0, 0x53414E44u).xy + RippleNoise(world.xz * 23.0, 0x57455453u).xy - 1.0) * GRAINS * seen;
	return normalize(relief);
}

// What the waves left at `place`, rounder than the texels it is kept in: their edges are
// a hand wide, and a line between wet and dry ground would show them as steps.
vec4 LeftAt(vec2 place) {
	vec2 middle = WaterShorePlace(body.Row.Shore, place), apart = 0.6 / vec2(textureSize(shoreMemory, 0));
	vec4 a = textureLod(shoreMemory, middle + apart, 0.0), b = textureLod(shoreMemory, middle - apart, 0.0);
	vec4 c = textureLod(shoreMemory, middle + vec2(apart.x, -apart.y), 0.0);
	vec4 d = textureLod(shoreMemory, middle + vec2(-apart.x, apart.y), 0.0);
	return vec4(0.25 * (a.rgb + b.rgb + c.rgb + d.rgb), max(max(a.a, b.a), max(c.a, d.a)));
}

void main() {
	ivec2 pixel = ivec2(gl_FragCoord.xy);
	if (texelFetch(sceneDepth, pixel, 0).r >= view.Row.Screen.z * 0.99) discard;
	vec3 world = PlaceAt(pixel);
	if (WaterShoreInside(body.Row.Shore, world.xz).x <= 0.0) discard;
	float height = world.y - body.Row.Place.y;
	vec3 toEye = view.Row.Eye.xyz - world;
	float distance_ = length(toEye);
	vec3 eye = toEye / max(distance_, 1e-4);
	vec3 facing = FacingAt(pixel, world, eye);

	// The wall of a rock stands over the edge of the water that wets it, so a steep place
	// asks a little way out from itself.
	float steep = 1.0 - smoothstep(0.45, 0.8, facing.y);
	vec2 out_ = facing.xz / max(length(facing.xz), 1e-3);
	vec4 here = LeftAt(world.xz);
	vec4 beside = here;
	if (steep > 0.0)
		for (int step_ = 1; step_ <= 3; step_++) {
			vec4 found = textureLod(shoreMemory, WaterShorePlace(body.Row.Shore, world.xz + out_ * float(step_) * 0.5), 0.0);
			beside = max(beside, found);
		}
	// Never one straight line: it wanders as the last wave left it.
	float wander = LookNoise(vec3(world.xz * 1.1, height * 0.7)) - 0.5;
	// No two splashes climb a wall equally high.
	float splashed = 0.0;
	if (steep > 0.0)
		splashed = LookNoise(vec3(world.xz * 0.7, 3.0)) + 0.5 * LookNoise(vec3(world.xz * 2.6, 5.0)) - 0.75;
	float reached = beside.a + 0.12 * wander + 0.8 * splashed * steep;
	float wall = (1.0 - smoothstep(-0.05, 0.25, height - reached)) * step(NEVER_WET * 0.5, beside.a);
	float wet = max(here.b * mix(1.0, wall, steep), wall * steep);
	// It dries in patches, and the high ones first.
	float gloss = smoothstep(CLOSES, 1.0, wet + 0.35 * wander * (1.0 - wet)) * (1.0 - steep) * min(body.Row.Drying.y, 1.0);
	wet = smoothstep(0.1, 0.9, wet + 0.6 * wander * smoothstep(0.0, 0.3, wet));

	// The water itself, over the ground that is really there.
	vec4 grain = WaterGrain(distance_, eye, WaterFootprint(distance_, eye));
	WaterShoreSurface over = WaterWavesOver(world.xz, 1.0, grain, 0.0);
	float film = over.Film > 0.0 ? over.Wave.Offset.y - height : -1.0;
	// Well under it the surface has all of this.
	float under = smoothstep(2.0 * SHEET, 5.0 * SHEET, film);
	if (under >= 1.0) discard;
	// What lies on the ground lies at the height of the map there. A ledge over the wash has
	// the same place in the images and none of this. Foam slides off a face that leans, and
	// in tatters, or it would end in a line where the flat faces of a stone meet.
	float clings = 1.0 - smoothstep(0.08, 0.42, 1.0 - facing.y + 0.5 * wander * smoothstep(0.03, 0.15, 1.0 - facing.y));
	float lies = clings *
		(1.0 - smoothstep(0.08, 0.25, height - max(over.Ground, over.Film > 0.0 ? over.Wave.Offset.y : over.Ground)));
	here.rg *= lies;
	float standing = max(clamp(film, 0.0, SHEET), here.g);
	float running = beside.g * steep * wall;
	float shines = smoothstep(0.0004, 0.004, max(standing, running));
	// It runs down a wall in threads, with bare rock between them. They are fine and have soft
	// sides: a wide one mirrors the sky as a whole and stands on the rock like a blade.
	if (steep > 0.0 && running > standing) {
		float runs = LookNoise(vec3(world.xz * 9.0, height * 0.7)) * 0.6 + LookNoise(vec3(world.xz * 23.0, height * 1.1)) * 0.4;
		float seen = 1.0 - smoothstep(0.02, 0.06, WaterAway(distance_) * view.Row.Images.z);
		shines *= mix(1.0, mix(0.12, 0.6 * smoothstep(0.45, 0.8, runs), seen), steep);
	}
	if (max(wet, shines) <= 0.003 && here.r <= 0.003) discard;

	// Water that runs off a rock draws threads down it, and a sheet on the sand wrinkles. The
	// pattern lies in the world and is never turned to the slope: a turn that differs from
	// one place to the next winds it up into rings.
	vec2 drifted = textureLod(shoreDrift, WaterShorePlace(body.Row.Shore, world.xz), 0.0).rg;
	float near = 1.0 - smoothstep(6.0, 40.0, WaterAway(distance_));
	vec3 thread = vec3((world.xz - drifted) * 7.0, height * 1.5 + view.Row.Eye.w * mix(0.6, 3.0, steep));
	const float STEP = 0.3;
	float ripple = LookNoise(thread);
	vec2 wrinkle = vec2(LookNoise(thread + vec3(STEP, 0.0, 0.0)), LookNoise(thread + vec3(0.0, STEP, 0.0))) - ripple;
	vec3 bent = facing;
	bent.xz -= wrinkle * mix(0.16, 0.6, steep) * near * shines;
	bent = normalize(bent);
	// Damp ground shines along its ripples and grains. Water that stands on it is level and
	// hides them.
	float damp = gloss * (1.0 - shines);
	if (damp > 0.0) bent = normalize(mix(bent, ReliefAt(pixel, facing, world, distance_), damp));
	// The wind ripples the sheet like the water it came from. A smooth one would show the sun
	// as a white blot.
	float rippling = body.Row.Look.z * SHEET_RIPPLES * shines * (1.0 - steep), hidden = 0.0;
	if (rippling > 0.0) {
		float rippled = WaterRippleFootprint(distance_, eye);
		bent = WaterMicroNormal(world, bent, vec2(0.0), vec3(0.0), body.Row.Wind.xy, view.Row.Images.y, view.Row.Eye.w,
			rippled, rippling, hidden);
	}

	vec3 toSun = -normalize(view.Row.Sun.xyz);
	vec3 sunlight = WaterSunlight(world, toSun);
	float lit = max(dot(bent, eye), 0.03);
	float mirrors = 0.02 + 0.98 * pow(1.0 - lit, 5.0);
	// Sand a wave has just left mirrors the sky and the sun, and duller and wider as it dries.
	// The face of a rock is too rough for that: wet, it is only darker.
	float sand = SAND_MIRRORS * max(body.Row.Drying.y, 1.0);
	mirrors *= mix(mix(mix(0.22, 0.04, steep) * wet, min(sand, 1.0), gloss), 1.0, shines);
	vec3 ray = reflect(-eye, bent);
	// The sun's disc is `SunGlitter`'s: in a rough mirror the one of the sky's image would be a
	// sharp spot.
	float disc = max(WaterShade(sunlight), 1.0 - shines);
	vec3 light = SkyMirrored(normalize(vec3(ray.x, max(ray.y, 0.004), ray.z)), toSun, disc) * mirrors;
	float rough = mix(mix(SAND_DULL, SAND_FRESH, gloss), 0.16, shines);
	rough = sqrt(sqrt(rough * rough * rough * rough + hidden * hidden));
	light += sunlight * SunGlitter(bent, eye, toSun, lit, rough) * mix(mix(0.25 * wet, sand, gloss), 1.0, shines);

	float heaped;
	float foam = WaterLace(world.xz - drifted, clamp(here.r * body.Row.Absorption.a, 0.0, 1.0),
		WaterFootprint(distance_, eye), heaped) * 0.92;
	vec3 white = body.Row.Foam.rgb * heaped * (view.Row.Ambient.rgb + sunlight * max(dot(facing, toSun), 0.0));

	float stays = mix(1.0, WET_LIGHT, wet) * (1.0 - mirrors);
	light = mix(light, white, foam) * (1.0 - WaterHaze(distance_));
	stays *= 1.0 - foam;
	// The surface takes over where the water is deep enough to be one.
	outColour = vec4(light * (1.0 - under), mix(stays, 1.0, under));
}
