--!strict
-- What the astronaut is made of: one surface shader for the whole mesh, picked by the number each
-- vertex carries. Cloth, glove leather, rubber, anodised ring, painted shell and the gold visor.
--
-- Everything is worked out on the uncut cloth (Attribute1), so weave, stains and wear stay put when
-- the suit bends. Fine bumps go flat with distance, so a far figure does not shimmer. The glove's
-- joints, seams and rubber are drawn from the bones of the open hand, so they need no triangles.

local Rig = require(script.Parent.Rig)

local Suit = {}

Suit.NAME = "DerelictAstronautSuit"

-- The surface numbers. The shader below lists them in the same order.
Suit.Surfaces = {
	Cloth = 0,
	Orange = 1,
	Glove = 2,
	Rubber = 3,
	Blue = 4,
	Steel = 5,
	Shell = 6,
	Visor = 7,
	Plastic = 8,
	Screen = 9,
	Strap = 10,
	Lamp = 11,
	Copper = 12,
	Label = 13, -- printed: place on the wrist picture, and 1 for red under the print, 0 for black
	Red = 14,
}

-- The share of the wrist picture's height that its two pages take (`Screen.luau` draws it).
Suit.PAGES = 384 / 448
-- How wide a knuckle pad is, in radii of its finger.
Suit.PAD_WIDTH = 1.62
-- Where the middle of the thumb's pad is, metres down from its first joint.
Suit.THUMB_PAD = 0.027

