// What is cut out of the four corners of a leaf where it is drawn: which pixels are covered, and
// where on its own leaf each of those is. `scene/foliage/FoliageSpray.hpp` has the same numbers
// for the host.
//
// A spray is a twig with nine small leaves, so a crown gets the leaves an eye expects from a
// tenth of the triangles. The leaves stand at both sides of the twig by turns, rise toward its tip, and grow shorter
// there. That is the shape of the four corners they are cut from, so few pixels are lost.
// Where the leaves get too small for the pixels the spray turns into one leaf that covers as
// much, so a crown neither thins nor flickers far off.

// `FOLIAGE_SPRAY_FILL` of the host.
const float FOLIAGE_SPRAY_FILL = 0.65;
// Leaves on one side of the twig.
const float FOLIAGE_SPRAY_LEAVES = 4.0;
// How far up a leaf has gone where it is as far out as the corners.
const float FOLIAGE_SPRAY_RISE = 0.3;
// Where along the spray it is widest, as `PlantBuilder::Leaf` puts its corners.
const float FOLIAGE_SPRAY_WIDEST = 0.42;
// How much further the leaves of a small spray reach than its corners would let them, so that it
// fills the place of a leaf. And how narrow the leaf is that stands for one, to cover as much as
// `FOLIAGE_FINE_SPRAY_FILL` of the host says.
const float FOLIAGE_FINE_SPRAY_FULL = 2.2;
const float FOLIAGE_FINE_SPRAY_NARROW = 0.6;

struct FoliageLeaflet {
	bool Covered;
	// Across and along the small leaf, and its middle on the twig.
	vec2 Uv;
	// Two draws from 0 to 1 that are the leaf's own.
	vec2 Own;
	// How far the leaves are still told apart, 0 to 1.
	float Apart;
	bool Twig;
};

// Two draws from 0 to 1 for one small leaf. Whole numbers alone, so every device draws the same.
vec2 FoliageLeafDraws(float leaf, float side, float spray) {
	uint n = uint(int(leaf) + 8) * 1597334677u ^ uint(side) * 3812015801u ^ floatBitsToUint(spray) * 2654435769u;
	n = (n ^ (n >> 15)) * 2246822519u;
	n = (n ^ (n >> 13)) * 3266489917u;
	n ^= n >> 16;
	return vec2(n & 0xFFFFu, n >> 16) / 65535.0;
}

// One broad leaf on its stalk, as a hazel has it: round, with a pointed tip and teeth that lean
// toward it. Teeth too small for the pixels leave an even rim behind.
FoliageLeaflet FoliageBroadLeafAt(vec2 uv, float spray) {
	float aside = abs(uv.x - 0.5) * 2.0, wide = fwidth(uv.y);
	vec2 own = FoliageLeafDraws(0.0, uv.x < 0.5 ? 0.0 : 1.0, spray);
	float low = clamp((0.47 - uv.y) / 0.37, 0.0, 1.0), high = clamp((uv.y - 0.47) / 0.53, 0.0, 1.0);
	float half_ = 0.64 * (uv.y < 0.47 ? sqrt(1.0 - low * low) : (1.0 - pow(high, 1.7)) * (1.0 - 0.3 * high * high * high * high));
	float teeth = 1.0 - smoothstep(0.25, 0.6, wide * 13.0);
	float tooth = fract(uv.y * 13.0 + aside * 1.5 + own.x), small = fract(uv.y * 39.0 + aside * 4.5 + own.y);
	half_ *= 1.0 + teeth * (0.13 * (tooth - 0.5) + 0.045 * (small - 0.5) * (1.0 - smoothstep(0.25, 0.6, wide * 39.0)));
	FoliageLeaflet found;
	found.Twig = uv.y < 0.12 && aside < 0.05;
	found.Covered = aside < half_ || found.Twig;
	found.Uv = vec2(0.5 + (uv.x - 0.5) / max(half_, 0.05), clamp((uv.y - 0.1) / 0.9, 0.0, 1.0));
	found.Own = FoliageLeafDraws(1.0, 0.0, spray);
	found.Apart = 1.0;
	return found;
}

bool IsFoliageBroad(float tissue) {
	return tissue > 1.03 && tissue < 1.1;
}

