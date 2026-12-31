// engine/shell: hair, fur, moss and leaves as a volume cut into slices. A surface with
// `#pragma shells` is drawn once for each of its layers, a little further off the skin
// each time, and every layer asks here whether something stands in it at that height.
//
// The shape is mixed the way clouds are: tufts are the coarse volume and strands the fine
// one that wears it away. Strands close towards the tip of their tuft as they rise, which
// opens dark gaps between tufts, and `Fill` is the part of the height nothing wears away.
// Whatever is finer than a pixel gives way to its own average instead of sparkling.
//
// The script's `Vertex` has to call `GrowShell` first. Patterns are laid over the mesh as
// it was modelled, so they stay on the skin through any pose, and need no UVs.

#include "engine-noise.glsl"

// Where a fragment of a layer is.
struct Shell {
	vec3 P;        // on the skin under it, in the mesh's own space, metres
	vec3 N;        // the skin's normal there
	float S;       // which layer: 0 the skin to 1 the outermost
	float Height;  // how far the outermost one stands off, metres
	float Pixel;   // metres of skin under one pixel
	vec3 Across[4];// how P and the world move from pixel to pixel, for `ShellToWorld`
};

// Call it before anything discards: what a pixel's neighbours hold is asked here.
Shell ReadShell(SurfaceInput i) {
	Shell k;
	k.P = i.Attributes[0].xyz;
	k.N = normalize(i.Attributes[1].xyz);
	k.S = i.Shell;
	k.Height = max(i.Attributes[0].w, 1e-5);
	k.Across = vec3[4](dFdx(k.P), dFdy(k.P), dFdx(i.WorldPosition), dFdy(i.WorldPosition));
	// The skin a pixel covers where it faces the eye. Seen edge on it would cover far more
	// of it one way, and the strands there are what the silhouette is made of.
	// Its short way across, whichever way it lies on the screen.
	float x = dot(k.Across[0], k.Across[0]), y = dot(k.Across[1], k.Across[1]);
	float xy = dot(k.Across[0], k.Across[1]), half_ = 0.5 * (x - y);
	float long_ = 0.5 * (x + y) + sqrt(half_ * half_ + xy * xy);
	k.Pixel = sqrt(max((x * y - xy * xy) / max(long_, 1e-20), long_ * 0.02));
	return k;
}

// A direction along the skin of the modelled mesh, as it lies in the posed world.
vec3 ShellToWorld(Shell k, vec3 along) {
	float xx = dot(k.Across[0], k.Across[0]), yy = dot(k.Across[1], k.Across[1]);
	float xy = dot(k.Across[0], k.Across[1]);
	float area = xx * yy - xy * xy;
	if (area <= xx * yy * 1e-4) return vec3(0.0);
	vec2 to = vec2(dot(along, k.Across[0]), dot(along, k.Across[1]));
	vec3 world = (k.Across[2] * (yy * to.x - xy * to.y) + k.Across[3] * (xx * to.y - xy * to.x)) / area;
	return world * min(length(along) / max(length(world), 1e-6), 1.0);
}

// `ShellSeat` for strands that each lean and wave their own way, at `rise` of the way up.
vec4 ShellSway(vec3 p, vec3 normal, float scatter, float stray, float curl, float turns, float rise) {
	vec3 corner = floor(p - 0.5);
	vec4 seat = vec4(0.0);
	float best = 1e9;
	vec3 chosen = corner;
	for (int index = 0; index < 8; index++) {
		vec3 cell = corner + vec3(index & 1, index >> 1 & 1, index >> 2);
		vec3 own = LookHash3(cell);
		vec3 lean = (own.yzx - 0.5) * 1.6 * stray * rise * rise;
		// From nothing at the root, or the coat would stand beside its own feet.
		vec2 wave = own.z * 6.2832 + vec2(0.0, 1.5708) + rise * turns * 6.2832;
		vec3 round_ = vec3(sin(wave.x), sin(wave.y), sin(wave.x + 2.1)) * 0.45 * curl * min(rise * 3.0, 1.0);
		vec3 to = cell + 0.5 + (own - 0.5) * scatter + lean + round_ - p;
		float off = dot(to, normal);
		vec3 along = to - normal * off;
		float far = dot(along, along) + off * off * 0.4;
		if (far >= best) continue;
		best = far;
		seat.xyz = along;
		chosen = cell;
	}
	seat.w = LookHash(chosen + 71.0);
	return seat;
}

