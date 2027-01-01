// What covers smooth ground: the materials and colours of its layers, joined by
// `TerrainWeightsWide`.
//
// Include after `terrain-weights.glsl`, with TERRAIN_COLOURS a uniform binding of
// the fragment stage, TERRAIN_MAPS the first of three of its samplers, and TERRAIN_RIVERS
// a storage buffer. The anchor of the weights and of the maps is the camera's eye.
#include "terrain-rivers.glsl"
#include "terrain-works.glsl"
#include "light-scatter.glsl"
#include "terrain-tiles.glsl"

layout(set = 2, binding = TERRAIN_MAPS) uniform sampler2DArray terrainColourMaps;
layout(set = 2, binding = TERRAIN_MAPS + 1) uniform sampler2DArray terrainReliefMaps;
// r how much the grains sparkle, g how far light bleeds.
layout(set = 2, binding = TERRAIN_MAPS + 2) uniform sampler2DArray terrainScatterMaps;

layout(set = 3, binding = TERRAIN_COLOURS) uniform TerrainColours {
	// rgb the colour, a the roughness.
	vec4 Rows[16];
	// xyz: the eye in repeats of the layer's maps, as `GroundRow` wants it. w: metres
	// one copy covers.
	vec4 Places[16];
	// xyz: the wraps the eye lies further, as `GroundWrapsOf` gives them. w: metres
	// between the crowns of a layer that stands for a wood, zero for none.
	vec4 Wraps[16];
	// x: whether any layer has maps. Without them the arrays hold nothing. y: how wide a
	// pixel of the finished picture is in drawn pixels, below one before an upscaler.
	vec4 Kind;
	// xy: the eye from the world's zero, in metres. z: how far from it the first river is
	// painted on the ground. w: `perMetre` of `RiverSwitch`, zero for no rivers.
	vec4 Rivers;
	// Their first entry and first row, and in z the first word of the roads and pads, zero for none.
	// w: metres from the eye that they are painted to round a body.
	uvec4 RiverRows;
	// The colour deep water scatters back, and in w the share of that a metre adds.
	vec4 RiverColour;
	// What a metre of it lets through.
	vec4 RiverClear;
	// How much of the usual reflection each layer's material leaves out, four to a row.
	vec4 Dullness[4];
	// What each layer's material scatters. x: how far light bleeds. y: how much the grains
	// flash. z: grains across one copy of the maps. w: whether there is a map of the two.
	vec4 Scatter[16];
	// Where in the arrays each layer's maps lie, four to a row.
	uvec4 Slices[4];
	// Round a body, the tiles round the eye (`terrain-tiles.glsl`), the eye on the plane of each in
	// the noise's repeat, and `Places` and `Wraps` there.
	ivec4 Tiles;
	vec4 TileMetres[4];
	vec4 TilePlaces[64];
	vec4 TileWraps[64];
	// Round a body the rivers lie in a window of the ground (`water::RiverWindow`): the ways its X, its
	// up and its Z go along, and in w how far that way the eye is from the middle of the body.
	// `RiverClear.w` is the radius, zero on flat ground.
	vec4 RiverWindow[3];
	// xyz: the eye of the picture from the anchor, zero for the camera. What hangs on how far off
	// the ground is, is measured from it.
	vec4 Eye;
#ifdef TERRAIN_TURF_WITHIN
	// `TerrainTurf` of `terrain-turf.glsl`.
	vec4 TurfRows[16];
	vec4 TurfColours[16];
	vec4 TurfEye;
#endif
} terrainColours;

// From the eye of the picture to a place.
vec3 TerrainFromEye(vec3 place) {
	return place - terrainColours.Eye.xyz;
}