bool IsFoliageSpray(float tissue) {
	return tissue > 1.1 && tissue < 1.5;
}

// Where a pixel of a spray is among its leaves.
struct FoliagePlace {
	// Across and along the leaf it would be in, the first from -1 to 1 and the second from the twig to
	// the edge of the four corners.
	float Across, Out;
	// Which leaf, and how far up the twig that one begins.
	float Leaf, Side, Foot;
	vec2 Own;
	// How far the leaves are still told apart, 0 to 1.
	float Apart;
	// Across and along the last leaf, which stands on the tip over the others, or `Last` below 0.
	float Aside, Last;
	// How far half of `Across`, and `Out`, go from one pixel to the next.
	vec2 Wide;
};

// `full` is 1 for a spray cut from its four corners, and more for one that fills a leaf's place.
FoliagePlace FoliagePlaceAt(vec2 uv, vec2 wide, float full, float spray) {
	FoliagePlace at;
	at.Side = uv.x < 0.5 ? 0.0 : 1.0;
	float aside = abs(uv.x - 0.5) * 2.0;
	// Leaves to a pixel.
	float pixel = (wide.y + wide.x * 2.0 * FOLIAGE_SPRAY_RISE) * FOLIAGE_SPRAY_LEAVES;
	at.Apart = 1.0 - smoothstep(0.35, 0.9, pixel);
	float up = (uv.y - aside * FOLIAGE_SPRAY_RISE) * FOLIAGE_SPRAY_LEAVES + 0.25 - 0.5 * at.Side;
	at.Leaf = floor(up);
	at.Across = (up - at.Leaf - 0.5) * 2.0;
	at.Own = FoliageLeafDraws(at.Leaf, at.Side, spray);
	at.Foot = (at.Leaf + 0.25 + 0.5 * at.Side) / FOLIAGE_SPRAY_LEAVES;
	// To the edge of the four corners, over it or under it.
	float reach = min((1.0 - at.Foot) / (1.0 - FOLIAGE_SPRAY_WIDEST + FOLIAGE_SPRAY_RISE), at.Foot / (FOLIAGE_SPRAY_WIDEST - FOLIAGE_SPRAY_RISE));
	reach = min(reach * full, 1.0);
	at.Out = aside / max(reach, 1e-3);
	at.Aside = aside;
	at.Last = (uv.y - 0.7) / 0.3;
	at.Wide = vec2(pixel, wide.x * 2.0 / max(reach, 1e-3));
	return at;
}

// The leaves of a spray whose place is known. `narrow` is the share of it that is covered once
// its leaves are too small for the pixels.
FoliageLeaflet FoliageLeavesAt(vec2 uv, FoliagePlace at, bool lobed, float narrow, float spray) {
	float out_ = at.Out / ((0.84 + 0.16 * at.Own.x) * mix(narrow, 1.0, at.Apart));
	// Round at the foot and pointed at the tip.
	float bent = out_ * (1.6 - 0.6 * out_);
	float half_ = 4.0 * bent * (1.0 - bent);
	half_ = sqrt(max(half_, 0.0)) * (0.55 + 0.45 * half_);
	if (lobed) half_ *= 1.03 + 0.24 * cos(out_ * 21.0);
	FoliageLeaflet found;
	found.Covered = out_ < 1.0 && at.Foot > 0.0 && abs(at.Across) < mix(1.0, half_, at.Apart);
	found.Uv = vec2(0.5 + 0.5 * at.Across / max(half_, 0.2), out_);
	found.Own = at.Own;
	found.Apart = at.Apart;
	found.Twig = false;
	float last = at.Aside / 0.3;
	float round_ = 4.0 * at.Last * (1.0 - at.Last);
	if (at.Last > 0.0 && last < sqrt(max(round_, 0.0)) * at.Apart) {
		found.Covered = true;
		found.Uv = vec2(uv.x < 0.5 ? 0.5 - 0.5 * last : 0.5 + 0.5 * last, at.Last);
		found.Own = fract(at.Own.yx + spray * 0.37);
	} else if (uv.y < 0.75 && at.Aside < 0.035 * at.Apart) {
		found.Covered = true;
		found.Twig = true;
		found.Uv = vec2(0.5);
	}
	return found;
}