// What grows on the skin. `scene/materials/StrandStyle.hpp` says what each number does and
// what the Strand Editor lets it be; lengths here are metres.
struct ShellCoat {
	// The cut through a strand, and its width in shares of a cell at root, middle and tip.
	float Aspect, Square, Turn, Twist;
	float RootWidth, MiddleWidth, TipWidth, MiddleAt;
	// Strands a metre, and how they stand.
	float Strands, Density, Scatter, Fill;
	float Patches, PatchSize, Uneven, Loose;
	// Where the tips are moved to along the skin, metres, and each strand's own way.
	vec3 Comb;
	float Stray, Curl, CurlTurns;
	// Tufts a metre and how far strands close to the tip of theirs, and the large places
	// that differ in that, in length and in lie.
	float Tufts, Clump;
	float BiomeSize, BiomeClump, BiomeLength, BiomeLean;
	// Strands that reach over the outermost layer. Only fins stand there to show them.
	float Accent, AccentShare;
	float Lying;     // from a half on strands run along the skin; see `ReadLying`
	float Shine;
	float Length;    // the share of the height that grows here, 0 to 1
	// Multipliers of the colour from root to tip.
	vec3 Root, Middle, Tip;
	float ColourAt, Shade, StrandTint, TuftTint;
};

// A coat of even fur, to change the numbers of.
ShellCoat EvenCoat(float strands) {
	ShellCoat coat;
	coat.Aspect = 1.0; coat.Square = 0.0; coat.Turn = 0.0; coat.Twist = 0.0;
	coat.RootWidth = 0.75; coat.MiddleWidth = 0.5; coat.TipWidth = 0.0; coat.MiddleAt = 0.5;
	coat.Strands = strands; coat.Density = 1.0; coat.Scatter = 0.7; coat.Fill = 0.0;
	coat.Patches = 0.0; coat.PatchSize = 1.0; coat.Uneven = 0.45; coat.Loose = 0.0;
	coat.Comb = vec3(0.0);
	coat.Stray = 0.0; coat.Curl = 0.0; coat.CurlTurns = 1.5;
	coat.Tufts = strands * 0.12; coat.Clump = 0.5;
	coat.BiomeSize = 1.0; coat.BiomeClump = 0.0; coat.BiomeLength = 0.0; coat.BiomeLean = 0.0;
	coat.Accent = 0.0; coat.AccentShare = 0.0;
	coat.Lying = 0.0; coat.Shine = 0.3;
	coat.Length = 1.0;
	coat.Root = coat.Middle = coat.Tip = vec3(1.0);
	coat.ColourAt = 0.45; coat.Shade = 0.7; coat.StrandTint = 0.35; coat.TuftTint = 0.25;
	return coat;
}

// Reads the coat of a strand style: `StrandTexels` packs it. `over` is the way the coat is
// combed here, `size` and `height` what its shares are of, all in metres.
ShellCoat ReadCoat(sampler2D from, Shell k, vec3 over, float size) {
	vec4 t[11];
	for (int index = 0; index < 11; index++) t[index] = texelFetch(from, ivec2(index, 0), 0);
	ShellCoat coat;
	coat.Aspect = t[0].x; coat.Square = t[0].y; coat.Turn = t[0].z; coat.Twist = t[0].w;
	coat.RootWidth = t[1].x; coat.MiddleWidth = t[1].y; coat.TipWidth = t[1].z; coat.MiddleAt = t[1].w;
	coat.Strands = t[2].x / size; coat.Density = t[2].y; coat.Scatter = t[2].z; coat.Fill = t[2].w;
	coat.Patches = t[3].x; coat.PatchSize = t[3].y * size; coat.Uneven = t[3].z; coat.Loose = t[3].w;
	float turn = t[4].y;
	coat.Comb = (over * cos(turn) + cross(k.N, over) * sin(turn)) * t[4].x * k.Height;
	coat.Stray = t[4].z; coat.Curl = t[4].w;
	coat.CurlTurns = t[5].x; coat.Tufts = t[5].y / size; coat.Clump = t[5].z; coat.BiomeSize = t[5].w * size;
	coat.BiomeClump = t[6].x; coat.BiomeLength = t[6].y; coat.BiomeLean = t[6].z; coat.ColourAt = t[6].w;
	coat.Root = t[7].rgb; coat.Shade = t[7].a;
	coat.Middle = t[8].rgb; coat.StrandTint = t[8].a;
	coat.Tip = t[9].rgb; coat.TuftTint = t[9].a;
	coat.Accent = t[10].x; coat.AccentShare = t[10].y; coat.Lying = t[10].z; coat.Shine = t[10].w;
	coat.Length = 1.0;
	return coat;
}