// The tile that is being read, and the eye from the middle of the body in its axes. Without a body
// its index is below zero.
TerrainTile coverTile = TerrainTile(vec3(1.0, 0.0, 0.0), vec3(0.0, 1.0, 0.0), vec3(0.0, 0.0, 1.0), -1);
vec3 coverFrom = vec3(0.0);
// Which of `Tiles` it is, or below zero.
int coverHeld = -1;
#ifdef TERRAIN_ONLY_ROUND
#define COVER_IS_FLAT false
#else
#define COVER_IS_FLAT (coverTile.Index < 0)
#endif

#define GROUND_COLOURS terrainColourMaps
#define GROUND_RELIEFS terrainReliefMaps
#define GROUND_WIDE
#include "engine-ground.glsl"

// Where the eye is in repeats of a layer's maps, on the plane that is being read.
vec3 CoverPlace(uint id) {
	if (COVER_IS_FLAT) return terrainColours.Places[id].xyz;
	if (coverHeld >= 0) return terrainColours.TilePlaces[coverHeld * 16 + int(id)].xyz;
	vec3 at = coverFrom / terrainColours.Places[id].w;
	return at - float(GROUND_WRAP) * floor(at / float(GROUND_WRAP));
}

GroundRow GroundRowOf(uint id) {
	return GroundRow(terrainColours.Rows[id].rgb, terrainColours.Places[id].w, CoverPlace(id));
}

uint GroundSliceOf(uint id) {
	return terrainColours.Slices[id >> 2][id & 3u];
}

vec3 GroundWrapsOf(uint id) {
	if (COVER_IS_FLAT) return terrainColours.Wraps[id].xyz;
	if (coverHeld >= 0) return terrainColours.TileWraps[coverHeld * 16 + int(id)].xyz;
	return mod(floor(coverFrom / (terrainColours.Places[id].w * float(GROUND_WRAP))), 32768.0);
}

// The tiles a place shows. On flat ground there is one, and its axes are the world's.
TerrainTiles CoverTiles(vec3 place) {
	if (TERRAIN_IS_FLAT) return TerrainTiles(coverTile, coverTile, 0.0);
	return TilesAt(TerrainUp(place));
}

// From here on the maps and the patterns are read on the plane of a tile.
void CoverOn(TerrainTile tile, vec3 place) {
	coverTile = tile;
	if (COVER_IS_FLAT) return;
	int body = TerrainBodyAt(place);
	coverFrom = TileTo(tile, body == 0 ? TERRAIN_ROUND.xyz * TERRAIN_ROUND.w : -TERRAIN_BODY(body).xyz);
	coverHeld = -1;
	for (int near = 0; near < 4 && body == 0; ++near)
		if (terrainColours.Tiles[near] == tile.Index) coverHeld = near;
}
vec3 CoverTo(vec3 way) {
	return COVER_IS_FLAT ? way : TileTo(coverTile, way);
}
vec3 CoverBack(vec3 way) {
	return COVER_IS_FLAT ? way : TileFrom(coverTile, way);
}
// Metres on that plane, which repeat as the noise does.
vec2 CoverMetres(vec3 place) {
	if (COVER_IS_FLAT) return place.xz + TERRAIN_ANCHOR.xz;
	if (coverHeld >= 0) return CoverTo(place).xz + terrainColours.TileMetres[coverHeld].xz;
	vec2 at = coverFrom.xz + CoverTo(place).xz;
	return at - 65536.0 * floor(at / 65536.0);
}

// What starts on slopes this steep is rock and rubble.
bool GroundAlikeOf(uint id) {
	return terrainRules.Rows[id].Slope.x > 20.0;
}

struct TerrainSurface {
	vec3 Colour;
	float Roughness;
	vec3 Normal;
	// How much of the sky it sees.
	float Openness;
	// How much of the usual reflection it leaves out, zero for all but dull materials.
	float Dullness;
	SurfaceScatter Scatter;
};

float TerrainDullness(uint id) {
	return terrainColours.Dullness[id >> 2][id & 3u];
}