// `uv` is across and along the spray, `lobed` cuts leaves like an oak's, and `spray` is any
// number that is the spray's own.
//
// It reads how `uv` changes from pixel to pixel, so call it before any `discard`.
FoliageLeaflet FoliageSprayAt(vec2 uv, bool lobed, float spray) {
	return FoliageLeavesAt(uv, FoliagePlaceAt(uv, fwidth(uv), 1.0, spray), lobed, FOLIAGE_SPRAY_FILL, spray);
}

// The same with a small spray in the place of each leaf, for four corners as long as an arm: some
// eighty leaves, so that a big spray does not show as one of big leaves.
FoliageLeaflet FoliageFineSprayAt(vec2 uv, float spray) {
	vec2 wide = fwidth(uv);
	FoliagePlace at = FoliagePlaceAt(uv, wide, 1.0, spray);
	float last = at.Aside / 0.3;
	bool tip = at.Last > 0.0 && last < 1.0;
	float side = uv.x < 0.5 ? -0.5 : 0.5;
	vec2 within = tip ? vec2(0.5 + side * last, at.Last) : vec2(0.5 + 0.5 * at.Across, at.Out);
	vec2 changes = tip ? wide / 0.3 : at.Wide;
	float own = spray + (tip ? 91.0 : at.Leaf * 2.0 + at.Side) * 7.31 + 1.0;
	// Where the small sprays get too small for the pixels as well, all of it is one narrow leaf.
	FoliagePlace small = FoliagePlaceAt(within, changes, FOLIAGE_FINE_SPRAY_FULL, own);
	FoliageLeaflet found = FoliageLeavesAt(within, small, false, mix(1.0, FOLIAGE_FINE_SPRAY_NARROW, at.Apart), own);
	found.Covered = found.Covered && (tip || (at.Foot > 0.0 && at.Out < mix(FOLIAGE_FINE_SPRAY_NARROW, 1.0, at.Apart)));
	// Where only its leaves are too small to tell apart, a small spray still has a green of its own.
	vec2 green = tip ? fract(at.Own.yx + spray * 0.37) : at.Own;
	found.Own = mix(green, found.Own, small.Apart);
	found.Uv = mix(vec2(0.675, 0.55), found.Uv, small.Apart);
	found.Apart = at.Apart;
	if (uv.y < 0.75 && at.Aside < 0.02 * at.Apart) {
		found.Covered = true;
		found.Twig = true;
		found.Uv = vec2(0.5);
	}
	return found;
}

// What needles cover of one twig, `along` it and `off` to one side. The needles lean toward its tip and are shorter
// there. `count` is how many a spray's length has room for, and `apart` how far twigs, in x, and needles, in y, are
// still wider than a pixel: without needles a twig is a spike that covers as much, `wide` at its foot to each side, and
// without twigs all of it is a narrow leaf. A strip with a blunt end would make the spray the leaf of a fern.
const float FOLIAGE_NEEDLE_REACH = 0.047;
const float FOLIAGE_NEEDLE_NARROW = 0.62;
bool FoliageTwigCovers(float along, float off, float far, vec2 apart, float wide, float count, float twig, float spray) {
	float reach = FOLIAGE_NEEDLE_REACH * sqrt(clamp((far + FOLIAGE_NEEDLE_REACH * 0.6 - along) / (FOLIAGE_NEEDLE_REACH * 2.2), 0.0, 1.0));
	if (apart.y <= 0.5) return along > 0.0 && along < far * mix(FOLIAGE_NEEDLE_NARROW, 1.0, apart.x) && off < wide * mix(1.0, 1.05 * (1.0 - along / far), apart.x);
	float foot = along - off * 0.8, needle = floor(foot * count);
	float beside = abs(foot * count - needle - 0.5);
	return foot > 0.0 && foot < far && beside < 0.47 * (1.0 - 0.62 * off / FOLIAGE_NEEDLE_REACH) && off < reach * (0.66 + 0.34 * FoliageLeafDraws(needle, twig, spray).x);
}