local SOURCE = [[
#include "engine/look"
#pragma parameter float torch = 0
#pragma parameter float page = 0
#pragma parameter float painted = 1
#pragma parameter float roomKind = 0
#pragma parameter vec3 roomX = 1, 0, 0
#pragma parameter vec3 roomZ = 0, 0, 1
#pragma parameter vec4 heldAhead = 0, 0, -1, 0
#pragma texture screen

const int CLOTH = 0, ORANGE = 1, GLOVE = 2, RUBBER = 3, BLUE = 4, STEEL = 5, SHELL = 6, VISOR = 7;
const int PLASTIC = 8, SCREEN = 9, STRAP = 10, LAMP = 11, COPPER = 12, LABEL = 13, RED = 14;
// How much of the picture's height the two pages take. Under them is the print of the housing.
const float PAGES = @PAGES@;

// The open right hand: first joint, right and up of each finger, thumb first, then how far down the
// finger its two joints and its end are, and half the width of a knuckle pad.
const vec3 FINGER[5] = vec3[5](@FINGER@);
const vec3 ACROSS[5] = vec3[5](@ACROSS@);
const vec3 UPWARD[5] = vec3[5](@UPWARD@);
const vec3 JOINTS[5] = vec3[5](@JOINTS@);
const float PAD[5] = float[5](@PAD@);

// Threads over and under: 1 on the back of a thread, 0 between two.
float Threads(vec2 at, float pitch) {
	vec2 thread = at / pitch * 3.14159265;
	float over = sin(thread.x) * sin(thread.y);
	return abs(sin(thread.x)) * step(0.0, over) + abs(sin(thread.y)) * step(over, 0.0);
}

// The same as a height in metres, faded out once a pixel covers a thread.
float Weave(vec2 at, float pitch, float pixel) {
	float seen = 1.0 - smoothstep(pitch * 0.18, pitch * 0.55, pixel);
	return seen <= 0.0 ? 0.0 : Threads(at, pitch) * pitch * 0.034 * seen;
}

// How much of what only a camera a hand's breadth away can see is left, from the size of a pixel. The film
// is drawn at two thirds of its size, so a thread of the weave is lost even there.
float NearCloth(float pixel) {
	return 1.0 - smoothstep(0.0008, 0.00115, pixel);
}

// What is left of a weave whose threads are finer than a pixel: some threads are thicker than others, so
// faint short streaks run both ways. A regular pattern would crawl or read as a basket. 0 in the mean.
// Its count round the arm is the same everywhere, or it would run in rings at the wide elbow. `round`
// tells a sleeve.
float Grain(vec3 p, float round, float pixel) {
	float seen = round < 0.5 ? 0.0 : NearCloth(pixel);
	if (seen <= 0.0) return 0.0;
	vec2 at = vec2(atan(p.y, p.x) * 0.068, p.z);
	return (LookNoise(vec3(at * vec2(900.0, 110.0), 2.0)) + LookNoise(vec3(at * vec2(110.0, 900.0), 9.0)) - 1.0) * seen;
}

// The same for a glove, whose cloth is laid flat on each side of the hand, and coarser: it is held farther off.
float GloveGrain(vec2 at, float pixel) {
	float seen = 1.0 - smoothstep(0.0009, 0.0017, pixel);
	if (seen <= 0.0) return 0.0;
	return (LookNoise(vec3(at * vec2(620.0, 90.0), 2.0)) + LookNoise(vec3(at * vec2(90.0, 620.0), 9.0)) - 1.0) * seen;
}

float Bump(float x) {
	return exp(-x * x);
}

// Folds of slack cloth, too small for the mesh: long across the limb, short along it (z), wandering,
// and in patches, because cloth is pulled flat somewhere. Tops are round: a sharp one catches a low
// sun as a thin white worm. 0 to about 1.
float Folds(vec3 p) {
	float wander = LookNoise(p * vec3(13.0, 13.0, 17.0) + 5.1);
	float slack = smoothstep(0.18, 0.72, LookNoise(p * 9.0 + 2.7));
	float wide = LookNoise(vec3(p.xy * 15.0, p.z * 50.0 + wander * 3.4)) * 2.0 - 1.0;
	float small = LookNoise(vec3(p.xy * 34.0 + 9.0, p.z * 104.0 + wander * 5.0)) * 2.0 - 1.0;
	float tall = 1.0 - sqrt(wide * wide + 0.02);
	return tall * tall * (0.35 + 0.65 * slack) + (1.0 - sqrt(small * small + 0.04)) * 0.3 * (0.3 + 0.7 * slack);
}

// A few creases where slack cloth is pressed shut: a sharp valley with a steep and a gentle side. They run
// across the limb and run out in the cloth, because a line of one width all along looks drawn. 1 in the
// bottom.
float Pinches(vec3 p, float pixel) {
	float wander = LookNoise(p * vec3(16.0, 16.0, 7.0) + 3.3);
	float off = (LookNoise(vec3(p.xy * 7.0 + 21.0, p.z * 27.0 + wander * 2.6)) - 0.5) / 27.0;
	float kept = smoothstep(0.46, 0.84, LookNoise(p * vec3(17.0, 17.0, 21.0) + 17.0));
	return exp(-abs(off) / max(off > 0.0 ? 0.0012 : 0.0052, pixel * 0.5)) * kept;
}

// Creases smaller still. Only a close camera sees the last of them, so only there are they paid for.
float Crumple(vec3 p, float pixel) {
	float middle = LookNoise(p * vec3(58.0, 58.0, 83.0) + 7.7) * 2.0 - 1.0;
	float height = sqrt(middle * middle + 0.12) * 0.0008;
	if (pixel < 0.0016) {
		float fine = LookNoise(p * 171.0 + 3.1) * 2.0 - 1.0;
		height += sqrt(fine * fine + 0.03) * 0.00024 * (1.0 - smoothstep(0.0008, 0.0016, pixel));
	}
	return height;
}

// How far outside a box with round corners. Below 0 inside.
float Outside(vec2 at, vec2 half_, float round) {
	vec2 q = abs(at) - half_ + round;
	return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - round;
}

// The place in the frame of a finger: across, up, and metres down it from its first joint.
vec3 OnFinger(vec3 p, int n) {
	vec3 from = p - FINGER[n];
	return vec3(dot(from, ACROSS[n]), dot(from, UPWARD[n]), -dot(from, cross(ACROSS[n], UPWARD[n])));
}

int NearestFinger(vec3 p) {
	int nearest = 0;
	float least = 1e9;
	for (int n = 0; n < 5; n++) {
		vec3 q = OnFinger(p, n);
		q.z -= clamp(q.z, 0.0, JOINTS[n].z);
		float far = dot(q, q);
		if (far < least) {
			least = far;
			nearest = n;
		}
	}
	return nearest;
}

// The sewn lines of the glove. x: how far off the nearest one, y: metres along it.
vec2 GloveSeam(vec3 p, vec3 q, int n) {
	// Along both sides of a finger, and on round the edge of the hand.
	vec2 seam = q.z > 0.0 ? vec2(q.y + 0.001, q.z) : vec2(p.y + 0.003, p.z);
	if (n == 0) {
		float root = q.z - 0.004;
		if (abs(root) < abs(seam.x)) seam = vec2(root, q.x + q.y);
		float pad = Outside(vec2(q.x, q.z - @THUMB@), vec2(PAD[0], 0.0145), 0.004) - 0.0032;
		if (q.y > 0.0 && abs(pad) < abs(seam.x)) seam = vec2(pad, q.x + q.z);
	} else if (q.y > 0.0) {
		float pad = Outside(vec2(q.x, q.z + 0.016), vec2(PAD[n], 0.0122), 0.004) - 0.0032;
		if (abs(pad) < abs(seam.x)) seam = vec2(pad, q.x + q.z);
	}
	if (p.y > 0.006) {
		float patch_ = Outside(p.xz + vec2(0.001, 0.034), vec2(0.0185, 0.0155), 0.005);
		if (abs(patch_) < abs(seam.x)) seam = vec2(patch_, p.x + p.z);
	}
	return seam;
}

// 1 where the glove is rubber: the pad of each finger's last joint, and a patch on the palm. The thumb
// is all cloth: it is turned so that its pad would face a camera. `soft` is half the width of its edge.
float GloveRubber(vec3 p, vec3 q, int n, float soft) {
	float cap = n == 0 ? -1.0 : q.z - (JOINTS[n].z - 0.0165);
	float palm = -Outside(p.xz + vec2(-0.002, 0.06), vec2(0.027, 0.029), 0.008);
	return smoothstep(-soft, soft, max(min(cap, 0.0025 - q.y), min(palm, -p.y - 0.012)));
}

// Creases that a finger's bending has pressed into the glove for good: three to a joint, that wander, lean
// and run out, for rings of one width would look like a drawn hinge. 1 in the bottom of the deepest.
float Knuckles(vec3 q, int n, float pixel) {
	float deep = 0.0;
	if (q.z < 0.0) return deep;
	for (int joint = 0; joint < 2; joint++) {
		float past = q.z - JOINTS[n][joint];
		if (abs(past) > 0.014) continue;
		for (int line = -1; line <= 1; line++) {
			float own = float(n * 6 + joint * 3 + line) * 3.7;
			float wander = LookNoise(vec3(q.xy * 120.0, own)) - 0.5;
			float off = past - float(line) * 0.0052 - wander * 0.0062 - q.x * (LookNoise(vec3(own, 1.5, 4.5)) - 0.5) * 0.5;
			float kept = smoothstep(0.12, 0.42, LookNoise(vec3(q.xy * 75.0 + 31.0, own))) * (line == 0 ? 1.0 : 0.75);
			deep = max(deep, kept * exp(-abs(off) / max(off > 0.0 ? 0.0010 : 0.0024, pixel * 0.6)));
		}
	}
	return deep;
}

float GloveHeight(vec3 p, int n, float pixel) {
	vec3 q = OnFinger(p, n);
	float height = 0.0;
	// Pleats over the two joints, that open when the finger bends.
	for (int joint = 0; joint < 2; joint++) {
		float past = q.z - JOINTS[n][joint];
		height += 0.0001 * cos(past * 1257.0) * (1.0 - smoothstep(0.0055, 0.0085, abs(past))) * smoothstep(-0.005, 0.003, q.y);
	}
	float seam = GloveSeam(p, q, n).x;
	height += 0.0009 * Bump(seam / 0.0034) - 0.0013 * Bump(seam / 0.0011);
	float rubber = GloveRubber(p, q, n, 0.0020);
	// Rubber stands on the cloth, with ribs across it.
	height += rubber * (0.0006 + 0.00013 * sin((q.z > 0.0 ? q.z : p.z) * 2244.0) * (1.0 - smoothstep(0.0009, 0.0018, pixel)));
	// Creases of the closed hand stay in the leather: deep behind the knuckles, weaker down the fingers.
	float creased = mix(0.0036, 0.0021, smoothstep(-0.004, 0.012, q.z));
	// The folds run out before the rubber begins, about their middle height. Cut off at its edge they would
	// leave a step that catches a lamp as a thin white wire.
	float loose = 1.0 - GloveRubber(p, q, n, 0.0070);
	return height + loose * (creased * (Folds(p * 1.5) - 0.3) + Crumple(p, pixel) * 0.9) - (1.0 - rubber) * 0.0026 * Knuckles(q, n, pixel);
}

// Drops of oil: at most one in each cell of a grid, kept off its walls. 1 in the middle of a drop.
float Drops(vec3 p, float ragged) {
	vec3 cell = floor(p);
	vec3 dice = LookHash3(cell);
	float wide = 0.05 + 0.12 * dice.y;
	return step(0.8, dice.x) * (1.0 - smoothstep(wide * 0.4, wide, length(p - cell - 0.3 - 0.4 * dice.yzx) + 0.08 * ragged));
}

// The place on the cloth in metres, along its two threads. A sleeve, a leg and the body are tubes of
// two pieces sewn together, so there it is the way round from the middle of a piece, and the way
// down: no thread is stretched, and the jump from one piece to the other is under the seam.
vec2 Laid(vec3 p, vec3 flat_, float round) {
	if (round > 0.0) {
		vec2 out_ = round > 0.5 ? p.xy : p.yx;
		return vec2(atan(out_.y, abs(out_.x)) * fract(round), p.z);
	}
	return flat_.x > max(flat_.y, flat_.z) ? p.zy : flat_.y > flat_.z ? p.xz : p.xy;
}

// Cloth is a little longer than the thread it is sewn with, so it gathers in short creases that end
// at the seam. `off` is how far away the seam is, `along` the way it runs.
float Pucker(float off, float along) {
	float wander = LookNoise(vec3(along * 62.0, off * 40.0, 3.0)) * 5.0;
	return sin(along * 560.0 + wander) * exp(-abs(off) * 95.0) * smoothstep(0.15, 0.7, LookNoise(vec3(along * 31.0, 7.0, 1.0)));
}

// `sewn` is how far off the seams along and round the limb are, and the radius of the tube. `thread` is
// the pixel as the weave sees it. `shaped` is under 1 on the sleeve
// whose folds are all in the mesh: only the soft ones are drawn on it, and no pinches.
float ClothHeight(vec3 p, vec3 flat_, int kind, int finger, vec3 sewn, float pixel, float thread, float shaped) {
	float pitch = kind == STRAP ? 0.0022 : kind == GLOVE ? 0.0007 : 0.0008;
	vec2 at = Laid(p, flat_, sewn.z);
	float weave = Weave(at, pitch, thread);
	if (kind == GLOVE) return weave + GloveHeight(p, finger, pixel);
	if (kind == STRAP) return weave + Crumple(p, pixel) * 0.08;
	float gathered = (Pucker(sewn.x, at.y) + Pucker(sewn.y, at.x)) * 0.00062;
	float pressed = kind == CLOTH && shaped == 1.0 ? Pinches(p, pixel) * 0.0040 : 0.0;
	if (kind == CLOTH) weave += Grain(p, sewn.z, thread) * 0.00007;
	return weave + gathered - pressed + (Folds(p) * 0.0078 + Crumple(p, pixel) * 1.5 * shaped) * (kind == ORANGE ? 0.55 : 1.0);
}

float Scratches(vec3 p) {
	float n = LookNoise(p * vec3(900.0, 60.0, 900.0));
	float m = LookNoise(p * vec3(70.0, 800.0, 110.0) + 5.0);
	return smoothstep(0.80, 0.95, max(n, m)) * smoothstep(0.35, 0.7, LookNoise(p * 40.0));
}

// Single scratches of one slant in hard paint, 0 to 1: `lanes` thin planes a metre through the part, each
// cut in pieces `long_` metres long of which one in a few holds a scratch. `out_` is the way the face
// looks, because a plane that lies almost in the face would draw a band. A scratch thinner than a pixel
// gets paler and not wider, so it does not turn into a drawn line far off.
float Hairs(vec3 p, vec3 out_, vec3 run, vec3 over, float lanes, float long_, float share, float pixel) {
	float lean = dot(over, out_);
	float cut = sqrt(max(1.0 - lean * lean, 0.0));
	float across = dot(p, over) * lanes + 0.8 * LookNoise(p * 8.0 + run * 5.0);
	float lane = floor(across);
	float along = dot(p, run) / long_ + LookHash3(vec3(lane, 7.0, lanes)).x;
	vec3 luck = LookHash3(vec3(lane, floor(along), lanes + 3.0));
	float reach = mix(0.12, 0.46, luck.y * luck.y);
	float ends = 1.0 - smoothstep(reach * 0.3, reach, abs(fract(along) - 0.5));
	float width = max(0.00030, pixel * 0.5);
	float off = (fract(across) - 0.5 - (luck.z - 0.5) * 0.5) / (lanes * max(cut, 0.2));
	return step(luck.x, share) * (1.0 - 0.55 * fract(luck.x * 37.0)) * ends * Bump(off / width) * min(1.0, 0.0011 / width) * smoothstep(0.35, 0.65, cut);
}

// How far a place on a box is from the nearest edge of the face it is on. `half_` is half its size.
float FromEdge(vec3 p, vec3 half_) {
	vec3 off = half_ - abs(p);
	return max(min(off.x, off.y), min(max(off.x, off.y), off.z));
}

// 1 where the edge of a hard box is rubbed bare: ragged, wider on a big box, and only on the fifth or so
// of its length that hands and knocks reach. An edge that is bare all along looks drawn.
float Bare(vec3 p, vec3 half_) {
	float thin = min(half_.x, min(half_.y, half_.z));
	if (thin < 0.0008) return 0.0;
	float knocked = smoothstep(0.52, 0.60, LookNoise(p * 95.0 + 13.7) * 0.7 + LookNoise(p * 260.0 + 2.9) * 0.3);
	if (knocked <= 0.0) return 0.0;
	float reach = clamp(thin * 0.24, 0.0004, 0.0042);
	float ragged = LookNoise(p * 0.3 / reach + 6.3) * 0.7 + LookNoise(p * 1.4 / reach + 1.9) * 0.45;
	return knocked * (1.0 - smoothstep(0.5, 1.0, FromEdge(p, half_) / (reach * max(ragged * 2.6 - 0.45, 0.02))));
}

// 1 inside an upright box about the origin, with an edge `soft` wide.
float Pane(vec2 at, vec2 half_, float soft) {
	vec2 q = smoothstep(-vec2(soft), vec2(soft), half_ - abs(at));
	return q.x * q.y;
}

// The passage of the station round a head that floats in it, as `DerelictSetPassage` builds it:
// windows on +X with the sun behind them, its patches on the lockers across, lamps on the ceiling,
// a dark frame every three metres and a bright room at the far end of -Z.
float Passage(vec3 way) {
	vec3 head = vec3(0.55, 1.6, 1.7);
	vec3 wall = (mix(vec3(-1.15, 0.0, -40.0), vec3(1.55, 2.5, 4.6), step(0.0, way)) - head) / (way + (step(0.0, way) * 2.0 - 1.0) * 1e-4);
	float far = min(wall.x, min(wall.y, wall.z));
	vec3 at = head + way * far;
	float bay = (fract(at.z / 3.0) - 0.5) * 3.0;
	float soft = 0.03 + 0.03 * far;
	float seen;
	if (far == wall.x && way.x > 0.0) {
		float bars = smoothstep(0.02, 0.02 + soft, abs(abs(bay) - 0.21));
		seen = 0.40 + 8.0 * Pane(vec2(bay, at.y - 1.74), vec2(0.62, 0.19), soft) * (0.35 + 0.65 * bars);
	} else if (far == wall.x) {
		float doors = smoothstep(0.0, 0.05 + soft, abs(fract(at.z / 0.42) - 0.5));
		seen = 0.20 * (0.5 + 0.5 * doors) + 4.5 * Pane(vec2(bay + 0.68, at.y - 0.88), vec2(0.60, 0.19), soft);
	} else if (far == wall.y) {
		seen = way.y > 0.0 ? 0.16 + 3.4 * Pane(vec2(at.x, bay), vec2(0.16, 0.5), soft) : 0.13;
	} else {
		seen = 0.18 + 0.16 * LookNoise(at * 5.0);
	}
	if (far != wall.z) seen *= 0.2 + 0.8 * smoothstep(0.14, 0.18 + soft, 1.5 - abs(bay));
	return mix(seen, 1.1, smoothstep(7.0, 17.0, far));
}

// Outside the station: the planet under the horizon and the sky over it, with the hull toward +Z.
// By day the sea and clouds are bright and the hull is lit. By night there are towns, the green and
// red of the aurora over the edge of the planet, and lamps on the hull.
vec3 Orbit(vec3 way, bool night) {
	float over = way.y + 0.339;
	vec3 sky = vec3(0.0), ground;
	if (night) {
		float curtain = 0.45 + 0.9 * LookNoise(vec3(way.xz * 7.0, 2.0));
		sky = vec3(0.10, 1.5, 0.62) * Bump((over - 0.07) / 0.065) * curtain + vec3(0.75, 0.10, 0.5) * Bump((over - 0.24) / 0.14) * 0.5 * curtain;
		vec2 map = way.xz / max(-way.y, 0.2);
		float towns = smoothstep(0.62, 0.80, LookNoise(vec3(map * 15.0, 3.0))) * smoothstep(0.35, 0.6, LookNoise(vec3(map * 4.0, 8.0)));
		ground = vec3(0.02, 0.10, 0.17) + vec3(2.6, 1.7, 0.7) * towns;
	} else {
		float cloud = smoothstep(0.42, 0.68, LookFbm(vec3(way.xz / max(-way.y, 0.2) * 3.0, 1.0)));
		ground = mix(vec3(0.12, 0.30, 0.62), vec3(1.15), cloud * 0.8) + vec3(0.3, 0.6, 1.0) * Bump(over / 0.04);
	}
	vec3 seen = mix(ground, sky, smoothstep(-0.02, 0.02, over));
	// The hull fills most of one side, in rings along it.
	float hull = smoothstep(0.30, 0.38, way.z) * smoothstep(-0.62, -0.50, way.y);
	vec2 on = vec2(way.x / max(way.z, 0.2), way.y / max(way.z, 0.2));
	float ribs = smoothstep(0.05, 0.2, abs(fract(on.x * 2.2) - 0.5));
	vec3 plate = vec3(night ? 0.10 : 0.85) * (0.45 + 0.55 * ribs) * (0.7 + 0.6 * LookNoise(vec3(on * 6.0, 4.0)));
	if (night) plate += vec3(4.5, 2.7, 1.0) * Pane(vec2(fract(on.x * 1.1) - 0.5, on.y + 0.35), vec2(0.07, 0.05), 0.03);
	return mix(seen, plate, hull);
}

// The bay of the electronics before a head an arm's length from its wall, as `DerelictSetBays` builds it.
// The wall is toward -Z: a yellow band above the eyes, amber lamps to the left of it and a pale drawer
// under them that comes out. Behind is the tall hall, dim below and warm with girders and lamps above. Its
// blue is kept pale, because gold turns a strong blue into green.
vec3 Bay(vec3 way) {
	float far = 0.60 / max(-way.z, 0.02);
	vec2 at = way.xy * far;
	float soft = 0.02 + 0.03 * far;
	float seams = smoothstep(0.0, soft, abs(fract(at.x / 0.62 + 0.3) - 0.5) * 0.62);
	vec3 wall = vec3(0.46, 0.45, 0.43) * (0.55 + 0.45 * seams) * (0.75 + 0.5 * LookNoise(vec3(at * 5.0, 6.0))) * mix(1.0, 0.35, smoothstep(0.5, 1.6, -at.y));
	wall = mix(wall, vec3(2.3, 1.45, 0.20), Pane(at - vec2(0.75, 0.165), vec2(1.05, 0.065), soft));
	float rows = smoothstep(0.10, 0.26, abs(fract(at.y / 0.075) - 0.5));
	wall = mix(wall, vec3(0.04), Pane(at - vec2(-0.80, 0.31), vec2(0.17, 0.21), soft));
	wall += vec3(6.5, 3.9, 1.1) * Pane(at - vec2(-0.80, 0.31), vec2(0.05, 0.17), soft) * rows;
	// The drawer is nearer than the wall, so it is larger than it would be on it.
	vec2 box = way.xy * 0.42 / max(-way.z, 0.02) - vec2(0.10, -0.36);
	wall = mix(wall, vec3(1.35, 1.32, 1.22), Pane(box, vec2(0.25, 0.15), soft));
	wall = mix(wall, vec3(2.0, 1.1, 0.10), Pane(box + vec2(0.02, 0.03), vec2(0.09, 0.035), soft));
	float round = atan(way.x, max(way.z, 0.02));
	float girder = smoothstep(0.05, 0.12, abs(fract(round * 1.9) - 0.5));
	vec3 hall = mix(vec3(0.42, 0.40, 0.52), vec3(1.15, 0.80, 0.48), smoothstep(-0.25, 0.45, way.y)) * (0.35 + 0.65 * girder);
	hall += vec3(5.0, 4.2, 3.0) * Pane(vec2(fract(round * 1.3 + 0.2) - 0.5, way.y - 0.34), vec2(0.07, 0.03), 0.03);
	return mix(wall, hall, smoothstep(-0.16, -0.06, way.z));
}

// What the gold visor and the glass on the wrist mirror where no ray brings the real room. `way` is
// where the mirrored look goes, in the world. `roomKind` is 0 for any room (a dark floor, a soft horizon
// with shapes on it, two broken rows of lamps on a ceiling), 1 for the passage, 2 and 3 for outside
// by day and by night, 4 for the bay; its axes are `roomX` and `roomZ`. `heldAhead` is the way to a thing held before the
// glass and half its height at a distance of 1: the back of a picture inside, a crate outside.
vec3 PaintedRoom(vec3 way) {
	vec3 roomY = cross(roomZ, roomX);
	vec3 in_ = vec3(dot(way, roomX), dot(way, roomY), dot(way, roomZ));
	vec3 seen;
	if (roomKind > 3.5) {
		seen = Bay(in_);
	} else if (roomKind > 1.5) {
		seen = Orbit(in_, roomKind > 2.5);
	} else if (roomKind > 0.5) {
		seen = vec3(1.0, 0.97, 0.90) * Passage(in_);
	} else {
		float shapes = 0.7 + 0.6 * LookNoise(way * vec3(4.0, 1.5, 4.0) + 2.3);
		float floor_ = mix(0.10, 0.42, smoothstep(-0.8, -0.03, way.y));
		float above = mix(1.05, 0.20, smoothstep(0.0, 0.65, way.y));
		float plain = mix(floor_, above * shapes, smoothstep(-0.07, 0.06, way.y));
		vec2 ceiling = way.xz / max(way.y, 0.12);
		float row = 1.0 - smoothstep(0.03, 0.17, abs(abs(ceiling.x + 0.22) - 0.75));
		float lit = smoothstep(0.10, 0.18, abs(fract(ceiling.y * 0.42 + 0.2) - 0.5));
		seen = vec3(plain + 4.0 * row * lit * smoothstep(0.24, 0.46, way.y));
	}
	float ahead = dot(way, heldAhead.xyz);
	if (heldAhead.w > 0.0 && ahead > 0.1) {
		vec3 off = way / ahead - heldAhead.xyz;
		vec2 at = vec2(dot(off, normalize(cross(roomY, heldAhead.xyz))), dot(off, roomY)) / heldAhead.w;
		vec3 thing = roomKind > 1.5 ? mix(vec3(0.02), vec3(0.62, 0.36, 0.03), Pane(at, vec2(1.0, 0.72), 0.05)) : vec3(1.45, 1.40, 1.26);
		seen = mix(seen, thing, Pane(at, vec2(1.35, 1.0), 0.07));
	}
	// Under the glass is the wearer's own bright chest.
	return mix(seen, vec3(0.34), smoothstep(0.80, 0.94, -in_.y));
}

// The wrist picture, averaged over the pixel: a script's image has no smaller copies of itself. Its
// edges are kept apart, because the picture repeats past them.
vec3 Picture(vec2 at) {
	vec2 right = dFdx(at) / 3.0, down = dFdy(at) / 3.0;
	vec3 sum = vec3(0.0);
	for (int row = -1; row <= 1; row++)
		for (int column = -1; column <= 1; column++)
			sum += texture(screen, clamp(at + right * float(column) + down * float(row), 0.0012, 0.9988)).rgb;
	return sum / 9.0;
}

// 1 on the threads of a row of stitches: `off` it, and `along` it.
float Stitches(float off, float along, float pixel) {
	float wide = max(0.0006, pixel * 0.4);
	return (1.0 - smoothstep(wide * 0.5, wide * 1.5, abs(off))) * smoothstep(0.25, 0.4, abs(fract(along / 0.0026) - 0.5) * 2.0)
		* (1.0 - smoothstep(0.0007, 0.0016, pixel));
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	int kind = int(i.Attributes[0].x + 0.5);
	float fold = i.Attributes[0].y, shade = i.Attributes[0].z, dirt = i.Attributes[0].w;
	vec3 p = i.Attributes[1].xyz;
	// How far off the seams that run along the limb and round it, below 0 on one side of them.
	vec2 seams = vec2(i.Attributes[1].w, i.MeshUV.x);
	// A hard box has half its size in the same three numbers.
	bool boxed = kind != CLOTH && kind != ORANGE && fold > 0.0;
	float bare = boxed ? Bare(p, vec3(seams, fold)) : 0.0;

	// The turn from uncut cloth to the world, from how both change over the screen.
	vec3 clothX = dFdx(p), clothY = dFdy(p), worldX = dFdx(i.WorldPosition), worldY = dFdy(i.WorldPosition);
	vec3 clothOut = cross(clothX, clothY), worldOut = cross(worldX, worldY);
	float pixel = max(length(worldX), length(worldY));
	bool turned = dot(clothOut, clothOut) > 1e-24 && dot(worldOut, worldOut) > 1e-24;
	vec3 lay = turned ? normalize(clothOut) : vec3(0.0, 0.0, 1.0);
	vec3 along = turned ? normalize(clothX) : vec3(1.0, 0.0, 0.0);
	vec3 aside = cross(lay, along);
	vec3 worldAlong = normalize(worldX + vec3(1e-9, 0.0, 0.0));
	vec3 worldLay = turned ? normalize(worldOut) : i.Normal;
	vec3 worldAside = cross(worldLay, worldAlong);

	float broad = LookFbm(p * 6.0 + 4.0);
	float blot = LookFbm(p * 23.0 + 9.0);
	o.Occlusion = shade;
	o.Specular = 1.0;

	bool cloth = kind == CLOTH || kind == ORANGE || kind == GLOVE || kind == STRAP;
	vec3 room = kind == VISOR || kind == SCREEN ? PaintedRoom(reflect(-i.View, i.Normal)) : vec3(0.0);
	float scratched = kind == VISOR || kind == LABEL || kind == RED ? Scratches(p * 1.7) : kind == BLUE || kind == STEEL || kind == COPPER ? Scratches(p * 1.3) : 0.0;
	if (cloth) {
		// A far figure has these bumps smaller than a pixel and goes without them.
		float near = 1.0 - smoothstep(0.003, 0.012, pixel);
		int finger = kind == GLOVE ? NearestFinger(p) : 0;
		// Over 1 it is no fold but the mark of the sleeve that a lens comes close to. Its folds are all in the
		// mesh and get their shade from the lamps: a dark colour in them would be a stain.
		float shaped = fold > 1.5 ? 0.6 : 1.0;
		vec2 slope = vec2(0.0);
		float drawn = pixel;
		if (near > 0.0) {
			float reach = max(pixel * 0.7, 0.00022);
			// At a bent elbow the skin pulls the mesh one way and pushes it together the other. Threads
			// drawn out like that are a smear, so there they go. `wide` over `narrow` is the most and the
			// least that a metre of cloth has become.
			float stepX = max(length(clothX), 1e-9), back = dot(clothY, aside);
			vec3 pullX = worldX / stepX;
			vec3 pullY = (worldY - pullX * dot(clothY, along)) / (abs(back) > 1e-9 ? back : 1e-9);
			float sum = dot(pullX, pullX) + dot(pullY, pullY), area = length(cross(pullX, pullY));
			float wide = 0.5 * (sum + sqrt(max(sum * sum - 4.0 * area * area, 0.0)));
			float thread = pixel * (1.0 + 3.0 * smoothstep(1.35, 2.2, wide / max(area, 1e-6)));
			drawn = thread;
			vec3 sewn = vec3(seams, i.MeshUV.y);
			// Here and a step along each axis. In a loop, as a driver pastes the function in once a call,
			// and it is most of the shader.
			vec3 heights;
			for (int step_ = 0; step_ < 3; step_++) {
				vec3 at = step_ == 0 ? p : p + (step_ == 1 ? along : aside) * reach;
				heights[step_] = ClothHeight(at, abs(lay), kind, finger, sewn, pixel, thread, shaped);
			}
			slope = heights.yz - heights.x;
			slope /= reach;
		}
		float valley = clamp(-fold, 0.0, 1.0), pinch = kind == CLOTH && shaped == 1.0 ? Pinches(p, pixel) : 0.0;
		float stitches = 0.0, rubber = 0.0, hollow = 0.0, sewnIn = 0.0, beside = 0.0;
		if (kind == GLOVE) {
			vec3 q = OnFinger(p, finger);
			pinch = Knuckles(q, finger, pixel) * near;
			vec2 seam = GloveSeam(p, q, finger);
			rubber = GloveRubber(p, q, finger, 0.0004);
			stitches = Stitches(abs(seam.x) - 0.0028, seam.y, pixel) * (1.0 - rubber);
			o.Occlusion *= 1.0 - 0.6 * Bump(seam.x / max(0.0012, pixel * 0.6)) * near;
			// What the hand held is still there: along the seams, in the pleats and on the fingertips.
			float used = 0.75 * Bump(seam.x / 0.004) + smoothstep(0.45, 1.0, q.z / JOINTS[finger].z) * 0.7 + 0.8 * pinch;
			for (int joint = 0; joint < 2; joint++) used += 0.55 * Bump((q.z - JOINTS[finger][joint]) / 0.009);
			dirt = min(dirt + used * (0.35 + 0.8 * blot), 1.0);
		} else if (kind != STRAP) {
			hollow = shaped == 1.0 ? Folds(p) - 0.5 : 0.0;
			// Two pieces of cloth meet: a step up, a groove at its foot, and stitches on the upper one.
			vec2 runs = Laid(p, abs(lay), i.MeshUV.y).yx;
			for (int way = 0; way < 2; way++) {
				float off = seams[way];
				if (abs(off) > 0.02) continue;
				float groove = Bump(off / max(0.0013, pixel * 0.6));
				// From farther off a seam is narrower than a pixel, so its line gets paler, and it comes and
				// goes: a dark line all along looks drawn. The gathers beside it tell the seam. One that runs
				// round the limb cuts straight across a panel, and has its shade alone.
				float kept = min(1.0, 0.0022 / max(pixel, 0.0022)) * smoothstep(0.30, 0.70, LookNoise(p * 19.0 + 40.0));
				if (way == 0) sewnIn = max(sewnIn, groove * kept);
				beside = max(beside, Bump(off / 0.009));
				o.Occlusion *= 1.0 - 0.6 * groove * near * kept;
				stitches = max(stitches, Stitches(off - 0.0042, runs[way], pixel));
				// How the distance grows along the two ways the slope is told in.
				float stepX = max(length(clothX), 1e-7), offY = dFdy(off), offX = dFdx(off);
				vec2 grows = vec2(offX / stepX, 0.0);
				float back = dot(clothY, aside);
				grows.y = abs(back) > 1e-7 ? (offY - grows.x * dot(clothY, along)) / back : 0.0;
				grows /= max(length(grows), 1.0);
				float sunk = (off - 0.0042) / 0.0016;
				slope += grows * (0.6 * Bump(off / 0.0016) + 0.5 * sunk * Bump(sunk)) * step(pixel, 0.004);
			}
		}
		slope = clamp(slope, -0.8, 0.8) * near;
		o.Normal = normalize(i.Normal - worldAlong * slope.x - worldAside * slope.y);

		vec3 colour = kind == ORANGE ? vec3(0.60, 0.085, 0.018) : kind == GLOVE ? vec3(0.47, 0.435, 0.370)
			: kind == STRAP ? vec3(0.19, 0.18, 0.155) : vec3(0.575, 0.555, 0.500);
		// Sun and scrubbing leave cloth uneven, and dirt settles into the folds.
		colour *= 0.86 + 0.26 * broad;
		colour = mix(colour, colour * vec3(0.97, 0.93, 0.84), smoothstep(0.45, 0.75, blot));
		float grime = clamp(dirt * (0.35 + 1.1 * blot) + valley * 0.34 + smoothstep(0.58, 0.8, broad) * 0.26 + beside * (0.10 + 0.35 * blot), 0.0, 1.0);
		grime *= 0.55 + 0.75 * LookNoise(p * 260.0);
		colour = mix(colour, vec3(0.128, 0.116, 0.098), grime * 0.62);
		// Small dark spots of oil.
		colour *= 1.0 - 0.45 * Drops(p * 17.0, blot);
		colour = mix(colour, colour * 0.45 + 0.02, stitches);
		if (kind == CLOTH) {
			// The nap: the same in every way, so that no thread shows from farther off than the weave does.
			colour *= 1.0 + 0.12 * (LookNoise(p * 620.0) - 0.5) * (1.0 - smoothstep(0.0008, 0.002, pixel));
		}
		// Between threads less light comes back. A sheet lit evenly shows its weave by that alone.
		if (kind == CLOTH || kind == GLOVE) {
			float pitch = kind == GLOVE ? 0.0007 : 0.0008;
			float seen = 1.0 - smoothstep(pitch * 0.25, pitch * 0.75, drawn);
			if (seen > 0.0) colour *= 1.0 + 0.17 * seen * (1.0 - rubber) * (Threads(Laid(p, abs(lay), kind == GLOVE ? 0.0 : i.MeshUV.y), pitch) - 0.62);
		}
		if (kind == CLOTH) colour *= 1.0 + 0.15 * Grain(p, i.MeshUV.y, drawn);
		if (kind == GLOVE) colour *= 1.0 + 0.15 * (1.0 - rubber) * GloveGrain(Laid(p, abs(lay), 0.0), drawn);
		colour *= 1.0 - (kind == GLOVE ? 0.60 * (1.0 - rubber) : 0.13) * max(sewnIn, pinch);
		o.Occlusion *= 1.0 - 0.35 * pinch;
		// Dirt keeps to the hollows of the small folds, and less light gets there.
		colour *= 1.0 + 0.36 * hollow;
		o.Occlusion *= (1.0 - 0.42 * valley) * (0.90 + 0.30 * hollow);
		o.Albedo = mix(colour, mix(vec3(0.155, 0.148, 0.132), vec3(0.25, 0.225, 0.185), blot * 0.6), rubber);
		o.Roughness = clamp((kind == GLOVE ? 0.86 : 0.96) - 0.06 * blot + 0.1 * grime - 0.1 * rubber, 0.7, 1.0);
		o.Specular = 0.3;
		// The engine lets every surface mirror a light behind it at a flat angle, as if it were polished,
		// and that draws white wires round cloth. Loose fibres stand up there and look at the eye instead.
		o.Normal = normalize(o.Normal + i.View * max(0.34 - dot(o.Normal, i.View), 0.0));
	} else if (kind == VISOR) {
		// Gold on polycarbonate: a mirror with a few hair scratches and a trace of dust. The gold is
		// deeper than the metal's own, or a grey-blue room turns it olive.
		float hair = scratched;
		float dust = smoothstep(0.5, 0.8, blot) * 0.1 + dirt * 0.4;
		o.Albedo = mix(vec3(1.0, 0.53, 0.11), vec3(0.42, 0.33, 0.21), clamp(dust + hair * 0.5, 0.0, 1.0));
		o.Metalness = 1.0 - dust * 0.5;
		o.Roughness = 0.055 + dust * 0.45 + hair * 0.2;
		// The painted room takes the place of most of the plain ambient light, at the brightness of
		// the scene, so it never glows in the dark. The rim mirrors at a flat angle and goes pale.
		float facing = clamp(dot(i.Normal, i.View), 0.0, 1.0);
		float rim = pow(1.0 - facing, 3.0);
		vec3 around = max(lighting.Ambient.rgb + lighting.OutdoorAmbient.rgb * 0.5 + lighting.Direct.rgb * 0.03, vec3(0.012));
		vec3 seen = room * (1.0 - dust * 1.5) * mix(0.62, 1.0, rim);
		o.Emissive = around * mix(o.Albedo, vec3(1.0, 0.80, 0.50), rim) * (seen + 1.4 * rim) * 2.5 * painted;
		o.Occlusion *= 1.0 - 0.75 * painted;
	} else if (kind == SHELL) {
		// White paint that has worked for years. The deepest dirt lies where vertices say so, at rims
		// and in joins, and thins out over a wide edge. Bare metal is on edges only. All borders on the
		// faces are soft, because hard ones in two tones look like camouflage.
		float rubbed = smoothstep(0.35, 0.65, LookFbm(p * 9.0 + 3.7));
		// A few short faint scratches. Long ones look drawn on a shell this smooth.
		float scratch = Hairs(p, lay, vec3(0.80, 0.42, 0.43), vec3(-0.53, 0.82, 0.19), 55.0, 0.045, 0.10, pixel);
		float join = smoothstep(0.32, 0.88, dirt + 0.45 * (blot - 0.5));
		// Two halves of a round shell meet in a groove, with dirt beside it.
		float groove = 0.0;
		if (!boxed) {
			groove = Bump(seams.x / max(0.0011, pixel * 0.6)) * min(1.0, 0.0022 / max(pixel, 0.0022));
			join = max(join, (0.25 + 0.5 * blot) * Bump(seams.x / 0.007));
			o.Occlusion *= 1.0 - 0.6 * groove;
		}
		float ran = smoothstep(0.55, 0.95, LookNoise(vec3(p.x * 85.0, p.y * 5.0, p.z * 85.0) + 4.4)) * (0.3 + 0.7 * join);
		// Years of gloves and lockers. A soft grey film lies where hands do not wipe it off, darker toward the
		// edges of a box, with a few smears across the faces.
		float edge = boxed ? FromEdge(p, vec3(seams, fold)) : 0.03;
		float film = smoothstep(0.36, 0.66, LookFbm(p * vec3(7.0, 4.5, 7.0) + 1.7));
		float rim = exp(-max(edge, 0.0) * 75.0) * (0.35 + 0.9 * blot);
		float smear = smoothstep(0.50, 0.74, LookFbm(p * vec3(12.0, 34.0, 26.0) + 2.2)) * smoothstep(0.38, 0.60, broad);
		float grime = clamp(0.12 * dirt + 0.40 * film + 0.44 * rim * float(boxed) + 0.38 * smear + 0.30 * ran + 0.85 * join, 0.0, 1.0);
		vec3 paint = mix(vec3(0.57, 0.555, 0.505), vec3(0.135, 0.122, 0.102), grime * 0.62);
		// Paint in the sun turns yellow, unevenly.
		paint *= mix(vec3(1.0), vec3(1.0, 0.95, 0.83), 0.45 * smoothstep(0.25, 0.8, LookFbm(p * 4.0 + 8.2)));
		// Knocks took off chips of paint a few millimetres wide, most of them near an edge. Under it is
		// grey primer, and metal in the middle of a deep one. A wide rounded edge has no place that is near
		// the corner of its box, so there the way it faces tells: half to one side and half to the next.
		vec3 faces = abs(along * dot(i.Normal, worldAlong) + aside * dot(i.Normal, worldAside) + lay * dot(i.Normal, worldLay));
		float second = faces.x + faces.y + faces.z - max(faces.x, max(faces.y, faces.z)) - min(faces.x, min(faces.y, faces.z));
		float ridge = boxed ? smoothstep(0.25, 0.65, second) : 0.0;
		float seenChip = 1.0 - smoothstep(0.0026, 0.0060, pixel);
		float knocked = smoothstep(0.52, 0.72, LookFbm(p * 15.0 + 6.1)) * (boxed ? 1.4 * max(exp(-max(edge, 0.0) * 75.0), ridge) + 0.10 : 0.30);
		float deep = LookNoise(p * 210.0) * 0.55 + LookNoise(p * 95.0 + 3.0) * 0.45 - 0.82 + 0.26 * knocked;
		float chip = smoothstep(0.0, 0.06, deep) * seenChip * step(0.04, knocked);
		bare = max(bare, smoothstep(0.09, 0.16, deep) * ridge * seenChip);
		paint *= (1.0 - 0.28 * scratch) * (1.0 - 0.65 * groove);
		paint = mix(paint, vec3(0.20, 0.195, 0.185), chip * 0.8);
		// What is still seen from three metres off, where a pixel is wider than a chip and the sun bleaches a
		// soft film away. Dust thickens toward the edges of a box and thins out over its faces with no outline,
		// because patches with one look like camouflage. Scuffs come in groups. The rounded edges of a box have
		// lost their paint in lengths.
		float mottled = LookFbm(p * 62.0 + 5.5), region = LookFbm(p * 4.5 + 11.3);
		float dusted = smoothstep(0.24, 0.82, region + 0.42 * (mottled - 0.5) + (boxed ? 0.42 * exp(-max(edge, 0.0) * 32.0) : 0.0));
		float scuffed = smoothstep(0.47, 0.72, LookFbm(p * vec3(30.0, 46.0, 38.0) + 2.6)) * smoothstep(0.46, 0.64, LookFbm(p * 7.5 + 21.0)) * smoothstep(0.30, 0.62, mottled);
		float lost = boxed ? max(ridge, exp(-max(edge, 0.0) * 130.0)) * smoothstep(0.45, 0.58, LookFbm(p * 33.0 + 14.0) + 0.25 * (mottled - 0.5)) : 0.0;
		paint = mix(paint, vec3(0.165, 0.151, 0.125), 0.74 * dusted);
		paint = mix(paint, vec3(0.140, 0.134, 0.120), 0.60 * scuffed);
		paint = mix(paint, vec3(0.070, 0.068, 0.064), 0.90 * lost);
		o.Albedo = mix(paint, vec3(0.23, 0.225, 0.21), bare * 0.85);
		o.Metalness = 0.7 * bare;
		o.Roughness = clamp(mix(0.22 + 0.20 * rubbed + 0.25 * grime + 0.12 * scratch + 0.2 * chip + 0.42 * dusted + 0.20 * scuffed, 0.40, bare), 0.2, 0.9);
		o.Normal = normalize(i.Normal + (LookHash3(floor(p * 1400.0)) - 0.5) * 0.02 * (1.0 - smoothstep(0.0004, 0.001, pixel)));
	} else if (kind == BLUE || kind == STEEL || kind == COPPER) {
		float worn = clamp(scratched * 0.9 + smoothstep(0.62, 0.72, LookFbm(p * 70.0)) * 0.55 + dirt * 0.3, 0.0, 1.0);
		vec3 finish = kind == BLUE ? vec3(0.030, 0.105, 0.40) : kind == COPPER ? vec3(0.72, 0.35, 0.15) : vec3(0.44, 0.43, 0.41);
		// The flat of a plate is dull and dark with handling, its edges are polished by it.
		if (boxed && kind == STEEL) finish *= 0.62 + 0.3 * blot;
		o.Albedo = mix(finish, kind == BLUE ? vec3(0.42, 0.43, 0.45) : vec3(0.16, 0.14, 0.12), worn * 0.7);
		o.Albedo = mix(o.Albedo, vec3(0.58, 0.57, 0.54), bare * 0.8);
		o.Metalness = 0.95;
		o.Roughness = mix((kind == BLUE ? 0.30 : 0.36) + 0.22 * blot + 0.1 * worn, 0.24, bare);
	} else if (kind == SCREEN) {
		// The chest pack and the lamps ask two heights further down and always get the first page.
		// `UV` has lost its whole numbers by now, `MeshUV` has them.
		vec2 at = i.MeshUV;
		at = at.y > 1.5 ? vec2(at.x * 0.5, at.y - 2.0) : vec2(clamp(at.x, 0.002, 0.998) * 0.5 + 0.5 * page, at.y);
		at.y *= PAGES;
		float line = 0.93 + 0.07 * sin(i.MeshUV.y * 900.0);
		// Glass over it: the smear of a glove, and a weak picture of the room that is strong only at
		// a flat angle. Traced light brings the real one.
		float smear = smoothstep(0.42, 0.7, LookFbm(vec3(i.MeshUV * vec2(5.0, 3.0) + i.MeshUV.yx * 2.0, 1.7)));
		float flat_ = pow(1.0 - clamp(dot(i.Normal, i.View), 0.0, 1.0), 5.0);
		vec3 around = max(lighting.Ambient.rgb + lighting.OutdoorAmbient.rgb * 0.5 + lighting.Direct.rgb * 0.03, vec3(0.012));
		vec3 seen = room * (0.05 + 0.95 * flat_);
		o.Albedo = vec3(0.012, 0.016, 0.018) + 0.02 * smear;
		o.Roughness = 0.07 + 0.22 * smear;
		// The window of the room lies on the wrist's glass as one soft slanted patch in its corner.
		vec2 corner = vec2(i.MeshUV.x - 0.87 + 0.30 * (i.MeshUV.y - 0.25), i.MeshUV.y - 0.25);
		float window = i.MeshUV.y > 1.5 ? 0.0 : Pane(corner, vec2(0.085, 0.21), 0.05) * (0.55 + 0.45 * smoothstep(0.006, 0.03, abs(corner.x + 0.02)));
		o.Emissive = Picture(at) * 1.3 * line + vec3(0.044, 0.050, 0.055) * window * (1.0 - 0.6 * smear) + around * seen * (1.0 - 0.5 * smear) * painted;
	} else if (kind == LABEL || kind == RED) {
		float worn = scratched * 0.6;
		float ink = kind == LABEL ? Picture(i.MeshUV).r * (0.75 + 0.25 * blot) : 0.0;
		vec3 paint = kind == RED || p.z > 0.5 ? vec3(0.42, 0.035, 0.018) : vec3(0.035, 0.034, 0.032);
		o.Albedo = mix(mix(paint, vec3(0.20, 0.17, 0.13), 0.12 * blot + worn), vec3(0.66, 0.62, 0.52), ink);
		o.Albedo = mix(o.Albedo, vec3(0.24, 0.22, 0.20), bare * 0.8);
		o.Roughness = 0.45 + 0.2 * blot;
	} else if (kind == LAMP) {
		o.Albedo = vec3(0.7, 0.72, 0.75);
		o.Roughness = 0.12;
		o.Metalness = 0.4;
		o.Emissive = vec3(1.0, 0.93, 0.82) * torch;
	} else {
		// Rubber and black plastic, greyed by dust.
		float grain = LookNoise(p * 700.0) - 0.5;
		float dusty = clamp(smoothstep(0.4, 0.8, blot) * 0.5 + dirt * 0.5, 0.0, 1.0);
		o.Albedo = mix(kind == RUBBER ? vec3(0.062, 0.062, 0.064) : vec3(0.022, 0.023, 0.025), vec3(0.20, 0.18, 0.15), dusty * 0.4);
		o.Roughness = (kind == RUBBER ? 0.68 : 0.42) + 0.2 * dusty + grain * 0.08;
		// Under the boot. The tread of the lugs is ground grey by floors, their edges are worn round and
		// lighter, and what was walked in stays between them.
		if (kind == RUBBER && p.y < 0.0125 && abs(abs(p.x) - @ANKLE@) < 0.08 && abs(p.z + 0.064) < 0.18) {
			float ground = smoothstep(0.35, 0.75, blot) * 0.6 + 0.4 * LookNoise(p * vec3(90.0, 1.0, 320.0));
			float tread = 1.0 - smoothstep(0.0002, 0.0007, p.y);
			float edge = smoothstep(0.0001, 0.0006, p.y) * (1.0 - smoothstep(0.0015, 0.0038, p.y)) * smoothstep(0.25, 0.6, LookNoise(p * 160.0) + 0.3 * ground);
			float silt = smoothstep(0.0045, 0.0100, p.y) * (0.5 + 0.5 * broad);
			vec3 worn = mix(vec3(0.050), vec3(0.150, 0.135, 0.112), ground);
			o.Albedo = mix(vec3(0.034), worn, tread);
			o.Albedo = mix(o.Albedo, vec3(0.205, 0.190, 0.165), 0.8 * edge);
			o.Albedo = mix(o.Albedo, vec3(0.052, 0.042, 0.031), silt);
			o.Roughness = 0.84 - 0.22 * tread * ground - 0.12 * edge;
		}
		// The black of a housing is a coat on metal, and its edges have lost it.
		if (kind == PLASTIC) {
			o.Albedo = mix(o.Albedo, vec3(0.24, 0.235, 0.22), bare);
			o.Metalness = 0.45 * bare;
			o.Roughness = mix(o.Roughness, 0.30, bare);
		}
		o.Specular = 0.8;
	}
	// As on cloth above: the small rounded edges of keys and fittings would each carry a white wire.
	if (kind == STEEL || kind == PLASTIC || kind == RUBBER || kind == RED || kind == LABEL)
		o.Normal = normalize(o.Normal + i.View * max(0.30 - dot(o.Normal, i.View), 0.0));
}
]]