// The bleed and the sparkle of a layer where its map lies as its other maps do. One read is enough:
// where two patches or two sizes of copies meet, the one that shows more counts.
vec2 TerrainScatterShare(uint id, bool turns, vec2 place, vec2 wraps, vec2 placeX, vec2 placeY) {
	float across = max(sqrt(max(dot(placeX, placeX), dot(placeY, placeY))), 1e-6);
	float size = clamp(round(log2(across * GROUND_PIXELS) / log2(GROUND_WIDER)), 0.0, GROUND_SIZES);
	float scale = pow(GROUND_WIDER, -size);
	place = place * scale + mod(wraps * float(GROUND_WRAP) * scale, float(GROUND_WRAP));
	bool even = across * scale > 1.0;
	float kind = even ? 0.0 : round(GroundNoise(place) * 8.0);
	mat2 turned = GroundTurned(kind, turns && !even);
	return textureGrad(
		terrainScatterMaps, vec3(turned * place + GroundStart(kind), float(GroundSliceOf(id))), turned * (placeX * scale),
		turned * (placeY * scale)
	).gr;
}

// What the ground scatters: the layers' amounts by their shares, and the grains of the one that
// covers most. They lie on the plane the ground faces most, in repeats of that layer's maps.
SurfaceScatter TerrainScatter(vec3 place, vec3 placeX, vec3 placeY, vec3 normal, uvec4 ids, vec4 weights) {
	place = CoverTo(place);
	placeX = CoverTo(placeX);
	placeY = CoverTo(placeY);
	normal = CoverTo(normal);
	vec2 amount = vec2(0.0);
	int most = 0;
	vec3 facing = abs(normal);
	bool top = facing.y >= max(facing.x, facing.z), side = facing.x >= facing.z;
	for (int rank = 0; rank < 4; ++rank) {
		vec4 scatter = terrainColours.Scatter[ids[rank]];
		if (scatter.w > 0.5 && weights[rank] > 0.02) {
			vec4 row = terrainColours.Places[ids[rank]];
			vec3 at = CoverPlace(ids[rank]) + place / row.w, wraps = GroundWrapsOf(ids[rank]);
			vec3 atX = placeX / row.w, atY = placeY / row.w;
			scatter.xy *= top ? TerrainScatterShare(ids[rank], true, at.xz, wraps.xz, atX.xz, atY.xz)
				: side ? TerrainScatterShare(ids[rank], false, at.zy, wraps.zy, atX.zy, atY.zy)
				: TerrainScatterShare(ids[rank], false, at.xy, wraps.xy, atX.xy, atY.xy);
		}
		amount += scatter.xy * weights[rank];
		if (weights[rank] > weights[most]) most = rank;
	}
	if (amount.x <= 0.0 && amount.y <= 0.0) return SCATTER_NONE;
	vec4 row = terrainColours.Places[ids[most]];
	float grains = terrainColours.Scatter[ids[most]].z;
	vec3 at = (CoverPlace(ids[most]) + place / row.w) * grains;
	placeX *= grains / row.w;
	placeY *= grains / row.w;
	if (top) return ScatterGrain(at.xz, placeX.xz, placeY.xz, amount.y, amount.x);
	if (side) return ScatterGrain(at.zy, placeX.zy, placeY.zy, amount.y, amount.x);
	return ScatterGrain(at.xy, placeX.xy, placeY.xy, amount.y, amount.x);
}

// How bright a wood is beside an even cover of its colour, for the shade its trees cast on
// each other.
const float TERRAIN_WOOD = 0.86;

