// Light that goes into a surface and comes out elsewhere, for every rasterised picture: the
// flash of single grains, and light that bleeds past the edge of shade and through thin parts.
// `docs/engine/LIGHT_SCATTERING.md` is the guide.
//
// A surface pass finds which grain a pixel shows and which way that grain points. The lighting
// then asks for each light whether the grain mirrors it to the eye, so that a flash obeys the
// light's own shadow. Nothing here runs for a surface that scatters nothing.

#ifndef LIGHT_SCATTER_GLSL
#define LIGHT_SCATTER_GLSL

struct SurfaceScatter {
	// How far light bleeds, 0 to 1.
	float Bleed;
	// How brightly the grain at this pixel flashes, 0 to 1. Zero between the grains.
	float Spark;
	// Which of the `SCATTER_FACETS` ways the grain points.
	uint Facet;
};

const SurfaceScatter SCATTER_NONE = SurfaceScatter(0.0, 0.0, 0u);

bool Scatters(SurfaceScatter scatter) {
	return scatter.Bleed > 0.0 || scatter.Spark > 0.0;
}

// --- Between the passes -------------------------------------------------------

const uint SCATTER_FACETS = 1024u;
const uint SCATTER_SPARKS = 3u;
// How finely the bleed is kept beside a grain, and where there is none.
const uint SCATTER_BLEEDS = 9u;
const uint SCATTER_FINE_BLEEDS = 2048u;
// The smallest half that keeps all its bits on every card.
const uint SCATTER_FIRST = 0x0400u;

// The scatter of a pixel as one half float, for the alpha of the emissive plane. Zero is none.
// `noise`, 0 to 1, spreads the steps of a bleed that is kept coarsely.
float PackScatter(SurfaceScatter scatter, float noise) {
	float bleed = clamp(scatter.Bleed, 0.0, 1.0);
	uint spark = uint(clamp(scatter.Spark, 0.0, 1.0) * float(SCATTER_SPARKS) + 0.5);
	uint code = uint(bleed * float(SCATTER_FINE_BLEEDS - 1u) + 0.5);
	if (spark > 0u) {
		uint coarse = min(uint(bleed * float(SCATTER_BLEEDS - 1u) + noise), SCATTER_BLEEDS - 1u);
		code = SCATTER_FINE_BLEEDS + ((spark - 1u) * SCATTER_BLEEDS + coarse) * SCATTER_FACETS + scatter.Facet;
	}
	return code == 0u ? 0.0 : unpackHalf2x16(SCATTER_FIRST + code).x;
}

