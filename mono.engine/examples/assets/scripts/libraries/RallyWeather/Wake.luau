--!strict
-- The water that the tyres tear to mist, as bodies of air and not as pictures of them: from each tyre a plume of soft clouds along
-- that tyre's own way over the road. It leaves the tyre flat and in torn jets, so that the eye behind the car sees the tyre, its
-- foot and the car's shadow over it, and climbs only further back, where the two at last run into each other. A pixel sees how much
-- mist lies on its way to the thing behind it, reckoned exactly and not in steps, so there is no outline, no grain and no
-- cut where it meets the road or the car. What lies behind loses its contrast first and its sharpness after that.
--
-- All places are told along the water's way: `s` metres downstream of the rear axle, `h` over the road, `t` to the left.

local Vehicle = require(script.Parent.Parent.RallyDrive.Vehicle)

local SOURCE = [[
// The eye's turn and how sharply the water's way bends to the left; the middle of the rear axle on the road, from the eye, and
// how far the mist has fallen back; which way the water goes and how the car stands to it, radians, and how much each front
// tyre throws; the same for the rear ones, how high it climbs, and
// how many metres back it reaches: at a start it has not flown far yet.
#pragma parameter vec4 eye = 0, 0, 0, 0
#pragma parameter vec4 axle = 0, 0, 0, 0
#pragma parameter vec4 course = 0, 0, 0, 0
#pragma parameter vec4 rear = 0, 0, 1, 9

// Half the track, the wheel base, and from the rear axle to the tail, metres.
const float HALF_TRACK = TRACK_HERE, BASE = BASE_HERE, TAIL = TAIL_HERE;
// How thick all of it is, and what it looks like in the light of an overcast day: it has only the sky's light, so it is never
// lighter than the wet road beside it, darker low down where the car and the road shade it, and where it is thick.
const float THICK = 0.88;
const vec3 LIT = vec3(0.250, 0.267, 0.274), SHADED = vec3(0.158, 0.170, 0.176);
// It comes in clumps with gaps between them through which the road shows: two swells, each drawn out along its flight, metres long
// and wide, between which heights of them a gap goes over into a clump, and how much hangs in a gap and in a clump.
const vec2 LARGE = vec2(1.5, 0.46), SMALL = vec2(0.55, 0.18), GAPS = vec2(0.20, 0.80), HANGS = vec2(0.16, 1.80);
// The jets that a tyre throws, before they are torn to mist: metres long, how many lie side by side, how deep the gaps between them
// are, and metres behind the tyre in which they are lost. Shreds of them stay as deep as FRAYED: without any, a clump is a smooth ball.
const float JET = 0.65, JETS = 2.0, TORN = 0.82, FRAYED = 0.70;
const vec2 LOST = vec2(0.9, 2.1);
// Every strand of a plume begins at its own distance behind the axle, between these metres, and is whole so many metres further: at
// the tyre the water is thin and torn, and has no round front. In a slide the tyre is seen from its side, and it begins nearer by so
// much when the car stands right across.
const vec2 BEGINS = vec2(0.30, 1.05);
const float FILLS = 0.65, NEARER = 0.55;
// Near the tyre the water still hangs together, in sheets with torn edges and holes: metres behind the tyre in which it falls apart to
// mist, and how much of it are sheets at the start.
const vec2 SHEETS = vec2(0.7, 2.0);
const float SHEET = 0.75;
// Such a rag is a crowd of drops: its inside and its edge break into grains of so many metres along the flight and across, and how
// deep. A pixel is 6 mm there for the camera behind the car: finer ones would flicker.
const vec2 GRAIN = vec2(0.060, 0.022);
const float ROUGH = 0.45;
// Where the tyre tears it the water is still whole and white: how much denser the middle of a plume is there, and how bright its middle
// and the torn rims of its rags are.
const float CORE = 0.9, WHITE = 0.55, RIM = 0.7;
const vec3 GLEAM = vec3(0.20, 0.21, 0.215);
// Beside the rags single drops fly in strings: metres from one to the next, how many lanes a plume's half width has, how many of the
// lanes hold a string just there, how bright a drop is, how high they are seen, and metres behind the tyre in which they come and go.
const float APART = 0.15, LANES = 6.0, STRUNG = 0.42, FLIES = 0.16;
const vec3 DROP = vec3(0.37, 0.39, 0.40);
const vec4 FLOWN = vec4(0.10, 0.35, 0.9, 2.2);
// Between the tyre and the mist the water is torn sheets and strings, that hide in part what is behind them. They hang on two slopes that
// climb from the tyre's foot: how high each begins and how much it climbs a metre. Metres behind the tyre in which they come, thin out and
// are gone, metres along and across of a sheet, a shred and a string, and how much a whole sheet and a string cover.
const vec2 SLOPES[2] = vec2[](vec2(0.05, 0.07), vec2(0.09, 0.20));
const vec4 TEARS = vec4(0.20, 0.60, 1.3, 2.8);
const vec2 RAG = vec2(0.42, 0.080), SHRED = vec2(0.17, 0.030), STRING = vec2(0.85, 0.026);
const float SHEET_COVER = 0.62, STRING_COVER = 0.45;
// The rims crumble into drops: how deep the grain bites, and how soft an edge is left. Cut clean they look like paper.
const float CRUMBLES = 0.32, SOFTLY = 0.25;
// Radians that a shred must be broad to the eye to be drawn by itself: from where it begins to show to where it is whole.
const vec2 BROAD = vec2(0.0024, 0.0044);
// The light of it where a fold turns from the sky and where it meets it, and how unequal the two tyres throw it from moment to moment.
const vec3 FOLD = vec3(0.190, 0.203, 0.209), CREST = vec3(0.330, 0.348, 0.356);
const vec2 UNEQUAL = vec2(0.45, 1.45);
// How much higher the water stands further back, where it no longer hides the tyre's foot.
const float TOWERS = 1.35;
// No two tyres run through the same water. Each plume swells and thins along its own way, between these and every so many metres, and
// each stands higher or lower and further out or in than the other for a while.
const vec2 WANDERS = vec2(0.45, 1.55);
const float WAVE = 2.6;
const vec2 STANDS = vec2(0.75, 1.30), PARTS = vec2(0.2, 2.2);
// Many soft clouds one behind the other add up to an even haze. So their sum is drawn out by the speed into long torn streaks: metres
// along the flight and across it, how much hangs in a thin one and in a thick one, how high over the road they are told apart, and from
// where to where behind the axle they come in. Rounder or deeper than this they read as separate puffs.
const vec2 STREAK = vec2(2.0, 0.17), HOLDS = vec2(0.58, 1.18), COMES = vec2(0.8, 2.2);
const float AT = 0.28;
// The most that what lies behind is blurred, in pixels.
const float BLURS = 2.6;
// Metres from the eye in which there is none, and in which it comes in.
const vec2 CLEAR = vec2(1.2, 2.8);

// A tyre's plume, cloud by cloud: metres downstream, half length, half height, half width, height of its middle, and how much it dims
// in a metre. The chase camera sees the tyre's foot along a line that is 0.35 m high one metre behind it and rises by as much for
// each metre more: the plume stays under that line.
const int STREAM = 5;
const float DOWN[5] = float[](0.55, 1.00, 1.70, 3.05, 5.60);
const vec3 HALF[5] = vec3[](vec3(0.17, 0.050, 0.12), vec3(0.30, 0.090, 0.17), vec3(0.52, 0.14, 0.26), vec3(1.25, 0.205, 0.45), vec3(1.70, 0.36, 0.78));
const float HIGH[5] = float[](0.06, 0.12, 0.19, 0.27, 0.42);
const float DIMS[5] = float[](4.2, 2.6, 1.10, 0.64, 0.28);
// Of a front tyre's only so many are seen: the rest goes under the car.
const int FRONT_STREAM = 3;
// Metres that a plume goes to its own side for each one back.
const float ASIDE = 0.11;
// In a slide the tread still throws its water along the wheel and not along the way of the car: how much of the wheel's slant the
// plume takes, metres in which the air ends that, and the share of its height that it loses when the car stands right across.
const float LEANS = 1.0, LEANT = 1.3, FLATTER = 0.45;
// Where the two have run into each other, far behind the tail. The last one hangs over the lane when the car is long past.
const int WAKE = 3;
const float WAKE_DOWN[3] = float[](3.40, 5.30, 9.50);
const vec3 WAKE_HALF[3] = vec3[](vec3(1.00, 0.27, 0.90), vec3(1.60, 0.33, 1.25), vec3(3.60, 0.45, 1.50));
const float WAKE_HIGH[3] = float[](0.30, 0.38, 0.50);
const float WAKE_DIMS[3] = float[](0.24, 0.20, 0.06);
// A fast car drags a mass of water behind it. `rear.w` tells the speed: between these it comes, 100 to 118 km/h. How much thicker
// and higher the wake gets by it, and the last two clouds of each plume, whose feet at the tyres stay as they are.
const vec2 FAST = vec2(13.0, 15.2);
const float HEAPS = 0.8, RISES = 0.1, FEEDS = 0.25;
// The two sides of a plume are torn as its front is: between so many of its half widths the mist ends, at each stride elsewhere.
const vec2 SIDES = vec2(-0.1, 2.1);
const float STRIDE = 0.55;

vec3 Turned(vec3 v) {
	float w = sqrt(max(1.0 - dot(eye.xyz, eye.xyz), 0.0));
	vec3 twice = 2.0 * cross(eye.xyz, v);
	return v + w * twice + cross(eye.xyz, twice);
}

// Whole numbers, so that two neighbouring cells agree on the corner they share: a hash of sines is rounded differently from each
// side on a card, and then the mist shows straight cuts.
float Corner(ivec2 c) {
	uint n = uint(c.x) * 1597334677u ^ uint(c.y) * 3812015801u;
	n = (n ^ (n >> 15)) * 2246822519u;
	return float((n ^ (n >> 13)) >> 8) / 16777216.0;
}

float Noise(vec2 p) {
	vec2 low = floor(p), f = p - low;
	ivec2 c = ivec2(low);
	f = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
	return mix(mix(Corner(c), Corner(c + ivec2(1, 0)), f.x), mix(Corner(c + ivec2(0, 1)), Corner(c + ivec2(1, 1)), f.x), f.y);
}

// The eye, the way of the look and how far it goes, along the water's way.
vec3 from, way;
float ends;
// What was met so far: how much it dims, and the same times its light.
float met = 0.0, light = 0.0, bright = 0.0, drops = 0.0;
// How much the torn water covers, and its light times that.
float torn_ = 0.0;
vec3 shown = vec3(0.0);
// The tyre whose plume is met just now: how far downstream it stands, how far to the left, and its own side. None for the wake.
vec3 thrower = vec3(0.0);
// How far the wheels slant to the water's way, to the left, and how high the plumes climb now.
float slant = 0.0, climb = 1.0, fast = 0.0;
// How far this tyre's plume goes aside just now.
float parts = 1.0;

// Metres to the left that a plume lies `down` metres behind its tyre.
float Beside(float down, float own) {
	return own * ASIDE * parts * down + LEANS * slant * LEANT * (1.0 - exp(-max(down, 0.0) / LEANT));
}

// One cloud, thickest in its middle and thinning out for ever: how much of it lies before the thing behind it.
void Meet(vec3 middle, vec3 half_, float dims) {
	dims *= 1.0 - smoothstep(rear.w, rear.w + 1.5, middle.x);
	if (dims <= 0.0) return;
	vec3 o = (from - middle) / half_, d = way / half_;
	float across = dot(d, d), nearest = -dot(o, d) / across;
	float off = dot(o, o) - nearest * nearest * across;
	if (off > 11.0) return;
	float narrow = sqrt(across);
	// The share of the bell between where the mist may begin and the thing behind.
	float share = 0.5 * (tanh(0.85 * (ends - nearest) * narrow) - tanh(0.85 * (CLEAR.x - nearest) * narrow));
	if (share <= 0.0) return;
	// How uneven it is there: the same swell for all clouds round one place, so that they stay one body.
	vec3 at = from + way * clamp(nearest, CLEAR.x, ends);
	vec2 q = vec2(at.x - axle.w + 0.7 * at.y, at.z + 0.45 * at.y);
	float swell = 0.62 * Noise(q / LARGE) + 0.38 * Noise(q / SMALL + 9.1), whole = mix(HANGS.x, HANGS.y, smoothstep(GAPS.x, GAPS.y, swell)), clump = whole;
	float gone = at.x - thrower.x, white = 0.0, gleam = 0.0;
	// Jets fan out from the tyre, so they are told by their share of the plume's width there.
	float aside = (at.z - thrower.y - Beside(gone, thrower.z)) / (0.09 + 0.13 * max(gone, 0.0));
	if (thrower.z != 0.0) {
		vec2 edge = vec2((at.x - 1.2 * axle.w) / STRIDE, 83.0 + 11.0 * thrower.y + (aside > 0.0 ? 5.0 : 0.0));
		float side = mix(SIDES.x, SIDES.y, 0.62 * Noise(edge) + 0.38 * Noise(edge * vec2(2.7, 1.0) + 19.0));
		clump *= 1.0 - smoothstep(side, side + 0.9, abs(aside));
	}
	if (thrower.z != 0.0) {
		vec2 p = vec2((at.x - 1.4 * axle.w) / JET, aside * JETS + 31.0 + 17.0 * thrower.y);
		// Bent, or they would lie side by side like the teeth of a comb; and each frays into finer ones.
		p.y += 0.9 * swell;
		float jet = 0.62 * Noise(p) + 0.38 * Noise(p * vec2(3.1, 2.3) + 5.3);
		float lost = smoothstep(LOST.x, LOST.y, gone);
		clump *= mix(1.0, 2.0 * smoothstep(0.15, 0.90, jet), mix(TORN, FRAYED, lost)) * mix(1.0 / max(whole, 0.05), 1.0, lost);
		float begins = mix(BEGINS.x, BEGINS.y, Noise(vec2(0.55 * axle.w, aside * 2.3 + 57.0 + 23.0 * thrower.y))) - NEARER * abs(slant);
		clump *= smoothstep(begins, begins + FILLS, gone);
		float whole_ = SHEET * (1.0 - smoothstep(SHEETS.x, SHEETS.y, gone));
		if (whole_ > 0.0) {
			// Short white rags, not threads: threads that all start at the tyre read as a comb. They lie askew to the flight.
			vec2 rag = vec2(p.x + 0.35 * p.y, p.y - 0.25 * p.x);
			float torn = 0.58 * Noise(rag * vec2(2.6, 1.3) + 41.0) + 0.42 * Noise(rag * vec2(5.2, 3.4) + 67.0);
			// Bent by the rag's own shape, or the grains would lie in rows.
			vec2 speck = vec2(at.x - 1.4 * axle.w, at.z + 0.8 * at.y) / GRAIN;
			torn += ROUGH * (Noise(vec2(speck.x + 0.45 * speck.y, speck.y - 0.30 * speck.x) + 5.0 * torn) - 0.5);
			float inside = smoothstep(0.40, 0.66, torn), core = whole_ * (1.0 - smoothstep(0.25, 0.95, abs(aside)));
			clump *= mix(1.0, 2.2 * inside, whole_) * (1.0 + CORE * core);
			white = 0.3 * whole_;
			gleam = WHITE * core * inside + RIM * 4.0 * inside * (1.0 - inside) * whole_;
		}
		clump *= mix(WANDERS.x, WANDERS.y, Noise(vec2((at.x - 1.1 * axle.w) / WAVE, 301.0 + 40.0 * thrower.y)));
	}
	float here = dims * exp(-0.5 * off) * 2.5066 / narrow * share * clump;
	here *= smoothstep(CLEAR.x, CLEAR.y, nearest + 0.5 / narrow);
	met += here;
	bright += here * gleam;
	light += here * clamp(0.45 + 0.9 * at.y + 0.5 * (swell - 0.5) + white, 0.0, 1.0);
}

// Drops in strings along the edges of a plume, each drawn out by its own speed and none like the next: round ones in even rows read as pearls.
void Strings(vec3 tyre, float own) {
	if (way.y > -0.02) return;
	float reach = (FLIES - from.y) / way.y;
	if (reach > ends || reach < CLEAR.x) return;
	vec3 at = from + way * reach;
	float gone = at.x - tyre.x;
	if (gone < FLOWN.x || gone > FLOWN.w) return;
	float aside = (at.z - tyre.y - Beside(gone, own)) / (0.09 + 0.13 * gone), off = abs(aside);
	if (off > 2.6) return;
	float across = aside * LANES + 0.8 * Noise(vec2(at.x / 0.5 - axle.w, 401.0 + 9.0 * own)), lane = floor(across);
	ivec2 name = ivec2(int(lane) + 500, tyre.y > 0.0 ? 7001 : 9001);
	float along = (at.x - 1.4 * axle.w) / APART + 7.0 * Corner(name), row = floor(along);
	// Some neighbours of one lane fly together, and the next stretch of it is empty.
	if (Corner(name + ivec2(int(floor(row / 5.0)) * 31, 77)) > STRUNG) return;
	float a = Corner(name + ivec2(int(row) * 53, 211)), b = Corner(name + ivec2(int(row) * 59, 307));
	if (fract(a * 71.0) > 0.68) return;
	vec2 away = vec2(along - row - 0.5 - 0.3 * (a - 0.5), across - lane - 0.5 - 0.7 * (b - 0.5)) / vec2(0.26 + 0.24 * b, 0.07 + 0.13 * a * a);
	float edge = smoothstep(0.45, 0.95, off) * (1.0 - smoothstep(1.5, 2.6, off));
	drops = max(drops, (1.0 - smoothstep(0.35, 1.0, length(away))) * edge * smoothstep(FLOWN.x, FLOWN.y, gone) * (1.0 - smoothstep(FLOWN.z, FLOWN.w, gone)) * (0.25 + 0.75 * a * a) * min(1.6 * tyre.z, 1.0));
}

// One slope of torn water behind a tyre.
void Tear(vec3 tyre, float own, vec2 slope, float seed) {
	float steep = way.y - slope.y * way.x;
	if (steep > -0.05) return;
	float reach = (slope.x + slope.y * (from.x - tyre.x) - from.y) / steep;
	if (reach > ends || reach < CLEAR.y) return;
	vec3 at = from + way * reach;
	float gone = at.x - tyre.x;
	if (gone < TEARS.x || gone > TEARS.w) return;
	float off = at.z - tyre.y - Beside(gone, own), aside = abs(off) / (0.11 + 0.15 * gone);
	if (aside > 1.25) return;
	// Told in shares of the plume's width, so that the strings fan out with it, and bent, or they would lie like the teeth of a comb.
	vec2 p = vec2(at.x - 1.4 * axle.w, off / (0.6 + 0.35 * gone));
	float bend = Noise(p * vec2(1.7, 5.0) + seed);
	p += vec2(0.25, 0.09) * bend;
	float rag = Noise(p / RAG + seed + 11.0), shred = Noise(p / SHRED + seed + 23.0), string = Noise(p / STRING + seed + 37.0);
	// Seen from the side the streaks lie flat, and one thinner than a pixel would break into a dotted row: such fine ones run together.
	float across = abs(way.z) / max(length(way.xz), 1e-4), far_ = reach * length(way);
	float fine = smoothstep(BROAD.x, BROAD.y, SHRED.y * (0.6 + 0.35 * gone) * mix(1.0, abs(steep) / length(way), across) / far_);
	shred = mix(0.48, shred, fine);
	float thins = smoothstep(TEARS.y, TEARS.w, gone), much = mix(UNEQUAL.x, UNEQUAL.y, Noise(vec2(0.35 * axle.w, seed + 53.0)));
	float from_ = mix(0.46, 0.76, thins) + 0.10 * aside * aside - 0.13 * (much - 1.0), body = 0.58 * rag + 0.42 * shred;
	vec2 speck = vec2(p.x, off + 0.3 * p.x) / GRAIN;
	float bites = fine * (1.0 - 0.8 * smoothstep(0.35, 0.80, aside));
	body += CRUMBLES * (1.0 - 0.7 * thins) * bites * (Noise(vec2(speck.x + 0.45 * speck.y, speck.y - 0.30 * speck.x) + 4.0 * rag) - 0.5);
	float sheet = smoothstep(from_, from_ + SOFTLY * (1.6 - 0.6 * bites), body);
	// Long and thin, each with its own ends: lines of one height of a swell would close to rings.
	float strung = smoothstep(0.62, 0.90, string) * smoothstep(0.45, 1.0, gone) * (1.0 - smoothstep(0.50, 0.95, aside)) * fine;
	float covers = max(SHEET_COVER * sheet, STRING_COVER * strung * min(much, 1.0) * (1.0 - 0.5 * thins));
	covers *= smoothstep(TEARS.x, TEARS.y, gone) * (1.0 - smoothstep(TEARS.z, TEARS.w, gone)) * (1.0 - smoothstep(0.55, 1.25, aside)) * min(1.5 * tyre.z, 1.0);
	// A rag is lighter at its crest and along its torn rim.
	float crest = clamp(0.15 + 0.9 * (shred - 0.2) + 1.6 * sheet * (1.0 - sheet) + 0.35 * strung, 0.0, 1.0);
	shown = shown * (1.0 - covers) + mix(FOLD, CREST, crest) * covers;
	torn_ += covers * (1.0 - torn_);
}

// `tyre` is how far downstream it stands, how far to the left, and how much it throws.
void Stream(vec3 tyre, float own, int clouds) {
	if (tyre.z < 0.01) return;
	thrower = vec3(tyre.xy, own);
	float now = 0.16 * axle.w, stands = mix(STANDS.x, STANDS.y, Noise(vec2(now, 211.0 + 7.0 * own)));
	parts = mix(PARTS.x, PARTS.y, Noise(vec2(now, 251.0 + 7.0 * own)));
	Strings(tyre, own);
	if (clouds == STREAM) for (int k = 0; k < 2; ++k) Tear(tyre, own, SLOPES[k], 400.0 + 61.0 * float(k) + 29.0 * own);
	for (int k = 0; k < clouds; ++k) {
		float down = DOWN[k], s = tyre.x + down;
		float fed = k > 2 ? fast : 0.0, high = climb * (1.0 + RISES * fed) * (k > 3 ? stands * TOWERS : k > 2 ? stands : 1.0);
		Meet(vec3(s, HIGH[k] * high, tyre.y + Beside(down, own) + 0.5 * eye.w * s * s), HALF[k] * vec3(1.0, high, 1.0), DIMS[k] * tyre.z * THICK * (1.0 + FEEDS * fed));
	}
}

vec4 Pass(PassInput i) {
	vec3 look = Turned(vec3(vec2(i.UV.x - 0.5, 0.5 - i.UV.y) * lighting.Target.xy / lighting.View.y, -1.0));
	float stretch = length(look);
	look /= stretch;
	ends = i.Depth * stretch;
	vec2 down = vec2(sin(course.x), cos(course.x)), left = vec2(-down.y, down.x);
	from = vec3(-dot(axle.xz, down), -axle.y, -dot(axle.xz, left));
	way = vec3(dot(look.xz, down), look.y, dot(look.xz, left));
	// Nothing hangs higher than this, and most of the picture looks over it.
	const float TOP = 2.3;
	float over = from.y + way.y * ends;
	if (min(from.y, over) > TOP) return vec4(0.0);

	// The car's own back and left, as the water's way sees them.
	vec2 back = vec2(cos(course.y), sin(course.y)), side = vec2(-back.y, back.x);
	slant = back.y;
	climb = rear.z * (1.0 - FLATTER * abs(slant));
	fast = smoothstep(FAST.x, FAST.y, rear.w);
	Stream(vec3(side * HALF_TRACK - back * BASE, course.z), 1.0, FRONT_STREAM);
	Stream(vec3(-side * HALF_TRACK - back * BASE, course.w), -1.0, FRONT_STREAM);
	Stream(vec3(side * HALF_TRACK, rear.x), 1.0, STREAM);
	Stream(vec3(-side * HALF_TRACK, rear.y), -1.0, STREAM);
	thrower = vec3(0.0);
	vec3 tail = vec3(back * TAIL, 0.5 * (rear.x + rear.y));
	if (tail.z > 0.01) for (int k = 0; k < WAKE; ++k) {
		float s = tail.x + WAKE_DOWN[k], high = rear.z * (1.0 + RISES * fast) * (k > 0 ? TOWERS : 1.0);
		Meet(vec3(s, WAKE_HIGH[k] * high, tail.y + 0.5 * eye.w * s * s), WAKE_HALF[k] * vec3(1.0, high, 1.0), WAKE_DIMS[k] * tail.z * THICK * (1.0 + HEAPS * fast));
	}
	if (met < 0.004 && drops < 0.02 && torn_ < 0.02) return vec4(0.0);
	met = max(met, 1e-4);

	vec3 in_ = from + way * min(ends, way.y < -0.01 ? (AT - from.y) / way.y : ends);
	// They spread with the plumes and waver only over metres.
	vec2 at = vec2(in_.x - 1.2 * axle.w, in_.z / (0.75 + 0.10 * max(in_.x, 0.0))) / STREAK;
	at.y += 1.6 * Noise(at * vec2(0.8, 0.12) + 141.0);
	float streak = smoothstep(0.24, 0.76, 0.62 * Noise(at + 113.0) + 0.38 * Noise(at * vec2(1.9, 2.4) + 127.0));
	float uneven = mix(1.0, mix(HOLDS.x, HOLDS.y, streak), smoothstep(COMES.x, COMES.y, in_.x));
	met *= uneven;
	// A thick place catches the sky, and a thin one shows the dark of the road.
	light *= uneven * mix(1.0, 0.91 + 0.18 * streak, smoothstep(COMES.x, COMES.y, in_.x));

	float covers = 1.0 - exp(-met);
	vec3 mist = mix(SHADED, LIT, light / met) * mix(1.0, 0.85, covers) + GLEAM * min(bright / met, 1.5);
	// Sharpness goes with the light that is scattered on its way.
	vec3 behind = Colour(i.UV).rgb;
	float blur = BLURS * smoothstep(0.08, 1.1, met);
	if (blur > 0.3) {
		vec2 a = vec2(0.92, 0.38) * blur * lighting.Target.zw, b = vec2(-0.38, 0.92) * blur * lighting.Target.zw;
		behind = 0.2 * behind + 0.2 * (Colour(i.UV + a).rgb + Colour(i.UV - a).rgb + Colour(i.UV + b).rgb + Colour(i.UV - b).rgb);
		return vec4(mix(mix(behind, mist, covers) * (1.0 - torn_) + shown, DROP, drops), 1.0);
	}
	float both = 1.0 - (1.0 - covers) * (1.0 - torn_) * (1.0 - drops);
	return vec4(mix(mist * covers * (1.0 - torn_) + shown, DROP, drops) / max(both, 1e-4), both);
}
]]

-- Metres from the car's middle to its tail.
local TAIL = 2.0

return (string.gsub(SOURCE, "%u+_HERE", {
	TRACK_HERE = string.format("%.4f", Vehicle.Track / 2),
	BASE_HERE = string.format("%.4f", Vehicle.WheelBase),
	TAIL_HERE = string.format("%.4f", TAIL - Vehicle.WheelBase / 2),
}))