// The strand at a fragment.
struct ShellStrand {
	bool Solid;      // whether something stands here; the skin is always solid
	float Along;     // from its root at 0 to its tip at 1
	float Random;    // its own number, and its tuft's
	float TuftRandom;
	float Open;      // how much light reaches here, 0 to 1
	vec3 Away;       // out from its middle and its tuft's, along the skin: tilts the normal
};

// How wide a strand is `along` its way from root to tip: a curve through the three widths
// that never swings past them. `StrandWidth` in StrandStyle.cpp is the same one.
float ShellWidth(ShellCoat coat, float along) {
	float middle = clamp(coat.MiddleAt, 0.05, 0.95);
	float below = (coat.MiddleWidth - coat.RootWidth) / middle;
	float above = (coat.TipWidth - coat.MiddleWidth) / (1.0 - middle);
	float through = below * above > 0.0 ? 2.0 * below * above / (below + above) : 0.0;
	bool low = along < middle;
	float span = low ? middle : 1.0 - middle;
	float t = low ? along / middle : (along - middle) / span, t2 = t * t, t3 = t2 * t;
	return max(
		(low ? coat.RootWidth : coat.MiddleWidth) * (2.0 * t3 - 3.0 * t2 + 1.0) +
			(low ? below : through) * span * (t3 - 2.0 * t2 + t) +
			(low ? coat.MiddleWidth : coat.TipWidth) * (3.0 * t2 - 2.0 * t3) +
			(low ? through : above) * span * (t3 - t2),
		0.0
	);
}

// How far `off` is from the middle of a strand, where 1 is the end of its wide side: the
// distance that makes its cut an ellipse, a rectangle or a star. `StrandEdge` in
// StrandStyle.cpp draws the same one.
float ShellCut(ShellCoat coat, vec3 off, vec3 normal, float random, float along) {
	if (coat.Aspect > 0.995 && coat.Square == 0.0) return length(off);
	vec3 lie = length(coat.Comb) > 1e-6 ? SHELL_TURN * coat.Comb : vec3(0.31, 0.9, 0.3);
	lie = normalize(lie - normal * dot(lie, normal) + 1e-5);
	float turn = (random - 0.5) * 6.2832 * coat.Turn + coat.Twist * along * 6.2832;
	vec3 wide = lie * cos(turn) + cross(normal, lie) * sin(turn);
	float x = abs(dot(off, wide)), y = abs(dot(off, cross(normal, wide))) / max(coat.Aspect, 0.05);
	float square = clamp(coat.Square, -1.0, 1.0);
	float power = square >= 0.0 ? 2.0 + 14.0 * square * square : 2.0 + 1.3 * square;
	// Divided by the larger first, or the powers leave the range of a float.
	float most = max(max(x, y), 1e-6);
	return most * pow(pow(x / most, power) + pow(y / most, power), 1.0 / power);
}