// Interleaved gradient noise: neighbours differ, and it is free of any texture.
float ScatterNoise(vec2 pixel) {
	return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

SurfaceScatter UnpackScatter(float kept) {
	if (kept <= 0.0) return SCATTER_NONE;
	uint code = (packHalf2x16(vec2(kept, 0.0)) & 0xFFFFu) - SCATTER_FIRST;
	if (code < SCATTER_FINE_BLEEDS)
		return SurfaceScatter(float(code) / float(SCATTER_FINE_BLEEDS - 1u), 0.0, 0u);
	code -= SCATTER_FINE_BLEEDS;
	uint kind = code / SCATTER_FACETS;
	return SurfaceScatter(
		float(kind % SCATTER_BLEEDS) / float(SCATTER_BLEEDS - 1u),
		float(kind / SCATTER_BLEEDS + 1u) / float(SCATTER_SPARKS), code % SCATTER_FACETS
	);
}

// --- Grains -------------------------------------------------------------------

uint ScatterHash(ivec2 cell, uint level) {
	uint n = uint(cell.x) * 1597334677u ^ uint(cell.y) * 3812015801u ^ level * 2654435769u;
	n = (n ^ (n >> 15)) * 2246822519u;
	n = (n ^ (n >> 13)) * 3266489917u;
	return n ^ (n >> 16);
}

// The grain a pixel shows of a surface strewn with them, one to a unit square of `at`.
//
// A cell holds one grain and covers about four pixels at least: with distance the cells grow by
// twos, and each then stands for the one of many grains that shows. A grain that is smaller than
// a pixel is drawn as one pixel, whatever the slant, so nothing flickers that does not turn.
//
// @param atX, atY `at`'s change over one pixel to the right and down.
// @param sparkle  How many of the grains flash and how strongly, 0 to 1.
SurfaceScatter ScatterGrain(vec2 at, vec2 atX, vec2 atY, float sparkle, float bleed) {
	SurfaceScatter scatter = SurfaceScatter(bleed, 0.0, 0u);
	if (sparkle <= 0.0) return scatter;
	float turned = atX.x * atY.y - atX.y * atY.x, area = max(abs(turned), 1e-12);
	float level = max(ceil(0.5 * log2(area * 4.0)), 0.0), side = exp2(level);
	at /= side;
	atX /= side;
	atY /= side;
	area /= side * side;
	ivec2 cell = ivec2(floor(at));
	uint luck = ScatterHash(cell, uint(level));
	if (float(luck & 255u) > 255.0 * mix(0.3, 1.0, sparkle)) return scatter;
	vec2 middle = 0.25 + 0.5 * vec2((luck >> 8) & 255u, (luck >> 16) & 255u) / 255.0;
	vec2 off = at - vec2(cell) - middle;
	// The same way counted in pixels.
	vec2 pixels = vec2(atY.y * off.x - atY.x * off.y, atX.x * off.y - atX.y * off.x) / area;
	// Round in the picture too: on slanting ground a round grain would show as a dash.
	if (length(pixels) > max(0.28 / max(length(atX), length(atY)), 0.75)) return scatter;
	luck = ScatterHash(cell.yx, luck);
	// Many grains in a pixel even out: far off the flashes are fainter, never gone.
	float faint = 1.0 / (1.0 + 0.15 * level);
	scatter.Spark = clamp(sparkle * faint * mix(0.4, 1.2, float(luck & 1023u) / 1023.0), 1.0 / 3.0, 1.0);
	scatter.Facet = (luck >> 10) & (SCATTER_FACETS - 1u);
	return scatter;
}

// Which way a grain points on a surface of this normal.
vec3 ScatterFacet(vec3 normal, uint facet) {
	// Evenly over the ball, along a spiral.
	float height = 2.0 * (float(facet) + 0.5) / float(SCATTER_FACETS) - 1.0, turn = float(facet) * 2.39996323;
	float across = sqrt(1.0 - height * height);
	return normalize(normal + 0.95 * vec3(across * cos(turn), height, across * sin(turn)));
}

// --- Light --------------------------------------------------------------------

// How often as bright as a white matte surface a grain is that mirrors a light straight to the eye.
const float SCATTER_FLASH = 14.0;

// What the grain of a pixel sends to the eye of one light, times that light's colour.
float ScatterFlash(SurfaceScatter scatter, vec3 normal, vec3 view, vec3 toLight) {
	if (scatter.Spark <= 0.0) return 0.0;
	float facing = dot(normal, toLight);
	if (facing <= 0.0) return 0.0;
	float lined = dot(ScatterFacet(normal, scatter.Facet), normalize(view + toLight));
	// From two to six degrees off.
	return SCATTER_FLASH * scatter.Spark * smoothstep(0.9945, 0.9994, lined) * min(facing * 6.0, 1.0);
}

// How far past the edge of shade each colour bleeds, as the cosine it still reaches. What a
// surface reflects most goes furthest under it, which reddens the edge on sand and on skin.
vec3 ScatterReach(float bleed, vec3 albedo) {
	return bleed * 0.75 * mix(vec3(0.6), vec3(1.0), albedo / max(max(albedo.r, max(albedo.g, albedo.b)), 1e-3));
}

// What bleeding adds to a matte surface's cosine toward the light. `facing` has its sign.
vec3 ScatterBleed(vec3 reach, float facing) {
	// The power lets it run out softly where a straight line would end in an edge.
	vec3 wrapped = pow(max((vec3(facing) + reach) / (vec3(1.0) + reach), vec3(0.0)), vec3(1.0) + reach);
	return max(wrapped - max(facing, 0.0), vec3(0.0));
}

// How much of a light comes through `metres` of the surface's own body.
float ScatterThrough(float bleed, float metres) {
	return exp(-metres / max(0.5 * bleed, 1e-3));
}

// Where to ask a lamp's shadow map for a place past the edge of shade: as far toward the lamp as
// its light would have to come through the body.
vec3 ScatterLeaves(float bleed, vec3 world, vec3 normal, vec3 toLight) {
	return world + toLight * (0.3 * bleed * clamp(0.5 - 4.0 * dot(normal, toLight), 0.0, 1.0));
}

// The glow of a thin part seen against the light, as a share of its colour.
float ScatterGlow(float bleed, vec3 view, vec3 toLight) {
	float against = max(dot(-view, toLight), 0.0);
	against *= against;
	return 0.9 * bleed * against * against * against;
}

// What a lamp adds by scattering, for each light of white that arrives.
vec3 LampScatter(SurfaceScatter scatter, vec3 normal, vec3 view, vec3 toLight, vec3 matte) {
	return matte * ScatterBleed(ScatterReach(scatter.Bleed, matte), dot(normal, toLight)) +
		ScatterFlash(scatter, normal, view, toLight);
}

// What the sun adds by scattering, for each light of white. On the lit side its shade decides,
// `shadow`, and past the edge how much comes `through` the body.
vec3 SunScatterSeen(
	SurfaceScatter scatter, vec3 normal, vec3 view, vec3 toLight, vec3 matte, float shadow, float through
) {
	float facing = dot(normal, toLight);
	vec3 bled = ScatterBleed(ScatterReach(scatter.Bleed, matte), facing) * (facing > 0.0 ? max(shadow, through) : through);
	return matte * (bled + ScatterGlow(scatter.Bleed, view, toLight) * through) +
		ScatterFlash(scatter, normal, view, toLight) * shadow;
}

#endif
