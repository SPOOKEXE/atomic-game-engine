--!strict
-- The water that the tyres throw up, as a body in the air and not as a picture on the road: behind each tyre stands a plume, white and
-- dense at its root and from there a wedge that widens and climbs, torn into clumps that are drawn out along their flight. A pixel goes
-- through it in steps and gathers what it meets, so that it hides the road, the lines and the foot of the tail behind it and has
-- no outline: near the tyre its thin places break into drops, further back they pass into a veil. Both sides throw more and less by
-- themselves. Far behind, where the two have run into each other, a few large soft clouds do, reckoned exactly and not in steps.
--
-- All places are told along the water's way: `s` metres downstream of the rear axle, `h` over the road, `t` to the left.

local Vehicle = require(script.Parent.Parent.RallyDrive.Vehicle)

local SOURCE = [[
// Metres to the left that the water has got by itself at a quarter, half, three quarters and all of its reach: each part of it flies on
// the way it was thrown and does not turn with the car; the middle of the rear axle on the road, from the eye, and
// how far the mist has fallen back; which way the water goes and how the car stands to it, radians, and how much each front
// tyre throws; the same for the rear ones, how much of the whole plume each of them has, and
// how many metres back it reaches: at a start it has not flown far yet. A pass takes sixteen numbers, so the two shares are one:
// thousandths of the left tyre's, and behind the point the right one's.
#pragma parameter vec4 flown = 0, 0, 0, 0
#pragma parameter vec4 axle = 0, 0, 0, 0
#pragma parameter vec4 course = 0, 0, 0, 0
#pragma parameter vec4 rear = 0, 0, 0, 9

// Half the track, the wheel base, and from the rear axle to the tail, metres.
const float HALF_TRACK = TRACK_HERE, BASE = BASE_HERE, TAIL = TAIL_HERE;
// How thick all of it is, and what it looks like in the light of an overcast day: it has only the sky's light, so it is never
// lighter than the wet road beside it, darker low down where the car and the road shade it, and where it is thick.
const float THICK = 0.88;
const vec3 LIT = vec3(0.250, 0.267, 0.274), SHADED = vec3(0.158, 0.170, 0.176);
// It comes in clumps with gaps between them through which the road shows: two swells, each drawn out along its flight, metres long
// and wide, between which heights of them a gap goes over into a clump, and how much hangs in a gap and in a clump.
const vec2 LARGE = vec2(1.5, 0.46), SMALL = vec2(0.55, 0.18), GAPS = vec2(0.20, 0.80), HANGS = vec2(0.16, 1.80);
// Beside it single drops fly in strings: metres from one to the next, how many lanes a plume's half width has, how many of the
// lanes hold a string just there, how bright a drop is, how high they are seen, and metres behind the tyre in which they come and go.
const float APART = 0.15, LANES = 6.0, STRUNG = 0.28, FLIES = 0.16;
const vec3 DROP = vec3(0.37, 0.39, 0.40);
const vec4 FLOWN = vec4(0.10, 0.35, 0.9, 2.2);
// Behind each tyre the water stands as one body: a dense white root at the tyre, from there a wedge that widens and climbs, torn and
// grainy all through, whose sheets are only its thick places. It is gone through in steps. How high it is at the tyre, how much
// higher it gets, and metres behind the tyre in which it has climbed most of that; how wide it is there and how much wider for each metre.
const vec3 RISE = vec3(0.13, 0.80, 1.9);
const vec2 WIDENS = vec2(0.11, 0.15);
// How much of the view a metre of it takes: at the root, further back, and metres in which it thins from one to the other.
const vec3 DENSE = vec3(6.5, 0.64, 1.1);
// How deep it is torn and how soft its edge is, at the tyre and further back: cut sharp, its rags read as white curls.
const vec2 BITES = vec2(1.15, 1.62), EDGE = vec2(1.15, 1.25);
// A clump is so many metres long, and longer the faster the car is; across it is this share of the plume's width, at the tyre and from
// OLD metres on.
const vec2 LONG = vec2(0.34, 0.040), ACROSS = vec2(0.52, 0.66);
const float OLD = 2.0;
// Its finer octave is drawn out by the speed, as a shutter sees it: how many times finer it is along the flight and across it.
const vec2 FINE = vec2(0.95, 3.2);
// A thin place breaks into drops and does not fade evenly: metres of a grain along the flight and across it, one to three pixels for the
// camera behind the car, how deep, and metres behind the tyre in which that is over.
const vec2 GRAIN = vec2(0.055, 0.014);
const vec2 CRUMBLES = vec2(0.85, 1.6);
// How deep the thinnest places are broken further back.
const float RIM = 0.50;
// Further back the water is still drops and not smoke, down to a few centimetres: metres of a speck along the flight and across it, and
// of the gatherings in which they are plenty. Long ones read as fur. How much lighter a thick place is and how much more it hides, and
// metres behind the tyre in which they take over from what breaks up near it and in which they go under in the haze.
const vec2 SPRAYED = vec2(0.070, 0.016), GATHERED = vec2(0.42, 0.13);
const float GLITTERS = 0.22, STANDS = 0.36;
const vec2 TAKES_OVER = vec2(0.25, 1.1), DROWNS = vec2(4.0, 8.5);
// Round it hangs the finest mist, that joins the two behind the car and veils the foot of the tail: how much of the view a metre takes,
// and how fast it ends to the sides. Between the plumes the dark of the road stays, or the car would float.
const float VEIL = 0.22, ENDS = 0.50;
// Both tyres throw more and less in turn, each by itself: between these, and metres of water from one gust to the next, for the left and
// for the right one. A gust also throws higher, up to the lamps, but only thinly.
const vec2 GUSTS = vec2(0.24, 1.50), GUST = vec2(1.7, 2.3), TALL = vec2(0.65, 2.05);
const float THIN = 0.20;
// It starts a little behind the tread, so that the tyre is seen: metres in which it comes in.
const vec2 LEAVES = vec2(0.14, 0.68);
// The body is torn in three sizes: how much of the smallest, whose size against the middle one this is, along the flight and across it;
// between which heights a gap goes over into a clump, and how much hangs in each. In a slide it is one thick sheet, and gaps as deep read
// as lumps of snow: the second pair is for the car right across. And metres behind the tyre in which all that comes.
const float SMALLEST = 0.46;
const vec2 SMALLER = vec2(1.9, 2.4), TORN = vec2(0.36, 0.62), WHOLE = vec2(0.45, 1.60);
// How much of the whole plume a tyre has is told by `Tyres`: a merely wet road gives little, a pool more, a slide or a fast car all. FILM: how
// wide, how far aside, how high and how thick the least plume is against the whole one.
const vec4 FILM = vec4(0.58, 0.40, 0.58, 0.52);
// The little water is fine: how much softer its rags end, how much of its light it keeps, for the dark road shows through it, and how thick
// it is where a slow tyre throws little, or nothing would be left; and metres behind the tyre in which it is gone.
const float FINER = 0.8, DIMMER = 0.90, SLOWLY = 1.30;
const vec2 SOON = vec2(1.0, 6.0);
// It stands straight behind the tyre and so nearer the middle: `INNER` for it. And how wide and how thick the far clouds and the low mist are.
const vec2 NEARER = vec2(0.42, 0.86), FARS = vec2(0.55, 0.25);
// A front tyre's throw is told as this share, as in `Weather`.
const float TOLD = 0.4;
const vec4 CLUMPS = vec4(0.22, 2.85, 0.90, 1.70);
// How far to each side of the middle between the two plumes one goes over into the other, in shares of their width.
const float MEETS = 0.7;
// For a while one side runs through deeper water than the other: between these.
const vec2 DEEPER = vec2(0.60, 1.30);
// In a slide the outer wheel ploughs, when the car stands right across: how much more it throws, how much wider its plume is, how far
// aside for each metre back, and how much softer its clumps end. Thicker water with a sharp end shows them as hard spikes.
const float PLOUGHS = 0.5, BROADER = 0.9, SIDEWAYS = 0.55, SOFTER = 1.2;
// A front tyre's plume is as large as this share of a rear one's: the rest goes under the car.
const float FRONTS = 0.50;
// Metres of one step, and the most steps.
const float STEP = 0.16;
const int STEPS = 14;
// It is looked for only under a line that begins so high and climbs so much a metre, and never higher than the third: it thins out before that.
const vec3 UNDER_LINE = vec3(0.40, 0.62, 1.60);
// The light of it where the sky falls on it, low down in its own shade, and far back, where it takes the tone of the haze; and how much
// darker the side that looks to the wood.
const vec3 SKYWARD = vec3(0.640, 0.672, 0.685), UNDER = vec3(0.030, 0.033, 0.034), HAZY = vec3(0.245, 0.262, 0.270);
const float WOODWARD = 0.10;
// The light comes down through the water, so that its crests are white and its belly grey: how fast it is lost, what share of the dense
// root counts for it, or the root would be black, and where the clump that throws the shade is looked for, in clumps.
const float DARKENS = 3.2, CLEARER = 0.45;
const vec3 ABOVE = vec3(0.25, 0.0, 0.45);
// How much higher the last clouds of the wake stand than its first.
const float TOWERS = 1.35;
// Each plume goes further out or in than the other for a while: between these shares of its own way aside.
const vec2 PARTS = vec2(0.2, 2.2);
// Many soft clouds one behind the other add up to an even haze. So their sum is drawn out by the speed into long torn streaks: metres
// along the flight and across it, how much hangs in a thin one and in a thick one, how high over the road they are told apart, and from
// where to where behind the axle they come in. Rounder or deeper than this they read as separate puffs.
const vec2 STREAK = vec2(2.0, 0.17), HOLDS = vec2(0.58, 1.18), COMES = vec2(0.8, 2.2);
const float AT = 0.28;
// The most that what lies behind is blurred, in pixels.
const float BLURS = 2.6;
// Metres from the eye in which there is none, and in which it comes in.
const vec2 CLEAR = vec2(1.2, 2.8);

// Metres that a plume goes to its own side for each one back.
const float ASIDE = 0.11;
// In a slide the tread still throws its water along the wheel and not along the way of the car: how much of the wheel's slant the
// plume takes, metres in which the air ends that, and the share of its height that it loses when the car stands right across.
const float LEANS = 1.0, LEANT = 1.3, FLATTER = 0.35;
// Where the two have run into each other, far behind the tail. The last one hangs over the lane when the car is long past.
const int WAKE = 3;
const float WAKE_DOWN[3] = float[](3.40, 5.30, 9.50);
const vec3 WAKE_HALF[3] = vec3[](vec3(1.00, 0.27, 0.90), vec3(1.60, 0.33, 1.25), vec3(3.60, 0.45, 1.50));
const float WAKE_HIGH[3] = float[](0.30, 0.38, 0.50);
const float WAKE_DIMS[3] = float[](0.24, 0.20, 0.06);
// A fast car drags a mass of water behind it. `rear.w` tells the speed: between these it comes, 100 to 118 km/h. How much thicker
// and higher the far wake gets by it.
const vec2 FAST = vec2(13.0, 15.2);
const float HEAPS = 0.8, RISES = 0.1;
// The road close behind the bumper stays dark at every speed, or the car would lie on the picture and not stand on the road: the haze
// between the wheels leaves it alone up to so many metres behind the tail and is whole again at the second; and that far to each side
// of the car's middle, in shares of half the track.
const vec2 BARE = vec2(0.50, 2.20), BETWEEN = vec2(0.62, 1.05);
// In a slide it lay flat and grey on the rear wheel and ended in a hard cut at the sill, for what a look hits leaps there. So much of it goes
// where the road behind the wheel lies under the car; the rest are the strands that tie the plume to the wheel.
const float WHEEL = 0.75;
// It comes in a wide slide, told by its sine, and where a wheel throws much: a thin veil is all strands and stays.
const vec2 WIDE = vec2(0.10, 0.30), MUCH = vec2(1.05, 1.35);
// The plumes too leave the tail and that road free on their inner sides: from where to where aside, in shares of half the track.
const vec2 INNER = vec2(0.68, 1.20);
// Low torn mist lies between the two behind the car: how much, metres behind the tail in which it comes, how far aside it ends, how high it
// lies, between which heights of its noise it is torn, and its light. The road and the lamps' mirror in it must stay to be read.
const float LOW = 0.32, LIES = 0.16, LIGHT = 0.74;
const vec2 BEHIND = vec2(1.0, 3.2), ASIDE_ENDS = vec2(0.7, 1.5), LOW_TORN = vec2(0.36, 0.95);
// Metres to the left that the water `down` metres behind the rear axle lies off the car's present way: a smooth line through `flown`.
float Strays(float down) {
	float t = clamp(down / rear.w, 0.0, 1.0) * 4.0;
	int k = min(int(t), 3);
	float f = t - float(k), last = flown.w - flown.z;
	// It leaves straight back, so the line is mirrored at the axle; past the reach it goes on straight.
	float at[7] = float[](flown.x, 0.0, flown.x, flown.y, flown.z, flown.w, flown.w + last);
	float a = at[k], b = at[k + 1], c = at[k + 2], d = at[k + 3];
	return b + 0.5 * f * (c - a + f * (2.0 * a - 5.0 * b + 4.0 * c - d + f * (3.0 * (b - c) + d - a))) + last * 4.0 * max(down / rear.w - 1.0, 0.0);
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
float met = 0.0, light = 0.0, drops = 0.0;
// How much the two plumes let through, and their light times what they hide.
float through = 1.0;
vec3 shown = vec3(0.0);
// How far the wheels slant to the water's way, to the left, and how high the plumes climb now.
float slant = 0.0, climb = 1.0, fast = 0.0;
// How high the car's water climbs by how much all its tyres throw.
float high_ = 1.0;
// How far the car is in a slide, 0 to 1.
float across_ = 0.0;
// How much of the whole throw the left and the right tyres have, 0 to 1.
vec2 gives = vec2(1.0);
// How much of the haze is seen before what lies here: none before the foot of the tail and the road under it.
float hangs = 1.0;
// How far each side's plume goes aside just now: the left one's, the right one's.
vec2 parts = vec2(1.0);

// Metres to the left that a plume lies `down` metres behind its tyre.
float Beside(float down, float own) {
	return own * ASIDE * mix(FILM.y, 1.0, own > 0.0 ? gives.x : gives.y) * (own > 0.0 ? parts.x : parts.y) * down + LEANS * slant * LEANT * (1.0 - exp(-max(down, 0.0) / LEANT));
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
	vec2 q = vec2(at.x - axle.w + 0.7 * at.y, at.z - Strays(at.x) + 0.45 * at.y);
	float swell = 0.62 * Noise(q / LARGE) + 0.38 * Noise(q / SMALL + 9.1), clump = mix(HANGS.x, HANGS.y, smoothstep(GAPS.x, GAPS.y, swell));
	float here = dims * exp(-0.5 * off) * 2.5066 / narrow * share * clump;
	here *= smoothstep(CLEAR.x, CLEAR.y, nearest + 0.5 / narrow);
	met += here;
	light += here * clamp(0.45 + 0.9 * at.y + 0.5 * (swell - 0.5), 0.0, 1.0);
}

float Swell(vec3 p) {
	vec3 low = floor(p), f = p - low;
	ivec3 c = ivec3(low);
	f = f * f * (3.0 - 2.0 * f);
	ivec2 a = c.xy + ivec2(0, 157 * c.z), b = a + ivec2(0, 157);
	return mix(mix(mix(Corner(a), Corner(a + ivec2(1, 0)), f.x), mix(Corner(a + ivec2(0, 1)), Corner(a + ivec2(1, 1)), f.x), f.y),
		mix(mix(Corner(b), Corner(b + ivec2(1, 0)), f.x), mix(Corner(b + ivec2(0, 1)), Corner(b + ivec2(1, 1)), f.x), f.y), f.z);
}

// Drops in strings along the edges of a plume, each drawn out by its own speed and none like the next: round ones in even rows read as pearls.
void Strings(vec3 tyre, float own) {
	if (way.y > -0.02) return;
	float reach = (FLIES - from.y) / way.y;
	if (reach > ends || reach < CLEAR.x) return;
	vec3 at = from + way * reach;
	float gone = at.x - tyre.x;
	if (gone < FLOWN.x || gone > FLOWN.w) return;
	at.z -= Strays(at.x);
	float aside = (at.z - tyre.y - Beside(gone, own)) / ((0.09 + 0.13 * gone) * mix(FILM.x, 1.0, own > 0.0 ? gives.x : gives.y)), off = abs(aside);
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

// The part of the look for which `o + d * t` is below nothing.
void Below(float o, float d, inout vec2 part) {
	if (abs(d) < 1e-5) { if (o > 0.0) part.y = -1.0; return; }
	if (d > 0.0) part.y = min(part.y, -o / d); else part.x = max(part.x, -o / d);
}

// Where the torn water near a tyre is met, times how much it hides there, and that for how much it is grain.
vec3 grain_ = vec3(0.0);
float hidden_ = 0.0;

// How much of the haze is seen before a place on the road or the car.
float Hangs(vec2 ground, vec2 back, vec2 side) {
	return max(smoothstep(BARE.x, BARE.y, dot(ground, back) - TAIL), smoothstep(BETWEEN.x, BETWEEN.y, abs(dot(ground, side)) / HALF_TRACK));
}

// Goes through the water of two tyres that stand side by side, from the eye on: how far downstream each is, how far to the left, and how
// much it throws; `size` is the share of a rear tyre's plume.
void March(vec3 one, vec3 other, float size) {
	if (max(one.z, other.z) < 0.01) return;
	vec2 part = vec2(CLEAR.x, ends);
	float first = min(one.x, other.x), line = UNDER_LINE.x * size, widest = max(abs(one.y), abs(other.y)) + size * (1.5 + 1.5 * abs(slant)), most = 7.5 * size * size;
	Below(-from.y, -way.y, part);
	Below(from.y - line - UNDER_LINE.y * (from.x - first), way.y - UNDER_LINE.y * way.x, part);
	Below(from.y - UNDER_LINE.z * size, way.y, part);
	Below(first - from.x, -way.x, part);
	Below(from.x - first - most, way.x, part);
	float most_ = max(max(max(flown.x, flown.y), max(flown.z, flown.w)), 0.0), least = min(min(min(flown.x, flown.y), min(flown.z, flown.w)), 0.0);
	Below(from.z - widest - most_, way.z, part);
	Below(least - widest - from.z, -way.z, part);
	if (part.y <= part.x) return;
	// The wheel that goes first in a slide is the outer one.
	vec2 leads = clamp(vec2(one.x - other.x, other.x - one.x) / (-2.0 * HALF_TRACK), 0.0, 1.0);
	vec2 deep = mix(vec2(DEEPER.x), vec2(DEEPER.y), vec2(Noise(vec2(0.13 * axle.w, 611.0)), Noise(vec2(0.13 * axle.w, 683.0)))) * (1.0 + PLOUGHS * leads);
	vec2 holds = mix(CLUMPS.xy, CLUMPS.zw, across_);
	float long_ = LONG.x + LONG.y * rear.w, stepped = max(STEP * mix(0.6, 1.0, size), (part.y - part.x) / float(STEPS));
	for (int k = 0; k < STEPS; ++k) {
		float far_ = part.x + (float(k) + 0.5) * stepped, share = clamp((part.y - far_) / stepped + 0.5, 0.0, 1.0);
		if (share <= 0.0 || through < 0.03) break;
		vec3 at = from + way * far_;
		at.z -= Strays(at.x);
		// The plume whose middle is nearer, told in shares of its width.
		vec2 back_ = (at.x - vec2(one.x, other.x)) / size, wides = size * (WIDENS.x + WIDENS.y * max(back_, 0.0)) * (1.0 + BROADER * leads) * mix(vec2(FILM.x), vec2(1.0), gives);
		vec2 u2 = (at.z - vec2(one.y + Beside(back_.x * size, 1.0) + SIDEWAYS * leads.x * back_.x * size, other.y + Beside(back_.y * size, -1.0) - SIDEWAYS * leads.y * back_.y * size)) / wides;
		bool left = abs(u2.x) < abs(u2.y);
		// Midway between the two everything goes over from one to the other: a switch there stands as a straight line behind the car.
		float apart = abs(u2.y) - abs(u2.x), lefts = smoothstep(-MEETS, MEETS, apart), alone = smoothstep(0.0, MEETS, abs(apart));
		float gone = mix(back_.y, back_.x, lefts);
		if (gone < 0.02) continue;
		float u = left ? u2.x : u2.y, wide = mix(wides.y, wides.x, lefts), seed = left ? 0.0 : 37.0, throws = mix(other.z * deep.y, one.z * deep.x, lefts);
		// The whole pattern goes back with the water; only its length hangs on the speed, or it would run when the speed changes.
		float runs = at.x - 1.4 * axle.w, row = 501.0 + 90.0 * size;
		float gust = smoothstep(0.15, 0.85, mix(Noise(vec2(runs / GUST.y, row + 37.0)), Noise(vec2(runs / GUST.x, row)), lefts));
		float give = mix(gives.y, gives.x, lefts);
		float high = mix(FILM.z, 1.0, give) * size * (RISE.x + RISE.y * (1.0 - exp(-gone / RISE.z))) * climb * mix(TALL.x, TALL.y, gust), v = at.y / high;
		float old = 1.0 - exp(-gone / OLD), bites = mix(BITES.x, BITES.y, old), soft = SOFTER * mix(leads.y, leads.x, lefts), edge = mix(EDGE.x, EDGE.y, old) * (1.0 + soft + FINER * (1.0 - give)), body = 1.0 - 0.45 * u * u - v * v;
		float veil = max(VEIL * exp(-ENDS * u * u - 0.75 * v * v) - 0.012, 0.0) * smoothstep(0.1, 1.3, gone) * hangs;
		if (body < -bites && veil <= 0.0) continue;
		// Where none of it is left, nothing has to be made up either.
		float room = min(line + UNDER_LINE.y * (at.x - first), UNDER_LINE.z * size) - at.y;
		float left_ = (1.0 - smoothstep(mix(SOON.x, 2.0, give), mix(SOON.y, 7.2, give), gone / size)) * (1.0 - smoothstep(rear.w, rear.w + 1.5, gone)) * smoothstep(CLEAR.x, CLEAR.y, far_) * smoothstep(0.0, 0.45 * size, room);
		if (left_ <= 0.0) continue;
		// Told by its share of the width, so that a clump grows as the water spreads; and what is higher up was left behind sooner.
		float across = mix(ACROSS.x, ACROSS.y, old) * (0.16 * size + wide);
		vec3 p = vec3(at.x / long_ - 2.0 * axle.w + 0.8 * v, vec2(u * wide, at.y) / across + seed);
		float large = mix(0.5, Swell(p), alone), small = mix(0.5, Swell(p * FINE.xyy + 1.5 * large + 71.0), alone), swell = 0.58 * large + 0.42 * small;
		float thick = smoothstep(-0.25 * edge, 0.75 * edge, body - 0.35 + bites * 2.0 * (swell - 0.5));
		thick *= (DENSE.y + (DENSE.x - DENSE.y) * exp(-gone / DENSE.z)) * smoothstep(LEAVES.x, LEAVES.y, gone) * mix(1.0, THIN, smoothstep(0.50, 1.25, v));
		// At the tyre it is still whole: torn there, single pieces of it stand like splinters under the bumper.
		float tears = smoothstep(WHOLE.x, WHOLE.y, gone);
		if (thick > 0.0 && tears > 0.0) {
			float smallest = mix(0.5, Swell(p * vec3(FINE.x * SMALLER.x, FINE.yy * SMALLER.y) + 2.0 * small + 133.0), alone);
			thick *= mix(1.0, mix(holds.x, holds.y, smoothstep(TORN.x, TORN.y, 0.5 * large + (0.5 - SMALLEST) * small + SMALLEST * smallest)), tears);
		}
		thick = (thick + veil * (0.35 + 1.3 * large)) * throws * mix(mix(SLOWLY, FILM.w, smoothstep(0.3, 0.9, throws)), 1.0, give) * mix(GUSTS.x, GUSTS.y, gust) / mix(1.0, size, 0.5);
		thick *= mix(mix(hangs, 1.0, across_), 1.0, smoothstep(mix(NEARER.x, INNER.x, give), mix(NEARER.y, INNER.y, give), abs(at.z) / HALF_TRACK));
		thick *= left_;
		float hides = through * (1.0 - exp(-thick * stepped * share));
		if (hides < 0.002) continue;
		// How much water hangs over it: by its height in the plume, less at the sides, and by the clump above it.
		float over = max(1.0 - v, 0.0) * high * (1.0 - 0.45 * min(u * u, 1.5)) * mix(DENSE.y, CLEARER * DENSE.x, exp(-gone / DENSE.z));
		over *= 0.2 + 1.3 * mix(0.5, Swell(p + ABOVE), alone);
		float lit = clamp(exp(-DARKENS * over) * (0.7 + 0.6 * small) - WOODWARD * clamp(left ? u : -u, 0.0, 1.0), 0.0, 1.0) * mix(DIMMER, 1.0, give);
		shown += hides * mix(mix(UNDER, SKYWARD, lit), HAZY, 0.55 * smoothstep(1.5, 5.0, gone));
		through -= hides;
		grain_ += hides * vec3(runs, at.z + 0.8 * at.y, exp(-gone / CRUMBLES.y));
		hidden_ += hides;
	}
}

// Breaks the thin places of the water into drops: all of them near a tyre, and further back what is thinnest, so that its rim is ragged.
void Crumble() {
	if (hidden_ < 0.01) return;
	vec3 at = grain_ / hidden_;
	vec2 speck = at.xy / GRAIN;
	float drop = 0.6 * Noise(vec2(speck.x + 0.35 * speck.y, speck.y - 0.20 * speck.x)) + 0.4 * Noise(speck * vec2(0.45, 0.5) + 17.0);
	float whole = clamp(hidden_, 0.0, 1.0), broken = smoothstep(drop - 0.38, drop + 0.38, whole), rim = RIM * (1.0 - smoothstep(0.25, 0.75, whole)) * smoothstep(0.12, 0.5, at.z), covers = mix(whole, broken, max(CRUMBLES.x * at.z, rim));
	shown *= covers / whole;
	through = 1.0 - covers;
}

// How thick the drops lie at a place in the spray, -1 to 1: `runs` metres along the water and `aside` across the flight.
float Drops(float runs, float aside) {
	vec2 at = vec2(runs, aside), turned = vec2(0.94 * runs + 0.34 * aside, 0.94 * aside - 0.34 * runs);
	float wide = Noise(turned / GATHERED + 223.0), small = Noise(at / SPRAYED + 251.0), next = Noise(turned / SPRAYED * vec2(0.55, 0.50) + 283.0);
	// Of two sizes: all of one, they read as frosted glass.
	return clamp((small + 0.7 * next - 0.85) * (0.30 + 1.5 * wide) + 0.5 * (wide - 0.5), -1.0, 1.0);
}

vec4 Pass(PassInput i) {
	vec3 look = CameraRay(i.UV);
	ends = i.Depth / dot(look, CameraRay(vec2(0.5)));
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
	across_ = min(3.0 * abs(slant), 1.0);
	high_ = 0.8 + 0.25 * min(max(max(rear.x, rear.y), max(course.z, course.w) / TOLD), 1.0);
	gives = min(vec2(floor(rear.z) * 0.001, fract(rear.z) / 0.998), 1.0);
	climb = high_ * (1.0 - FLATTER * abs(slant));
	fast = smoothstep(FAST.x, FAST.y, rear.w);
	float now = 0.16 * axle.w;
	parts = mix(vec2(PARTS.x), vec2(PARTS.y), vec2(Noise(vec2(now, 258.0)), Noise(vec2(now, 244.0))));
	vec2 ground = (from + way * ends).xz;
	hangs = Hangs(ground, back, side);
	float thins = WHEEL * smoothstep(WIDE.x, WIDE.y, abs(slant)) * smoothstep(MUCH.x, MUCH.y, max(rear.x, rear.y));
	if (thins > 0.0 && way.y < -0.05) hangs -= thins * max(hangs - Hangs((from - way * (from.y / way.y)).xz, back, side), 0.0);
	float all_ = max(gives.x, gives.y);
	vec3 one = vec3(side * HALF_TRACK, rear.x), other = vec3(-side * HALF_TRACK, rear.y);
	Strings(one, 1.0);
	Strings(other, -1.0);
	March(one, other, 1.0);
	March(vec3(one.xy - back * BASE, course.z), vec3(other.xy - back * BASE, course.w), FRONTS);
	Crumble();
	if (hidden_ > 0.01 && way.y < -0.05) {
		// Told on one level plane: the middle of the water met leaps from one pixel to the next, and a pattern hung on it curls like marble.
		vec3 at = from + way * ((AT - from.y) / way.y);
		float gone = -log(max(grain_.z / hidden_, 1e-4)) * CRUMBLES.y, here = smoothstep(TAKES_OVER.x, TAKES_OVER.y, gone) * (1.0 - smoothstep(DROWNS.x, DROWNS.y, gone)) * smoothstep(0.05, 0.16, -way.y);
		float lies = here * Drops(at.x - 1.4 * axle.w, at.z - Strays(at.x)), whole = 1.0 - through, covers = clamp(whole + STANDS * lies * whole * (1.0 - whole) * 2.0, 0.0, 1.0);
		shown *= covers / max(whole, 1e-3) * (1.0 + GLITTERS * (max(lies, 0.0) + 0.5 * min(lies, 0.0)));
		through = 1.0 - covers;
	}
	vec3 tail = vec3(back * TAIL, 0.5 * (rear.x + rear.y));
	if (tail.z > 0.01) for (int k = 0; k < WAKE; ++k) {
		float s = tail.x + WAKE_DOWN[k], high = high_ * (1.0 + RISES * fast) * (k > 0 ? TOWERS : 1.0);
		Meet(vec3(s, WAKE_HIGH[k] * high, tail.y + Strays(s)), WAKE_HALF[k] * vec3(1.0, high * mix(FILM.z, 1.0, all_), mix(FARS.x, 1.0, all_)), mix(FARS.y, 1.0, all_) * WAKE_DIMS[k] * tail.z * THICK * (1.0 + HEAPS * fast) * hangs);
	}
	if (way.y < -0.05) {
		vec3 low = from + way * min(ends, (LIES - from.y) / way.y);
		float past = dot(low.xz, back) - TAIL, lane = low.z - Strays(low.x), off = abs(lane - tail.y) / HALF_TRACK;
		if (past > BEHIND.x && off < ASIDE_ENDS.y) {
			vec2 at = vec2(low.x - 1.4 * axle.w, lane);
			float bend = Noise(at / vec2(1.1, 0.5) + 331.0);
			float torn = 0.45 * Noise(at / vec2(0.90, 0.15) + vec2(0.0, 1.1 * bend) + 347.0);
			torn += 0.33 * Noise(at / vec2(0.42, 0.055) + vec2(0.0, 1.7 * bend) + 359.0) + 0.22 * Noise(at / vec2(0.12, 0.022) + 367.0);
			float ends_ = (1.0 - smoothstep(ASIDE_ENDS.x, ASIDE_ENDS.y, off)) * min(rear.x + rear.y, 1.0);
			float wisp = mix(FARS.y, 1.0, all_) * LOW * smoothstep(LOW_TORN.x, LOW_TORN.y, torn + 0.10 * off) * smoothstep(BEHIND.x, BEHIND.y, past) * ends_;
			met += wisp;
			light += LIGHT * wisp;
		}
	}
	if (met < 0.004 && drops < 0.02 && through > 0.99) return vec4(0.0);
	met = max(met, 1e-4);

	vec3 in_ = from + way * min(ends, way.y < -0.01 ? (AT - from.y) / way.y : ends);
	// They spread with the plumes and waver only over metres.
	vec2 at = vec2(in_.x - 1.2 * axle.w, (in_.z - Strays(in_.x)) / (0.75 + 0.10 * max(in_.x, 0.0))) / STREAK;
	at.y += 1.6 * Noise(at * vec2(0.8, 0.12) + 141.0);
	float streak = smoothstep(0.24, 0.76, 0.62 * Noise(at + 113.0) + 0.38 * Noise(at * vec2(1.9, 2.4) + 127.0));
	float uneven = mix(1.0, mix(HOLDS.x, HOLDS.y, streak), smoothstep(COMES.x, COMES.y, in_.x));
	met *= uneven;
	// A thick place catches the sky, and a thin one shows the dark of the road.
	light *= uneven * mix(1.0, 0.91 + 0.18 * streak, smoothstep(COMES.x, COMES.y, in_.x));

	float covers = 1.0 - exp(-met);
	vec3 mist = mix(SHADED, LIT, light / met) * mix(1.0, 0.85, covers);
	// Sharpness goes with the light that is scattered on its way.
	vec3 behind = Colour(i.UV).rgb;
	float blur = BLURS * smoothstep(0.08, 1.1, met);
	if (blur > 0.3) {
		vec2 a = vec2(0.92, 0.38) * blur * lighting.Target.zw, b = vec2(-0.38, 0.92) * blur * lighting.Target.zw;
		behind = 0.2 * behind + 0.2 * (Colour(i.UV + a).rgb + Colour(i.UV - a).rgb + Colour(i.UV + b).rgb + Colour(i.UV - b).rgb);
		return vec4(mix(mix(behind, mist, covers) * through + shown, DROP, drops), 1.0);
	}
	float both = 1.0 - (1.0 - covers) * through * (1.0 - drops);
	return vec4(mix(mist * covers * through + shown, DROP, drops) / max(both, 1e-4), both);
}
]]

-- Metres from the car's middle to its tail.
local TAIL = 2.0

return (string.gsub(SOURCE, "%u+_HERE", {
	TRACK_HERE = string.format("%.4f", Vehicle.Track / 2),
	BASE_HERE = string.format("%.4f", Vehicle.WheelBase),
	TAIL_HERE = string.format("%.4f", TAIL - Vehicle.WheelBase / 2),
}))