ShellStrand ReadStrand(Shell k, ShellCoat coat) {
	ShellStrand strand;
	float grown = clamp(coat.Length, 0.0, 1.0);
	float s = grown > 1e-3 ? k.S / grown : (k.S > 0.0 ? 2.0 : 0.0);
	float rise = min(s, 1.0) * min(s, 1.0);

	// The large places: each has its own clumps, length and lie, and a soft edge.
	float clumped = clamp(coat.Clump, 0.0, 1.0);
	vec3 comb = coat.Comb;
	if (coat.BiomeClump + coat.BiomeLength + coat.BiomeLean > 0.0) {
		vec3 at = k.P / max(coat.BiomeSize, 1e-3);
		float place = smoothstep(0.3, 0.7, LookNoise(at + 3.7));
		clumped = clamp(clumped + (place * 2.0 - 1.0) * coat.BiomeClump, 0.0, 1.0);
		s /= max(1.0 - coat.BiomeLength * smoothstep(0.25, 0.75, LookNoise(at * 1.3 + 41.0)), 0.02);
		float turn = (LookNoise(at * 0.8 + 19.0) - 0.5) * 6.2832 * coat.BiomeLean;
		comb = comb * cos(turn) + cross(k.N, comb) * sin(turn);
	}
	vec3 place = SHELL_TURN * (k.P - comb * rise), normal = SHELL_TURN * k.N;

	// The coarse volume. `close` is how far strands have moved to the middle by this height,
	// and loose ends come away from it again.
	float tuftSeen = 1.0 - smoothstep(0.35, 1.0, k.Pixel * coat.Tufts);
	float clump = clumped * tuftSeen;
	vec4 tuft = ShellSeat(place * coat.Tufts, normal, 0.7);
	float close = clump * rise * 0.8 * (1.0 - coat.Loose * smoothstep(0.35, 1.0, s));
	vec3 root = place - tuft.xyz / max(coat.Tufts, 1e-3) * close / (1.0 - close);
	float edge = 0.6 + 0.25 * tuft.w;
	float out_ = length(tuft.xyz) / (1.0 - close) / edge;
	float mound = clamp(1.0 - out_ * out_, 0.0, 1.0);

	// The fine one, which wears the coarse one away.
	float strandSeen = 1.0 - smoothstep(0.35, 0.9, k.Pixel * coat.Strands);
	float scatter = clamp(coat.Scatter, 0.0, 1.0);
	vec4 hair = coat.Stray + coat.Curl > 0.0
		? ShellSway(root * coat.Strands, normal, scatter, coat.Stray, coat.Curl, coat.CurlTurns, min(s, 1.0))
		: ShellSeat(root * coat.Strands, normal, scatter);
	float uneven = clamp(coat.Uneven, 0.0, 1.0);
	float tall = (1.0 - uneven * mix(0.5, hair.w, strandSeen)) * mix(1.0, sqrt(mound), clump * (1.0 - coat.Loose * 0.6));
	// Numbers of its own for each question, or bare places would also be the short ones.
	float reaches = fract(hair.w * 61.7), stands = fract(hair.w * 113.3);
	if (reaches < coat.AccentShare) tall = max(tall, 0.7) + coat.Accent * (0.4 + 0.6 * fract(hair.w * 37.1));
	float dense = coat.Density;
	if (coat.Patches > 0.0)
		dense *= 1.0 - coat.Patches * smoothstep(0.45, 0.7, LookNoise(k.P / max(coat.PatchSize, 1e-3) + 77.0));
	// Fewer strands seen as an average are a lower coat.
	tall *= mix(mix(0.35, 1.0, dense), stands < dense ? 1.0 : 0.0, strandSeen);
	float fill = clamp(coat.Fill, 0.0, 1.0);
	tall = max(tall, fill);
	float across = mix(0.5, ShellCut(coat, hair.xyz, normal, hair.w, clamp(s, 0.0, 1.0)) / 0.72, strandSeen);
	strand.Along = clamp(s / max(tall, 1e-3), 0.0, 1.0);
	float wide = ShellWidth(coat, strand.Along);

	strand.Solid = k.S <= 1e-4 || s < fill || (s < tall && across < wide);
	strand.Random = mix(0.5, hair.w, strandSeen);
	strand.TuftRandom = mix(0.5, tuft.w, tuftSeen);
	// Deep in the coat and out between the tufts it is dark.
	strand.Open = clamp(mix(s, s * 0.6 + mound * 0.4, clump), 0.0, 1.0);
	// Light falls between few strands, and skin that nothing stands on is smooth.
	strand.Open = max(strand.Open, 1.0 - clamp(dense, 0.0, 1.0));
	float bare = k.S <= 1e-4 && (stands >= dense || across >= wide) ? 1.0 - min(dense, 1.0) : 0.0;
	strand.Random = mix(strand.Random, 0.5, bare);
	strand.Away = (-hair.xyz * strandSeen * 1.1 * (1.0 - bare) - tuft.xyz * clump * 0.9) * SHELL_TURN;
	return strand;
}