// The end of a fir's branch: a twig with eight smaller ones at each side, and needles on all of them. It counts in
// lengths of the spray, which is about twice as long as wide.
FoliageLeaflet FoliageNeedlesAt(vec2 uv, float spray) {
	const float WIDTH = 0.55, RISE = 0.62, SINE = 0.85;
	vec2 wide = fwidth(uv);
	float pixel = max(wide.x * WIDTH, wide.y), side = uv.x < 0.5 ? 0.0 : 1.0, out_ = abs(uv.x - 0.5) * WIDTH;
	// Needles get fewer and wider with the distance, or a twig would lose its ragged edge three metres off. Each spray
	// does so at a distance of its own.
	float halved = clamp(ceil(log2(max(pixel * 170.0, 1e-3)) - FoliageLeafDraws(3.0, 0.0, spray).x), 0.0, 2.0);
	float count = 64.0 * exp2(-halved);
	// Twigs do too, once, when their needles are gone.
	float twigs = pixel * 17.0 < 0.7 + 0.6 * FoliageLeafDraws(5.0, 0.0, spray).x ? 8.0 : 4.0, foothold = 0.5 * SINE / twigs;
	vec2 apart = vec2(1.0 - smoothstep(0.55, 1.1, pixel * twigs * (1.0 + RISE)), 1.0 - smoothstep(0.4, 0.9, pixel * count));
	float up = (uv.y - out_ * RISE) * twigs + 0.25 - 0.5 * side, twig = floor(up);
	float foot = (twig + 0.25 + 0.5 * side) / twigs, above = (up - twig - 0.5) / twigs;
	FoliageLeaflet found;
	found.Own = FoliageLeafDraws(twig, side, spray);
	found.Uv = vec2(0.675, 0.55);
	found.Apart = apart.x;
	// Each ends short of the edge of the four corners.
	float rise = RISE * WIDTH * 0.5;
	float room = min(min((1.0 - foot) / (1.0 - FOLIAGE_SPRAY_WIDEST + rise), foot / (FOLIAGE_SPRAY_WIDEST - rise)), 1.0);
	float far = max(room, 0.0) * WIDTH * 0.5 / SINE * (0.7 + 0.3 * found.Own.x);
	float along = out_ / SINE + above * RISE * SINE, off = abs(above) * SINE;
	bool grows = foot > 0.02 && foot < 0.94;
	found.Covered = grows && FoliageTwigCovers(along, off, far, apart, foothold, count, twig * 2.0 + side + 3.0, spray);
	if (FoliageTwigCovers(uv.y, out_, 0.9, apart, foothold, count, side + 1.0, spray) && (apart.y > 0.5 || out_ < foothold * apart.x)) found.Covered = true;
	found.Twig = apart.x > 0.5 && ((out_ < 0.0045 && uv.y < 0.86) || (grows && off < 0.003 && along < far * 0.8));
	found.Covered = found.Covered || found.Twig;
	return found;
}

// How thick the leaves of a bough stand at a place on it, 0 to 1: tufts with gaps between them, some three
// across and six along. A bough of even leaves is a kite, and from over a wood each of those looks like
// one leaf as long as a man.
float FoliageTufts(vec2 uv, float spray) {
	vec2 at = clamp(uv, 0.0, 1.0) * vec2(3.4, 5.6), cell = floor(at), part = at - cell;
	part = part * part * (3.0 - 2.0 * part);
	vec2 low = FoliageLeafDraws(cell.y, 5.0 + cell.x, spray), high = FoliageLeafDraws(cell.y + 1.0, 5.0 + cell.x, spray);
	vec2 nextLow = FoliageLeafDraws(cell.y, 6.0 + cell.x, spray), nextHigh = FoliageLeafDraws(cell.y + 1.0, 6.0 + cell.x, spray);
	return mix(mix(low.x, nextLow.x, part.x), mix(high.x, nextHigh.x, part.x), part.y);
}

