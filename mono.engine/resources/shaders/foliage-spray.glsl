// A leaf that is drawn as a twig with nine small leaves: which pixels those cover, and where
// on its own leaf each pixel is. A crown gets the leaves an eye expects from a tenth of the
// triangles. `scene/foliage/FoliageSpray.hpp` has the same numbers for the host.
//
// The leaves stand at both sides of the twig by turns, rise toward its tip, and grow shorter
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

struct FoliageLeaflet {
	bool Covered;
	// Across and along the small leaf.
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

bool IsFoliageSpray(float tissue) {
	return tissue > 1.1 && tissue < 1.5;
}

// `uv` is across and along the spray, `lobed` cuts leaves like an oak's, and `spray` is any
// number that is the spray's own.
//
// It reads how `uv` changes from pixel to pixel, so call it before any `discard`.
FoliageLeaflet FoliageSprayAt(vec2 uv, bool lobed, float spray) {
	float side = uv.x < 0.5 ? 0.0 : 1.0;
	float aside = abs(uv.x - 0.5) * 2.0;
	vec2 wide = fwidth(uv);
	// Leaves to a pixel.
	float pixel = (wide.y + wide.x * 2.0 * FOLIAGE_SPRAY_RISE) * FOLIAGE_SPRAY_LEAVES;
	float apart = 1.0 - smoothstep(0.35, 0.9, pixel);
	float up = (uv.y - aside * FOLIAGE_SPRAY_RISE) * FOLIAGE_SPRAY_LEAVES + 0.25 - 0.5 * side;
	float leaf = floor(up), across = (up - leaf - 0.5) * 2.0;
	vec2 own = FoliageLeafDraws(leaf, side, spray);
	float foot = (leaf + 0.25 + 0.5 * side) / FOLIAGE_SPRAY_LEAVES;
	// To the edge of the four corners, over it or under it.
	float reach = min((1.0 - foot) / (1.0 - FOLIAGE_SPRAY_WIDEST + FOLIAGE_SPRAY_RISE), foot / (FOLIAGE_SPRAY_WIDEST - FOLIAGE_SPRAY_RISE));
	reach *= 0.84 + 0.16 * own.x;
	float out_ = aside / max(reach * mix(FOLIAGE_SPRAY_FILL, 1.0, apart), 1e-3);
	// Round at the foot and pointed at the tip.
	float bent = out_ * (1.6 - 0.6 * out_);
	float half_ = 4.0 * bent * (1.0 - bent);
	half_ = sqrt(max(half_, 0.0)) * (0.55 + 0.45 * half_);
	if (lobed) half_ *= 1.03 + 0.24 * cos(out_ * 21.0);
	FoliageLeaflet found;
	found.Covered = out_ < 1.0 && foot > 0.0 && abs(across) < mix(1.0, half_, apart);
	found.Uv = vec2(0.5 + 0.5 * across / max(half_, 0.2), out_);
	found.Own = own;
	found.Apart = apart;
	found.Twig = false;
	// The last leaf stands on the tip, over the others.
	float end = (uv.y - 0.7) / 0.3, last = aside / 0.3;
	float round_ = 4.0 * end * (1.0 - end);
	if (end > 0.0 && last < sqrt(max(round_, 0.0)) * apart) {
		found.Covered = true;
		found.Uv = vec2(uv.x < 0.5 ? 0.5 - 0.5 * last : 0.5 + 0.5 * last, end);
		found.Own = fract(own.yx + spray * 0.37);
	} else if (uv.y < 0.75 && aside < 0.035 * apart) {
		found.Covered = true;
		found.Twig = true;
	}
	return found;
}