// The strand at a fragment of long hair. Strands run down the picture, from their roots at
// `uv.y` 0 to ragged ends, in three beds over one another: through the gaps of one the next
// shows, darker. `Strands`, `Tufts` and the places' sizes count across the picture here, so
// the coat has to be read with a size of 1. `across` is the way `uv.x` grows, along the skin.
ShellStrand ReadLying(Shell k, ShellCoat coat, vec2 uv, float pixel, vec3 across) {
	const int BEDS = 3;
	ShellStrand strand;
	strand.Solid = false;
	strand.Along = clamp(uv.y, 0.0, 1.0);
	strand.Random = strand.TuftRandom = 0.5;
	strand.Open = 0.0;
	strand.Away = vec3(0.0);
	float grown = max(clamp(coat.Length, 0.0, 1.0), 1e-3), s = k.S / grown;
	float down = clamp(uv.y, 0.0, 1.0);
	float seen = 1.0 - smoothstep(0.4, 1.2, pixel * coat.Strands);
	vec2 wide_ = vec2(uv.x, uv.y * 0.6) / max(coat.BiomeSize, 1e-3);
	float place = LookNoise(vec3(wide_, 5.3)) * 2.0 - 1.0;
	float clump = clamp(coat.Clump + place * coat.BiomeClump, 0.0, 1.0);
	float shorter = coat.BiomeLength * (place * 0.5 + 0.5) * 0.5;
	float swirl = place * coat.BiomeLean * 0.12 * down * down;
	// It leaves the skin flat and thins out to its ends.
	float pile = mix(0.25, 1.0, smoothstep(0.0, 0.3, down)) * (1.0 - 0.45 * down * down);

	for (int bed = 0; bed < BEDS; bed++) {
		// Each bed lies lower than the last and has its own strands.
		float top = 1.0 - float(bed) / float(BEDS), seed = float(bed) * 17.0;
		// The lock a strand is of, and how far down its middle it has moved by here.
		float at = uv.x + swirl + float(bed) * 0.37 / max(coat.Tufts, 1e-3);
		float locks = at * coat.Tufts, lock = floor(locks);
		float lockOwn = LookHash(vec3(lock, seed, 3.0));
		float middle = lock + 0.5 + (lockOwn - 0.5) * 0.3;
		float ends = down * down * (1.0 - coat.Loose * smoothstep(0.6, 1.0, down));
		float close = clump * ends * 0.82;
		float root = middle + (locks - middle) / (1.0 - close);
		// What closed locks leave open between them is no hair.
		if (floor(root) != lock) continue;
		float place_ = root / max(coat.Tufts, 1e-3) * coat.Strands, cell = floor(place_);
		for (int next = -1; next <= 1; next++) {
			vec3 own = LookHash3(vec3(cell + float(next), seed, lock));
			if (own.x * 0.999 > coat.Density) continue;
			float seat = cell + float(next) + 0.5 + (own.y - 0.5) * coat.Scatter;
			seat += (own.z - 0.5) * 2.4 * coat.Stray * down;
			seat += sin(own.x * 6.2832 + down * coat.CurlTurns * 6.2832) * 0.8 * coat.Curl * min(down * 3.0, 1.0);
			// Locks end at their own length, and strands of one a little apart.
			float end = 1.0 - shorter - coat.Uneven * (lockOwn * 0.35 + own.z * 0.25);
			float along = down / max(end, 0.05);
			if (along > 1.0) continue;
			float half_ = max(ShellWidth(coat, along) * 0.62, 1e-3);
			float off = place_ - seat, share = abs(off) / half_;
			// A round strand is highest in its middle; a square one is flat.
			float power = mix(2.0, 8.0, clamp(coat.Square, 0.0, 1.0));
			float high = top - (1.0 - own.x) * 0.25 - pow(min(share, 1.0), power) * 0.3 * coat.Aspect;
			// `lit` is how deep it lies in the pile, `high` where that is in the coat.
			float lit = max(high, 0.0);
			high *= pile;
			bool here = share < 1.0 && s <= high;
			// Finer than a pixel the bed is a mat with its ends worn thin.
			bool mat_ = seen < 0.02 && s <= (top - 0.2) * pile && LookHash(vec3(cell, lock, seed + 9.0)) > along * along;
			if (!here && !mat_) continue;
			if (strand.Solid && strand.Open > lit) continue;
			strand.Solid = true;
			strand.Along = along;
			strand.Random = mix(0.5, own.z, seen);
			strand.TuftRandom = lockOwn;
			strand.Open = lit;
			strand.Away = across * (off / half_ * seen * 0.7 + (locks - middle) * clump * 0.5);
		}
		if (strand.Solid) break;
	}
	// The mat under it all, up to where the shortest lock ends.
	if (!strand.Solid && s <= max(coat.Fill, 1e-4) && down < 1.0 - coat.Uneven * 0.6 - shorter - 0.05)
		strand.Solid = true;
	// Little light gets under the first bed, which is what draws the gaps.
	strand.Open = clamp(strand.Open * strand.Open * 1.25, 0.0, 1.0);
	return strand;
}