// A wood seen from afar: round crowns about `size` metres apart, standing on the ground
// that `place` is on. `way` goes from the eye to it, and `facing` is how squarely that
// meets the ground, above zero. The crown the eye meets first gives the normal, and in w
// the shade: dark low down and in the gaps, `TERRAIN_WOOD` in the middle over many crowns.
// `rough` is how much of the boughs a pixel still shows. The pattern repeats with the noise.
vec4 TerrainCrowns(vec2 place, vec3 way, vec3 normal, float facing, float size, float rough) {
	int count = max(int(round(65536.0 / size)), 3);
	float cell = 65536.0 / float(count);
	// Into one repeat first: the remainder of a negative number is undefined.
	place -= 65536.0 * floor(place / 65536.0);
	// Back towards the eye, to where the way is above the highest crown.
	vec2 back = -way.xz * (2.0 * cell * normal.y / facing), lean = -normal.xz / normal.y;
	float reach = length(back), stride = min(0.25, 1.25 * cell / max(reach, 1e-4));
	float nearest = 1e9;
	vec4 crown = vec4(normal, 0.25);
	// From the top down. Five steps find the same crown as sixty, down to seven degrees.
	for (int step = 0; step < 5; ++step) {
		bool met = nearest < 1e8;
		vec2 aside = back * (1.0 - float(step) * stride);
		ivec2 first = ivec2(floor((place + aside) / cell - 0.5));
		for (int index = 0; index < 4; ++index) {
			ivec2 at = first + ivec2(index & 1, index >> 1), own = (at + count) % count;
			uint n = uint(own.x) * 1597334677u ^ uint(own.y) * 3812015801u;
			n = (n ^ (n >> 15)) * 2246822519u;
			n ^= n >> 13;
			vec4 luck = vec4(uvec4(n, n >> 8, n >> 16, n >> 24) & 255u) / 255.0;
			float radius = cell * (0.5 + 0.25 * luck.z);
			vec2 stem = (vec2(at) + 0.5 + (luck.xy - 0.5) * 0.7) * cell - place;
			vec3 middle = vec3(stem.x, dot(stem, lean) + cell * (0.85 + 0.4 * luck.w), stem.y);
			float along = dot(way, middle), inside = radius * radius - dot(middle, middle) + along * along;
			// Boughs stand out of the round and leave dents in it.
			vec3 off = (along * way - middle) / radius;
			vec3 boughs = sin(off * 7.0 + luck.xyz * 6.28);
			inside -= radius * radius * rough * (0.18 + 0.18 * (boughs.x * boughs.y + boughs.z));
			float hit = along - sqrt(max(inside, 0.0));
			if (inside <= 0.0 || hit >= nearest) continue;
			nearest = hit;
			crown.xyz = (hit * way - middle) / radius;
			boughs = sin(crown.zxy * 11.0 + luck.zxy * 6.28) * sin(crown.xyz * 6.0 + luck.wzx * 6.28);
			crown.w = (0.35 + 0.8 * smoothstep(-0.3, 0.9, crown.y)) * (0.65 + 0.7 * fract(luck.w + luck.x * 7.0)) *
				(1.0 + rough * (0.18 + 0.45 * (boughs.x + boughs.y)));
			crown.xyz = normalize(crown.xyz + rough * 0.55 * boughs);
		}
		// The one after the first that is met may still stand before it.
		if (met) break;
	}
	return crown;
}

// The same on the plane that is being read, for a place, a way and a normal of the world.
vec4 CoverCrowns(vec3 place, vec3 way, vec3 normal, float facing, float size, float rough) {
	vec4 crown = TerrainCrowns(CoverMetres(place), CoverTo(way), CoverTo(normal), facing, size, rough);
	return vec4(CoverBack(crown.xyz), crown.w);
}

// `GroundMaterial` on that plane.
GroundSample CoverMaterial(vec3 place, vec3 placeX, vec3 placeY, vec3 normal, uvec4 ids, vec4 weights) {
	GroundSample ground =
		GroundMaterial(CoverTo(place), CoverTo(placeX), CoverTo(placeY), CoverTo(normal), ids, weights);
	ground.Normal = CoverBack(ground.Normal);
	return ground;
}

// What `TerrainWeightsWide` says of a pixel, and how far the ground goes to the next ones.
struct TerrainCovers {
	uvec4 Ids;
	vec4 Weights;
	uint FarId;
	float FarShare;
	vec3 PlaceX, PlaceY;
};

