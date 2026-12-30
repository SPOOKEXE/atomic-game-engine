// What a plant shows close by that its mesh does not carry: the ribs and veins of a leaf,
// bark, and the damp foot of a trunk. Worked out where it is drawn, so it needs no picture,
// covers no more pixels than the mesh does and cannot repeat. Each part fades into its mean
// before it is too fine for the pixels, so a tree keeps its light where a coarser level or
// its impostor takes over.
#include "engine-noise.glsl"

struct FoliageClose {
	vec3 Albedo;
	vec3 Normal;
	float Roughness;
	float Open;
	// Whether the pixel is beside what is cut out of a leaf.
	bool Hole;
};

// How much is left of a feature `size` metres wide in a pixel `pixel` metres wide.
float FoliageShows(float pixel, float size) {
	return 1.0 - smoothstep(0.25, 0.6, pixel / size);
}

// Plates of bark: how far a place is from the crack beside its plate, 0 in the crack, and in y the
// plate's own number. Each stands round a point of its own, one in every cell of a grid.
vec2 FoliagePlates(vec3 at) {
	vec3 cell = floor(at - 0.5);
	float nearest = 9.0, second = 9.0, own = 0.0;
	for (int corner = 0; corner < 8; ++corner) {
		vec3 beside = cell + vec3(corner & 1, corner >> 1 & 1, corner >> 2);
		uvec3 hash = uvec3(ivec3(beside) + 65536) * uvec3(1597334677u, 3812015801u, 2654435769u);
		uint mixed = (hash.x ^ hash.y ^ hash.z) * 2246822519u;
		mixed = (mixed ^ (mixed >> 13)) * 3266489917u;
		vec3 off = vec3(mixed & 1023u, mixed >> 10 & 1023u, mixed >> 20 & 1023u) / 1023.0;
		vec3 to = beside + 0.5 + (off - 0.5) * 0.8 - at;
		float away = dot(to, to);
		if (away < nearest) {
			second = nearest;
			nearest = away;
			own = off.x;
		} else {
			second = min(second, away);
		}
	}
	return vec2(sqrt(second) - sqrt(nearest), own);
}

// The light of a blade that is only a few pixels long.
//
// A blade of grass is dark at its foot and light at its tip. From far off a pixel meets it
// anywhere on that way, so a meadow would be black and green specks that change with every
// step of the eye. As a pixel takes in more of the way, all of the blade gets the light of
// one place on it, `middle` along, which is as much as its pixels had together.
//
// @param along  How far along the blade the pixel is.
// @param middle `FoliageVertex::Middle`. Nought leaves the plant as it is.
//
// It reads how things change from pixel to pixel, so call it before any `discard`.
void FoliageSettle(inout float open, inout float shaded, float along, float middle) {
	vec3 across = dFdx(vec3(along, open, shaded)), down = dFdy(vec3(along, open, shaded));
	float lost = middle > 0.0 ? smoothstep(0.06, 0.2, abs(across.y) + abs(down.y)) : 0.0;
	// Both go evenly with `along` over a triangle, so either way says how fast.
	vec3 change = abs(across.x) > abs(down.x) ? across : down;
	if (lost <= 0.0 || abs(change.x) < 1e-5) return;
	float way = lost * (middle - along) / change.x;
	open = clamp(open + way * change.y, 0.0, 1.0);
	shaded = clamp(shaded + way * change.z, 0.0, 1.0);
}

