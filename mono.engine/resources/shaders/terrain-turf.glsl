// Grass past the last real plant: the ground drawn a few times more, each time higher and
// with only the tufts that reach there. How high it stands, where and how far apart are
// `TurfHeight`, `TurfFrom` and `TurfSize` of a layer.
//
// Include after `terrain-cover.glsl` with TERRAIN_TURF a uniform binding of the fragment
// stage. A program with too many blocks defines TERRAIN_TURF_WITHIN before both: the block of the
// colours then has these too.
#ifdef TERRAIN_TURF_WITHIN
#define TURF_ROW(index) terrainColours.TurfRows[index]
#define TURF_COLOUR(index) terrainColours.TurfColours[index]
#define TURF_EYE terrainColours.TurfEye
#else
layout(set = 3, binding = TERRAIN_TURF) uniform TerrainTurf {
	// x: metres tall. y: metres from the eye at which it is whole. z: between its tufts.
	vec4 Rows[16];
	// What the blades multiply the ground's colour by.
	vec4 Colours[16];
	// x: how many pixels a metre is one metre from the eye. Of all layers with grass: y the metres
	// of the tallest, z the least of the distances at which one is whole, w the metres between
	// tufts, or zero where they differ.
	vec4 Eye;
} terrainTurf;
#define TURF_ROW(index) terrainTurf.Rows[index]
#define TURF_COLOUR(index) terrainTurf.Colours[index]
#define TURF_EYE terrainTurf.Eye
#endif

// The share of `TurfFrom` at which it begins to stand up. `TerrainDevice` starts there too.
const float TURF_START = 0.6;
// Under this many pixels the slices tell nothing, and none is drawn.
const float TURF_LEAST = 0.7;

struct TurfStand {
	// Metres the tallest tuft of the place stands, zero for no grass.
	float Tall;
	// Metres between tufts.
	float Size;
	// How much of the light and dark between tufts shows, so the far end is even.
	float Contrast;
	vec3 Colour;
	// How much of the ground is grass that has begun to stand up.
	float Grass;
};

TurfStand TurfStandAt(vec3 place, uvec4 ids, vec4 weights, float farShare, float shore) {
	float away = length(TerrainFromEye(place)), all = 0.0, most = 0.0;
	TurfStand stand = TurfStand(0.0, 1.0, 0.0, vec3(1.0), 0.0);
	for (int rank = 0; rank < 4; ++rank) {
		vec4 row = TURF_ROW(ids[rank]);
		all += weights[rank];
		if (row.x <= 0.0) continue;
		float grown = weights[rank] * smoothstep(row.y * TURF_START, row.y, away);
		stand.Tall += row.x * grown;
		// Grass that would only begin where it is no longer a pixel tall is a layer without any.
		if (row.y * TURF_START * TURF_LEAST < row.x * TURF_EYE.x) stand.Grass += grown;
		// One size and no mean of two: a size that changes with the place tears the tufts.
		if (weights[rank] > most) {
			most = weights[rank];
			stand.Size = row.z;
			stand.Colour = TURF_COLOUR(ids[rank]).rgb;
		}
	}
	stand.Tall *= (1.0 - farShare) / max(all, 1e-4) * smoothstep(-0.5, 1.0, shore);
	stand.Grass *= (1.0 - farShare) / max(all, 1e-4);
	float pixels = stand.Tall * TURF_EYE.x / max(away, 1.0);
	stand.Contrast = smoothstep(TURF_LEAST, TURF_LEAST * 4.0, pixels);
	return stand;
}

// Smooth bumps in [0, 1], one metre wide.
float TurfBumps(vec2 at) {
	vec2 whole = floor(at), part = at - whole;
	part = part * part * (3.0 - 2.0 * part);
	ivec2 low = ivec2(whole);
	return mix(
		mix(TerrainHash(low), TerrainHash(low + ivec2(1, 0)), part.x),
		mix(TerrainHash(low + ivec2(0, 1)), TerrainHash(low + ivec2(1, 1)), part.x), part.y
	);
}