// @param shore Metres from the edge of the nearest river, as `TerrainWeightsWide` wants it.
// @param placeX, placeY How far the ground goes to the next pixels, for whoever drops some first.
TerrainCovers TerrainCoversAt(vec3 place, vec3 normal, vec4 painted[4], float shore, vec3 placeX, vec3 placeY) {
	TerrainCovers covers;
	covers.PlaceX = placeX * terrainColours.Kind.y;
	covers.PlaceY = placeY * terrainColours.Kind.y;
	float width = max(length(covers.PlaceX), length(covers.PlaceY));
	TerrainWorkCover works = TERRAIN_NO_WORKS;
	if (terrainColours.RiverRows.z != 0u)
		works = TerrainWorksAt(
			place.xz + terrainColours.Rivers.xy, covers.PlaceX.xz, covers.PlaceY.xz, terrainColours.RiverRows.z,
			place.xz + TERRAIN_ANCHOR.xz, shore, width
		);
	TerrainWeightsWide(
		place, normal, painted, works, shore, width, covers.Ids, covers.Weights, covers.FarId, covers.FarShare
	);
	return covers;
}
TerrainCovers TerrainCoversAt(vec3 place, vec3 normal, vec4 painted[4], float shore) {
	return TerrainCoversAt(place, normal, painted, shore, dFdx(place), dFdy(place));
}

// How much of a place the layer with a `From` hides. It has the place whether or not the eye is
// far enough to see it there, so `covers.FarShare` alone says nothing about what is drawn.
float TerrainFarShown(vec3 place, TerrainCovers covers) {
	float start = terrainRules.Rows[covers.FarId].Height.w;
	return covers.FarShare * smoothstep(start * 0.75, start * 1.25, length(TerrainFromEye(place)));
}