-- The shader with the numbers of the hand and of the picture written in.
function Suit.Source(): string
	local function List(of: (Rig.Finger) -> { number }): string
		local items = {}
		for _, finger in Rig.FINGERS do
			local numbers = {}
			for _, number in of(finger) do
				table.insert(numbers, string.format("%.6f", number))
			end
			table.insert(items, if #numbers == 3 then `vec3({table.concat(numbers, ", ")})` else numbers[1])
		end
		return table.concat(items, ", ")
	end
	local function Three(value: Vector3): { number }
		return { value.X, value.Y, value.Z }
	end
	local values: { [string]: string } = {
		PAGES = string.format("%.6f", Suit.PAGES),
		THUMB = string.format("%.6f", Suit.THUMB_PAD),
		ANKLE = string.format("%.6f", Rig.Built[Rig.Index.RightFoot].X),
		FINGER = List(function(finger)
			return Three(finger.Base.Position)
		end),
		ACROSS = List(function(finger)
			return Three(finger.Base.RightVector)
		end),
		UPWARD = List(function(finger)
			return Three(finger.Base.UpVector)
		end),
		JOINTS = List(function(finger)
			local lengths = finger.Lengths
			return { lengths[1], lengths[1] + lengths[2], lengths[1] + lengths[2] + lengths[3] }
		end),
		PAD = List(function(finger)
			return { finger.Radii[1] * Suit.PAD_WIDTH / 2 }
		end),
	}
	return (SOURCE:gsub("@(%u+)@", values))
end

local ready = false

-- Puts the shader in the world, and a material that nothing wears. The engine then makes the
-- shader ready behind the picture. It takes a graphics driver that has never seen it seconds,
-- and one that a part already wears is waited for.
function Suit.Ready()
	if ready then
		return
	end
	ready = true
	local home = game:GetService("ReplicatedStorage")
	local shader = Instance.new("ShaderScript")
	shader.Name = Suit.NAME
	shader.Source = Suit.Source()
	shader.Parent = home
	Suit.Material(home)
end

-- Answers with a material that uses the shader, under what is to wear it.
function Suit.Material(parent: Instance): Material
	Suit.Ready()
	local material = Instance.new("Material")
	material.Name = "Suit"
	material.Shader = Suit.NAME
	material.Parent = parent
	return material
end

return Suit