// `place` is where the pixel is from the plant's root in still air, in metres and the
// world's directions, so the wind does not move it over the bark. `tissue` is what the mesh
// says of itself, see `foliage-paint.glsl`: 1 on a leaf, 0 to 0.9 for how banded bark is,
// -0.5 with the scars of old fronds round the stem, and -1 for what shows none of this.
// `skin` is `FoliageVertex::Skin`: that, how many metres up a trunk is damp and mossy, and the
// spray's own number. `uv` is the place across and along a leaf.
//
// It reads how things change from pixel to pixel, so call it before any `discard`.
FoliageClose FoliageDetail(vec3 albedo, vec3 normal, float roughness, float open, vec3 place, vec3 skin, vec2 uv) {
	FoliageClose close = FoliageClose(albedo, normal, roughness, open, false);
	float tissue = skin.x, foot = skin.y;
	vec3 across = dFdx(place), down = dFdy(place);
	float pixel = max(length(across), length(down));
	float leafPixel = max(abs(dFdx(uv.x)), abs(dFdy(uv.x)));
	// Metres the surface stands out here.
	float height = 0.0;
	if (IsFoliageSpray(tissue)) {
		FoliageLeaflet leaf = FoliageSprayOf(uv, tissue, skin.z);
		close.Hole = !leaf.Covered;
		float aside = abs(leaf.Uv.x - 0.5) * 2.0;
		// Each leaf has its own green and lies its own way. The means are those of the draws.
		// A bough is one sheet where a crown has a heap of leaves, so its own differ more.
		bool bough = tissue > 1.47;
		float tone = mix(bough ? 0.45 : 0.72, bough ? 1.55 : 1.28, leaf.Own.x) * (0.8 + 0.36 * leaf.Uv.y) * (1.0 - 0.14 * (aside - 0.35));
		vec3 green = mix(vec3(0.9, 1.0, 1.12), vec3(1.1, 1.0, 0.88), leaf.Own.y);
		if (leaf.Twig) green = vec3(0.8, 0.5, 0.45);
		close.Albedo *= mix(vec3(1.0), tone * green, leaf.Apart);
		vec3 lies = vec3(leaf.Own, fract(leaf.Own.x * 7.3 + leaf.Own.y * 3.1)) - 0.5;
		// The leaves of a real spray hang down at its sides and at its tip. The four corners are flat, and with
		// one light over all of them they show for the sheet they are.
		vec2 right = dFdx(uv), below = dFdy(uv);
		float turned = right.x * below.y - right.y * below.x;
		vec3 aside_ = (across * below.y - down * right.y) * sign(turned), along = (down * right.x - across * below.x) * sign(turned);
		vec3 bent = aside_ / max(length(aside_), 1e-9) * (uv.x - 0.5) * 2.2 + along / max(length(along), 1e-9) * (uv.y - 0.42) * 1.1;
		close.Normal = normalize(normal + lies * (bough ? 1.3 : 0.9) * leaf.Apart + bent);
	} else if (tissue > 0.95 && tissue < 1.5) {
		// A mesh without a place on its leaves has nowhere to put a rib.
		float shows = leafPixel > 0.0 ? 1.0 - smoothstep(0.04, 0.12, leafPixel) : 0.0;
		bool broad = IsFoliageBroad(tissue);
		if (broad) {
			FoliageLeaflet leaf = FoliageBroadLeafAt(uv, skin.z);
			close.Hole = !leaf.Covered;
			uv = leaf.Uv;
			close.Albedo *= mix(0.84, 1.16, leaf.Own.x);
		}
		if (shows > 0.0) {
			float aside = abs(uv.x - 0.5) * 2.0;
			float rib = 1.0 - smoothstep(0.02, 0.1, aside);
			// Side veins leave the rib and sweep to the tip, thinner as they go. They are fine lines
			// and hardly stand out: broad ones would make a ladder of the leaf.
			float way = abs(fract(uv.y * 7.0 - aside * 1.5) - 0.5) * 2.0;
			float vein = smoothstep(0.8 + 0.12 * aside, 1.0, way) * (1.0 - aside);
			close.Albedo *= 1.0 + shows * (0.35 * (rib - 0.114) + 0.16 * (vein - 0.054) - 0.12 * (aside - 0.32));
			height = -shows * (0.0012 * rib + 0.0004 * vein);
			// A broad leaf stands up between its veins.
			if (broad) height += shows * 0.0022 * (1.0 - way * way) * (1.0 - aside * aside);
		}
	} else if (tissue > -0.75 && tissue <= 0.95) {
		float shows = FoliageShows(pixel, 0.09);
		float fineShows = FoliageShows(pixel, 0.028);
		// Stains and lichen, as wide as a hand and more, on what is old enough to have a damp
		// foot. A thin stem would cross too few of them to keep its light.
		float stain = LookNoise(place * vec3(4.0, 1.7, 4.0) + 11.0);
		float tone = 1.0 + (stain - 0.5) * 0.7 * min(foot / 0.75, 1.0) * FoliageShows(pixel, 0.4);
		if (shows > 0.0) {
			float wander = LookNoise(place * vec3(7.0, 3.0, 7.0));
			// `mean` is that of the pattern, so that bark keeps its colour.
			float plate, mean, fine = 0.5, deep = 1.0;
			if (tissue < -0.25) {
				float ring = abs(fract(place.y * 11.0 + wander * 0.9) - 0.5) * 2.0;
				plate = smoothstep(0.0, 0.45, ring);
				mean = 1.01;
			} else {
				// Plates longer than wide. Cracks open and close along their way, and finer ones
				// split what lies between.
				vec3 grown = vec3(place.x, place.y * 0.14, place.z) * 27.0 + vec3(wander, wander * 0.7, wander) * 1.7;
				vec2 large = FoliagePlates(grown), small = FoliagePlates(grown * vec3(2.6, 2.1, 2.6) + 5.0);
				float crack = smoothstep(0.0, 0.16 + 0.3 * wander, large.x), split = smoothstep(0.0, 0.3, small.x);
				plate = crack * (0.72 + 0.28 * split) * (0.86 + 0.28 * large.y);
				// Pale bark is smooth, as on a beech, and dark bark is deep.
				deep = 1.0 - 0.93 * smoothstep(0.105, 0.145, dot(albedo, vec3(0.2126, 0.7152, 0.0722)));
				mean = 0.771;
			}
			if (fineShows > 0.0) fine = LookNoise(place * vec3(75.0, 18.0, 75.0));
			float cracked = 1.0 + deep * (mix(0.36, 1.2, plate) / mean - 1.0);
			// What smooth bark has in place of cracks: short dark marks across it.
			if (deep < 1.0) {
				float marks = smoothstep(0.62, 0.8, LookNoise(place * vec3(9.0, 55.0, 9.0) + 3.0));
				cracked *= 1.0 - (1.0 - deep) * fineShows * 0.28 * (marks - 0.14);
			}
			tone *= mix(1.0, cracked, shows) * (1.0 + (fine - 0.5) * mix(0.25, 0.55, deep) * fineShows);
			if (tissue > 0.0) {
				float bands = smoothstep(0.6, 0.72, LookNoise(place * vec3(5.0, 26.0, 5.0) + 7.0));
				tone = mix(tone, mix(1.1, 0.16, bands) / 0.9, shows * tissue / 0.9);
			}
			height = shows * (0.012 * deep * plate + 0.003 * (0.1 + 0.9 * deep) * fine * fineShows);
			close.Roughness = mix(roughness, 0.92, shows);
		}
		close.Albedo *= tone;
		if (foot > 0.0) {
			float damp = 1.0 - smoothstep(0.1 * foot, foot, place.y + (stain - 0.5) * foot);
			// An impostor has none, so it is gone before one takes over.
			damp *= FoliageShows(pixel, foot);
			close.Albedo = mix(close.Albedo, close.Albedo * 0.3 + vec3(0.012, 0.024, 0.006), 0.9 * damp);
			close.Open *= 1.0 - 0.4 * damp;
		}
	}
	// The normal of a surface with that height, from what changes over a pixel alone.
	// Mikkelsen, "Bump Mapping Unparametrized Surfaces on the GPU", 2010.
	vec3 toRight = cross(down, normal), toDown = cross(normal, across);
	float area = dot(across, toRight);
	vec3 slope = sign(area) * (dFdx(height) * toRight + dFdy(height) * toDown);
	area = abs(area);
	// Steep steps at an outline would sparkle.
	slope *= min(1.0, 1.1 * area / max(length(slope), 1e-12));
	if (area > 1e-12) close.Normal = normalize(area * normal - slope);
	return close;
}