TerrainSurface TerrainLaid(vec3 place, vec3 normal, TerrainCovers covers) {
	vec3 placeX = covers.PlaceX, placeY = covers.PlaceY;
	float width = max(length(placeX), length(placeY));
	uvec4 ids = covers.Ids;
	vec4 weights = covers.Weights;
	uint farId = covers.FarId;
	float farShare = covers.FarShare;
	bool mapped = terrainColours.Kind.x > 0.5;
	TerrainTiles tiles = CoverTiles(place);
	CoverOn(tiles.First, place);
	TerrainSurface surface = TerrainSurface(vec3(0.0), 0.0, normal, 1.0, 0.0, SCATTER_NONE);
	if (mapped) {
		GroundSample ground = CoverMaterial(place, placeX, placeY, normal, ids, weights);
		if (tiles.Share > 0.0) {
			CoverOn(tiles.Second, place);
			GroundSample other = CoverMaterial(place, placeX, placeY, normal, ids, weights);
			ground.Albedo = mix(ground.Albedo, other.Albedo, tiles.Share);
			ground.Normal = normalize(mix(ground.Normal, other.Normal, tiles.Share));
			ground.Roughness = mix(ground.Roughness, other.Roughness, tiles.Share);
			ground.Occlusion = mix(ground.Occlusion, other.Occlusion, tiles.Share);
			ground.Shares = mix(ground.Shares, other.Shares, tiles.Share);
			CoverOn(tiles.First, place);
		}
		surface = TerrainSurface(ground.Albedo, ground.Roughness, ground.Normal, ground.Occlusion, 0.0, SCATTER_NONE);
		weights = ground.Shares;
	} else {
		weights /= weights.x + weights.y + weights.z + weights.w;
		for (int rank = 0; rank < 4; ++rank) {
			surface.Colour += terrainColours.Rows[ids[rank]].rgb * weights[rank];
			surface.Roughness += terrainColours.Rows[ids[rank]].a * weights[rank];
		}
	}
	for (int rank = 0; rank < 4; ++rank)
		surface.Dullness += TerrainDullness(ids[rank]) * weights[rank];
	surface.Scatter = TerrainScatter(place, placeX, placeY, normal, ids, weights);
	// Patches some metres, some tens and some hundreds of metres wide, so a slope of
	// one layer is not one flat sheet.
	vec3 wrapped = TerrainPlaceOf(place);
	float patches = TerrainNoise(wrapped, 8.0, width) * 0.35 + TerrainNoise(wrapped, 64.0, width) * 0.65;
	float wide = TerrainNoise(wrapped, 512.0, width);
	surface.Colour *= mix(0.78, 1.2, patches) *
		TerrainDust(place, width, mix(vec3(1.08, 1.0, 0.86), vec3(0.92, 1.0, 1.02), wide));
	if (farShare > 0.0) {
		float share = TerrainFarShown(place, covers);
		vec4 far = terrainColours.Rows[farId];
		// Too far off for a map to show more than its middle.
		if (mapped) {
			far.rgb *= textureLod(terrainColourMaps, vec3(0.5, 0.5, GroundSliceOf(farId)), 100.0).rgb;
			far.a = textureLod(terrainReliefMaps, vec3(0.5, 0.5, GroundSliceOf(farId)), 100.0).b;
		}
		far.rgb *= mix(0.7, 1.25, TerrainNoise(wrapped, 16.0, width) * 0.5 + TerrainNoise(wrapped, 128.0, width) * 0.5);
		vec3 bent = normal;
		float size = terrainColours.Wraps[farId].w;
		if (size > 0.0) {
			// No wood is one green. Stands some hundred metres wide lean to yellow or to blue.
			far.rgb *= mix(vec3(1.22, 1.06, 0.8), vec3(0.78, 0.94, 1.2), TerrainNoise(wrapped + 4096.0, 128.0, width));
			// And some stand taller and darker than others.
			far.rgb *= mix(0.65, 1.35, smoothstep(0.2, 0.8,
				TerrainNoise(wrapped + 9216.0, 64.0, width) * 0.6 + TerrainNoise(wrapped + 5120.0, 32.0, width) * 0.4));
			vec3 way = normalize(TerrainFromEye(place));
			float facing = -dot(way, normal);
			// What a pixel covers of a crown, which stands up however flat the ground lies to
			// the eye. Gone before a crown is as small as two pixels, so none shimmers, and on
			// ground too steep to stand on.
			float covers = sqrt(length(cross(placeX, placeY)) * max(facing, 0.0));
			// Seen flat, a small bend of the ground tears a crown into bands. That shows on
			// crowns many pixels wide, so those want the ground to face the eye more.
			float squarely = facing / mix(2.5, 1.0, smoothstep(0.04, 0.2, covers / size));
			float crowned = (1.0 - smoothstep(0.2, 0.5, covers / size)) * smoothstep(0.05, 0.12, squarely) *
				smoothstep(0.2, 0.4, TerrainLevel(normal, place));
			float shade = TERRAIN_WOOD;
			if (crowned * share > 0.0) {
				float rough = 1.0 - smoothstep(0.06, 0.2, covers / size);
				vec4 crown = CoverCrowns(place, way, normal, facing, size, rough);
				if (tiles.Share > 0.0) {
					CoverOn(tiles.Second, place);
					crown = mix(crown, CoverCrowns(place, way, normal, facing, size, rough), tiles.Share);
					CoverOn(tiles.First, place);
				}
				shade = mix(shade, crown.w, crowned);
				bent = normalize(mix(normal, crown.xyz, crowned));
			}
			far.rgb *= shade;
		}
		surface.Colour = mix(surface.Colour, far.rgb, share);
		surface.Roughness = mix(surface.Roughness, far.a, share);
		surface.Normal = normalize(mix(surface.Normal, bent, share));
		surface.Openness = mix(surface.Openness, 1.0, share);
		surface.Dullness = mix(surface.Dullness, TerrainDullness(farId), share);
		surface.Scatter.Bleed *= 1.0 - share;
		surface.Scatter.Spark *= 1.0 - share;
	}
	return surface;
}