// Four corners as wide as a man is tall: a whole bough of leaves, in no order. The leaves get larger with the
// distance, by steps that go over into each other, so that each stays wide enough to be drawn and a crown keeps its
// ragged outline. Where even the largest are too small for the pixels all of it is one round leaf.
//
// `FOLIAGE_BOUGH_FILL` of the host is how much of the corners it covers.
const float FOLIAGE_BOUGH_LEAVES = 22.0;
FoliageLeaflet FoliageBoughAt(vec2 uv, float spray) {
	vec2 wide = fwidth(uv);
	// Four corners of a kite: 1 on their edges, 0 on the line up its middle.
	float room = uv.y < FOLIAGE_SPRAY_WIDEST ? uv.y / FOLIAGE_SPRAY_WIDEST : (1.0 - uv.y) / (1.0 - FOLIAGE_SPRAY_WIDEST);
	float edge = max(abs(uv.x - 0.5) * 2.0 / max(room, 1e-3), abs(uv.y - 0.47) * 1.55);
	vec2 whose = FoliageLeafDraws(0.0, 0.0, spray);
	// Leaves to a pixel, and how many halvings bring them back to a pixel and a half each.
	float pixel = max(wide.x * 0.62, wide.y) * FOLIAGE_BOUGH_LEAVES;
	float halved = clamp(log2(max(pixel * 1.4, 1e-3)), 0.0, 3.0), whole = floor(halved);
	float draw = fract(whose.x + dot(floor(gl_FragCoord.xy), vec2(0.7548777, 0.5698403)));
	float count = FOLIAGE_BOUGH_LEAVES * exp2(-(whole + (draw < halved - whole ? 1.0 : 0.0)));
	FoliageLeaflet found;
	found.Covered = false;
	found.Twig = false;
	found.Uv = vec2(0.675, 0.55);
	found.Own = whose;
	found.Apart = 1.0 - smoothstep(0.3, 0.8, pixel / 8.0);
	float bare = (1.0 - FoliageTufts(uv, spray)) * 1.1 + edge * edge * 0.25;
	// Two sheets of leaves over each other, the upper one last.
	for (int sheet = 0; sheet < 2; ++sheet) {
		vec2 at = vec2(uv.x * 0.62, uv.y) * count + vec2(0.37, 0.61) * float(sheet);
		vec2 cell = floor(at);
		vec2 own = FoliageLeafDraws(cell.x + 40.0 * cell.y, float(sheet), spray);
		vec2 turn = FoliageLeafDraws(cell.x + 40.0 * cell.y, float(sheet) + 2.0, spray);
		// The outer leaves are fewer, and so are those between the tufts.
		if (own.x * 0.5 + bare > 0.95) continue;
		float angle = (turn.x - 0.5) * 2.6;
		vec2 way = vec2(sin(angle), cos(angle)), off = at - cell - 0.5 - (turn.yx - 0.5) * 0.24;
		vec2 leaf = vec2(dot(off, vec2(way.y, -way.x)), dot(off, way));
		float along = leaf.y / 0.62;
		if (abs(along) >= 1.0) continue;
		float half_ = 0.3 * sqrt(1.0 - along * along) * (1.0 - 0.35 * along);
		if (abs(leaf.x) >= half_) continue;
		found.Covered = true;
		found.Uv = vec2(0.5 + 0.5 * leaf.x / half_, 0.5 + 0.5 * along);
		// The upper sheet has the light, and the lower one lies in its shade.
		found.Own = vec2(sheet == 0 ? 0.45 * own.y : 0.3 + 0.7 * own.y, turn.x);
	}
	// The mean of it, for pixels that see no leaf by itself.
	found.Covered = found.Apart > 0.5 ? found.Covered : bare < 0.68;
	return found;
}

// A spray of the kind `tissue` says.
FoliageLeaflet FoliageSprayOf(vec2 uv, float tissue, float spray) {
	if (tissue > 1.47) return FoliageBoughAt(uv, spray);
	if (tissue < 1.16) return FoliageNeedlesAt(uv, spray);
	return tissue > 1.4 ? FoliageFineSprayAt(uv, spray) : FoliageSprayAt(uv, tissue > 1.3, spray);
}

// Whether a leaf of this tissue is not what its triangles are, and what is cut out of it then.
bool IsFoliageCut(float tissue) {
	return IsFoliageSpray(tissue) || IsFoliageBroad(tissue);
}

FoliageLeaflet FoliageCutAt(vec2 uv, float tissue, float spray) {
	return IsFoliageBroad(tissue) ? FoliageBroadLeafAt(uv, spray) : FoliageSprayOf(uv, tissue, spray);
}