// The hair at a fragment of a sleek coat: it lies along the skin in locks that overlap like shingles, each strand seen
// along all its length. Strands that only lean, as `ReadStrand` has them, show the eye their ends and so a coat of dots.
//
// `coat.Comb` is the way hair runs and how long it is. A lock grows from each seat of the tufts, so the locks over a place
// are those whose seats lie up to that far behind it. Each is asked how high its strand is here, and the highest is seen.
// Lengths across a lock are counted from its own middle, which keeps strands whole where the way turns.
ShellStrand ReadSleek(Shell k, ShellCoat coat) {
	const int MOST = 7;
	ShellStrand strand;
	strand.Solid = k.S <= 1e-4;
	strand.Along = 0.0;
	strand.Random = strand.TuftRandom = 0.5;
	strand.Open = 0.0;
	strand.Away = vec3(0.0);
	float grown = clamp(coat.Length, 0.0, 1.0), long_ = length(coat.Comb), tufts = max(coat.Tufts, 1e-3);
	if (grown <= 1e-3 || long_ <= 1e-6) return strand;
	float s = k.S / grown;
	if (s > 1.0 + coat.Accent) return strand;
	vec3 at = k.P / max(coat.BiomeSize, 1e-3);
	float place = LookNoise(at + 3.7) * 2.0 - 1.0;
	float clump = clamp(coat.Clump + place * coat.BiomeClump, 0.0, 1.0);
	long_ *= 1.0 - coat.BiomeLength * smoothstep(0.25, 0.75, LookNoise(at * 1.3 + 41.0));

	// A lock has to be a few times as long as it is wide, or skin shows between the rows of them: short hair has finer ones.
	// In whole steps, for a lock is one only where all its places count in the same cells.
	tufts *= exp2(max(ceil(log2(2.6 / (tufts * long_))), 0.0));

	vec3 here = SHELL_TURN * k.P, normal = SHELL_TURN * k.N, way = SHELL_TURN * normalize(coat.Comb);
	way = normalize(way - normal * dot(way, normal));
	vec3 side = cross(normal, way);
	// Finer than a pixel, strands and then locks give way to their average.
	float strandSeen = 1.0 - smoothstep(0.8, 2.0, k.Pixel * coat.Strands), lockSeen = 1.0 - smoothstep(0.35, 1.0, k.Pixel * tufts);
	float best = -1.0, tilt = 0.0;
	// One look back for each lock along a hair, and a bit, as the seats do not stand in rows.
	int steps = clamp(int(ceil(long_ * tufts * 1.25)), 3, MOST);
	for (int step_ = 0; step_ < steps; step_++) {
		float back = (float(step_) + 0.5) / float(steps) * long_;
		vec4 seat = ShellSeat((here - way * back) * tufts, normal, 0.9);
		vec3 own = LookHash3(vec3(seat.w * 911.0, seat.w * 377.0, 7.0));
		vec3 off = way * back - seat.xyz / tufts;
		float reach = long_ * (0.75 + 0.5 * own.x), down = dot(off, way) / reach;
		if (down < 0.0 || down > 1.0) continue;
		// Each lock bends its own way, and closes to its tip.
		float bent = dot(off, side) - (own.y - 0.5) * coat.Stray * down * down * reach;
		bent -= sin((own.z + down * coat.CurlTurns) * 6.2832) * coat.Curl * 0.25 / tufts * down;
		float close = clump * down * down * (1.0 - coat.Loose * smoothstep(0.6, 1.0, down));
		float across = bent * tufts / (1.0 - 0.75 * close);
		if (abs(across) > 1.0) continue;
		// The strand: its column in the lock, and numbers of its own.
		float columns = across * coat.Strands / tufts + own.z * 17.0, column = floor(columns);
		vec3 hair = LookHash3(vec3(column, seat.w * 733.0, 3.0));
		float end = (1.0 - coat.Uneven * hair.x * 0.75) * (1.0 - 0.45 * clump * across * across), along = down / max(end, 0.05);
		if (mix(0.5, hair.y * 0.999, strandSeen) > coat.Density || along > 1.0) continue;
		float from = columns - column - 0.5 - (hair.z - 0.5) * 0.3 * coat.Scatter;
		float wide = max(ShellWidth(coat, along), 1e-3), out_ = abs(from) * 2.0 / wide * strandSeen;
		if (out_ > 1.0) continue;
		// It leaves the skin at a slope and lies flat further on, over the roots of the locks before it.
		float high = 0.25 + 0.75 * smoothstep(0.0, 0.7, along) - 0.38 * mix(0.5, hair.y, strandSeen) - 0.12 * out_ * out_;
		high *= 1.0 - 0.30 * across * across * lockSeen - 0.18 * own.x * lockSeen;
		if (hair.y < coat.AccentShare) high += coat.Accent * along * along;
		// Past its middle a strand is free of the ones below it, or a lock seen from the side would end like a plank.
		float free = high - mix(1.0, 0.16, smoothstep(0.3, 0.75, along));
		if (high <= best || s > high || (s < free && k.S > 1e-4)) continue;
		best = high;
		strand.Along = along;
		strand.Random = mix(0.5, hair.x, strandSeen);
		strand.TuftRandom = mix(0.5, own.y, lockSeen);
		tilt = from * 0.7 * strandSeen + across * 0.25 * lockSeen;
		// Of the strands that reach this slice any will do: the highest has already shown on the slices above.
		if (k.S > 1e-4) break;
	}
	float fill = clamp(coat.Fill, 0.0, 1.0);
	strand.Solid = strand.Solid || best > 0.0 || s <= fill;
	// The mat under the locks is dark, and so is what lies deep between them.
	strand.Open = clamp(best <= fill ? fill * 0.5 : s, 0.0, 1.0);
	strand.Away = side * tilt * SHELL_TURN;
	return strand;
}

// What a strand multiplies the colour by where it is seen: its gradient, the shade between
// strands and how much it and its tuft differ from others. `seen` is `ShellSeen`.
vec3 StrandColour(ShellCoat coat, ShellStrand strand, float seen) {
	float at = clamp(coat.ColourAt, 0.05, 0.95);
	vec3 worn = mix(coat.Root, coat.Middle, smoothstep(0.0, at, strand.Along));
	worn = mix(worn, coat.Tip, smoothstep(at, 1.0, strand.Along));
	worn *= mix(1.0 - coat.Shade, 1.0, smoothstep(0.0, 0.75, strand.Open));
	worn *= 1.0 + (strand.Random - 0.5) * coat.StrandTint + (strand.TuftRandom - 0.5) * coat.TuftTint;
	return mix(mix(coat.Middle * (1.0 - coat.Shade), coat.Tip, 0.55), worn, seen);
}

// How much of the coat is still seen as a coat: 0 where it is thinner than a pixel and only
// its average matters, 1 a few pixels on.
float ShellSeen(Shell k) {
	return smoothstep(0.6, 4.0, k.Height / max(k.Pixel, 1e-6));
}