// A surface with the rivers on it that are too far off for water of their own.
TerrainSurface TerrainRivered(vec3 place, vec3 placeX, vec3 placeY, TerrainSurface surface) {
	float ball = terrainColours.RiverClear.w;
	float off = ball > 0.0 ? length(place) : max(max(abs(place.x), abs(place.y)), abs(place.z));
	if (terrainColours.Rivers.w > 0.0 && off > terrainColours.Rivers.z) {
		vec2 riverAt = place.xz + terrainColours.Rivers.xy, riverX = placeX.xz, riverY = placeY.xz;
		vec3 riverOff = place;
		float there = 1.0;
		if (ball > 0.0) {
			mat3 window = mat3(
				terrainColours.RiverWindow[0].xyz, terrainColours.RiverWindow[1].xyz, terrainColours.RiverWindow[2].xyz
			);
			vec3 from = place * window +
				vec3(terrainColours.RiverWindow[0].w, terrainColours.RiverWindow[1].w, terrainColours.RiverWindow[2].w);
			// Metres along the ground from its middle. The series is the arc of a tangent, good past the
			// quarter of a radius that a window reaches.
			float lean = dot(from.xz, from.xz) / (from.y * from.y);
			float arc = 1.0 - lean * (1.0 / 3.0 - lean * (0.2 - lean * (1.0 / 7.0 - lean / 9.0)));
			riverAt = from.xz * (ball / from.y * arc);
			riverX = (placeX * window).xz;
			riverY = (placeY * window).xz;
			riverOff = vec3(off, 0.0, 0.0);
			// Gone before the window ends, however far from its middle the eye is.
			there = from.y > 0.0 ? 1.0 - smoothstep(0.75, 1.0, off / float(terrainColours.RiverRows.w)) : 0.0;
		}
		vec4 river = TerrainRiverAt(
			riverAt, riverX, riverY, terrainColours.RiverRows.xy, riverOff, terrainColours.Rivers.w,
			ball > 0.0 ? 2.0 * RIVER_BESIDE : RIVER_SQUARE
		);
		float share = river.x * there;
		if (share > 0.0) {
			// Light goes down to the bed and up again.
			vec3 clear = terrainColours.RiverClear.rgb, sent = terrainColours.RiverColour.rgb;
			float left = 1.0 - terrainColours.RiverColour.w;
			if (river.w > 0.0) {
				clear *= exp(-SILT_TAKES * river.w);
				sent = SiltColour(sent, river.w);
				left = exp(-SiltDensity(-log(max(left, 1e-4)), river.w));
			}
			vec3 water = surface.Colour * pow(clear, vec3(river.y * 2.0)) + sent * (1.0 - pow(left, river.y * 2.0));
			surface.Colour = mix(surface.Colour, mix(water, vec3(0.8), river.z * 0.4), share);
			// Ripples too small to see spread what the sky throws back.
			surface.Roughness = mix(surface.Roughness, mix(0.16, 0.7, river.z), share);
			surface.Normal = normalize(mix(surface.Normal, TerrainUp(place), share));
			surface.Openness = mix(surface.Openness, 1.0, share);
			// Water shines on grass as it does on stones.
			surface.Dullness *= 1.0 - share;
			surface.Scatter.Bleed *= 1.0 - share;
			surface.Scatter.Spark *= 1.0 - share;
		}
	}
	return surface;
}

TerrainSurface TerrainCovered(vec3 place, vec3 normal, TerrainCovers covers) {
	return TerrainRivered(place, covers.PlaceX, covers.PlaceY, TerrainLaid(place, normal, covers));
}

TerrainSurface TerrainAt(vec3 place, vec3 normal, vec4 painted[4], float shore) {
	return TerrainCovered(place, normal, TerrainCoversAt(place, normal, painted, shore));
}

#if defined(TERRAIN_WOODS) || defined(TERRAIN_WOODS_WITHIN)
#include "terrain-woods.glsl"
#endif
