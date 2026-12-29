// Grass past the last real plant: the ground drawn a few times more, each time higher and
// with only the tufts that reach there. How high it stands, where and how far apart are
// `TurfHeight`, `TurfFrom` and `TurfSize` of a layer.
//
// Include after `terrain-weights.glsl` with TERRAIN_TURF a uniform binding of the fragment
// stage.
layout(set = 3, binding = TERRAIN_TURF) uniform TerrainTurf {
	// x: metres tall. y: metres from the eye at which it is whole. z: between its tufts.
	vec4 Rows[16];
	// What the blades multiply the ground's colour by.
	vec4 Colours[16];
	// x: how many pixels a metre is one metre from the eye.
	vec4 Eye;
} terrainTurf;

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
};

TurfStand TurfStandAt(vec3 place, uvec4 ids, vec4 weights, float farShare, float shore) {
	float away = length(place), all = 0.0, most = 0.0;
	TurfStand stand = TurfStand(0.0, 1.0, 0.0, vec3(1.0));
	for (int rank = 0; rank < 4; ++rank) {
		vec4 row = terrainTurf.Rows[ids[rank]];
		all += weights[rank];
		if (row.x <= 0.0) continue;
		stand.Tall += row.x * weights[rank] * smoothstep(row.y * TURF_START, row.y, away);
		// One size and no mean of two: a size that changes with the place tears the tufts.
		if (weights[rank] > most) {
			most = weights[rank];
			stand.Size = row.z;
			stand.Colour = terrainTurf.Colours[ids[rank]].rgb;
		}
	}
	stand.Tall *= (1.0 - farShare) / max(all, 1e-4) * smoothstep(-0.5, 1.0, shore);
	float pixels = stand.Tall * terrainTurf.Eye.x / max(away, 1.0);
	stand.Contrast = smoothstep(TURF_LEAST, TURF_LEAST * 4.0, pixels);
	return stand;
}

// Smooth bumps in [0, 1], `cell` metres wide.
float TurfBumps(vec2 at) {
	vec2 whole = floor(at), part = at - whole;
	part = part * part * (3.0 - 2.0 * part);
	ivec2 low = ivec2(whole);
	return mix(
		mix(TerrainHash(low), TerrainHash(low + ivec2(1, 0)), part.x),
		mix(TerrainHash(low + ivec2(0, 1)), TerrainHash(low + ivec2(1, 1)), part.x), part.y
	);
}

// How tall the tufts are at a place, as a share of the tallest. `width` is how many metres
// a pixel covers: tufts it cannot show join into ones twice as wide, so none flickers.
float TurfTuft(vec2 place, float size, float width) {
	float octave = max(log2(width * 1.6 / size), 0.0), step = floor(octave);
	vec2 at = place / (size * exp2(step));
	float fine = TurfBumps(at) * 0.6 + TurfBumps(at * 2.0 + 17.0) * 0.4;
	float coarse = TurfBumps(at * 0.5) * 0.6 + TurfBumps(at + 17.0) * 0.4;
	float bumps = mix(fine, coarse, octave - step);
	return 0.2 + 0.8 * smoothstep(0.22, 0.72, bumps);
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