// How high a leaf of grass stands at a place, 0 to 1. One stands in each square of a metre, off
// its middle and as tall as it likes, and is a point at its top.
float TurfLeaves(vec2 at) {
	ivec2 square = ivec2(floor(at));
	vec2 foot = vec2(TerrainHash(square + ivec2(37, 11)), TerrainHash(square + ivec2(5, 71))) * 0.6 + 0.2;
	return (0.4 + 0.6 * TerrainHash(square)) * max(1.0 - 1.5 * length(at - floor(at) - foot), 0.0);
}

// How tall the tufts are at a place, as a share of the tallest: leaves `size` metres apart in
// clumps some leaves wide. `width` is how many metres a pixel covers: leaves it cannot show join
// into ones twice as wide, so none flickers.
float TurfTuft(vec2 place, float size, float width) {
	float octave = max(log2(width * 1.6 / size), 0.0), step = floor(octave);
	vec2 at = place / (size * exp2(step));
	float leaves = mix(TurfLeaves(at), TurfLeaves(at * 0.5), octave - step);
	float clumps = mix(TurfBumps(at * 0.2 + 17.0), TurfBumps(at * 0.1 + 17.0), octave - step);
	return 0.2 + 0.8 * clamp(leaves * 0.95 + clumps * 0.6 - 0.1, 0.0, 1.0);
}

// Whether no layer's grass can reach `above` metres here, by its tuft and its distance alone. That
// is next to nothing beside finding out which layers lie here, and true of most of a slice.
bool TurfUnder(float above, vec3 place, vec2 metres, float width) {
	float tall = TURF_EYE.y * smoothstep(TURF_EYE.z * TURF_START, max(TURF_EYE.z, 1e-3), length(TerrainFromEye(place)));
	if (TURF_EYE.w > 0.0) tall *= TurfTuft(metres, TURF_EYE.w, width);
	return above > tall * 1.0001;
}

// What grass too far off for a tuft to show is multiplied by, 1 on average: light and dark in
// tussocks, hollows and swells, and no change of hue. `width` is how many metres a pixel covers.
float TurfGrain(TurfStand stand, vec2 place, float width) {
	// The finest are some pixels wide at any distance, or a far slope would look painted.
	float octave = max(log2(width * 2.5 / 0.25), 0.0), step = floor(octave), size = 0.25 * exp2(step);
	float fine = mix(TurfBumps(place / size), TurfBumps(place / (size * 2.0)), octave - step) - 0.5;
	float grain = fine * 1.15 / (1.0 + 0.3 * octave) + (TerrainNoise(place + 127.0, 1.0, width) - 0.5) * 0.3 +
		(TerrainNoise(place, 4.0, width) - 0.5) * 0.24 + (TerrainNoise(place + 311.0, 16.0, width) - 0.5) * 0.24;
	return 1.0 + grain * stand.Grass;
}

// How much of the ground is grass and no longer the bare layer: all of it where the tufts have
// grown, also so far off that none is drawn, or the colour would change there.
float TurfCover(TurfStand stand) {
	return smoothstep(0.0, 0.15, stand.Tall);
}

// What the colour of the ground between the tufts is multiplied by. It lies in their shade.
vec3 TurfFloor(TurfStand stand) {
	return mix(vec3(1.0), stand.Colour * (1.0 - 0.55 * stand.Contrast), TurfCover(stand));
}

// And that of a tuft, at `share` of the way to the top of the tallest. `random` is its own.
vec3 TurfLight(TurfStand stand, float share, float random) {
	float light = (0.45 + 1.0 * share) * (0.7 + 0.6 * random);
	return mix(vec3(1.0), stand.Colour, TurfCover(stand)) * mix(1.0, light, stand.Contrast);
}

// What the ground under far grass, and in its colour past where a tuft shows, is multiplied by.
vec3 TurfGround(vec3 place, TerrainCovers covers, float shore) {
	TurfStand stand = TurfStandAt(place, covers.Ids, covers.Weights, TerrainFarShown(place, covers), shore);
	float width = sqrt(length(covers.PlaceX) * length(covers.PlaceY));
	TerrainTiles tiles = CoverTiles(place);
	CoverOn(tiles.First, place);
	float grain = TurfGrain(stand, CoverMetres(place), width);
	if (tiles.Share > 0.0) {
		CoverOn(tiles.Second, place);
		grain = mix(grain, TurfGrain(stand, CoverMetres(place), width), tiles.Share);
		CoverOn(tiles.First, place);
	}
	return TurfFloor(stand) * grain;
}
