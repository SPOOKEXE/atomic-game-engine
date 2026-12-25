--!strict
-- The water that the tyres tear to mist, as one body of air and not as pictures of it: from each tyre a stream of soft clouds
-- along that tyre's own way over the road, and between them the wake that the car drags behind its tail. A pixel sees how much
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
// How uneven it is, and its two swells, each drawn out along its flight: metres long and wide.
const float UNEVEN = 1.5;
const vec2 LARGE = vec2(2.6, 0.87), SMALL = vec2(0.70, 0.23);
// The most that what lies behind is blurred, in pixels.
const float BLURS = 2.6;
// Metres from the eye in which there is none, and in which it comes in.
const vec2 CLEAR = vec2(1.2, 2.8);

// A tyre's stream, cloud by cloud: metres downstream, half length, half height, half width, height of its middle, and how much
// it dims in a metre.
const int STREAM = 5;
const float DOWN[5] = float[](0.55, 0.95, 1.60, 2.80, 4.70);
const vec3 HALF[5] = vec3[](vec3(0.17, 0.13, 0.13), vec3(0.32, 0.21, 0.20), vec3(0.58, 0.31, 0.33), vec3(1.05, 0.46, 0.50), vec3(1.55, 0.55, 0.72));
const float HIGH[5] = float[](0.13, 0.18, 0.25, 0.32, 0.36);
const float DIMS[5] = float[](2.7, 1.55, 0.70, 0.28, 0.10);
// The wake behind the tail, from wheel to wheel.
const int WAKE = 4;
const float WAKE_DOWN[4] = float[](0.60, 1.40, 2.70, 4.60);
const vec3 WAKE_HALF[4] = vec3[](vec3(0.36, 0.19, 0.60), vec3(0.68, 0.30, 0.70), vec3(1.10, 0.42, 0.88), vec3(1.60, 0.55, 1.10));
const float WAKE_HIGH[4] = float[](0.13, 0.22, 0.31, 0.36);
const float WAKE_DIMS[4] = float[](0.85, 0.55, 0.27, 0.09);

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
float met = 0.0, light = 0.0;

// One cloud, thickest in its middle and thinning out for ever: how much of it lies before the thing behind it.
void Meet(vec3 middle, vec3 half_, float dims) {
	dims *= 1.0 - smoothstep(rear.w, rear.w + 1.5, middle.x);
	if (dims <= 0.0) return;
	vec3 o = (from - middle) / half_, d = way / half_;
	float across = dot(d, d), nearest = -dot(o, d) / across;
	float off = dot(o, o) - nearest * nearest * across;
	if (off > 14.0) return;
	float narrow = sqrt(across);
	// The share of the bell between where the mist may begin and the thing behind.
	float share = 0.5 * (tanh(0.85 * (ends - nearest) * narrow) - tanh(0.85 * (CLEAR.x - nearest) * narrow));
	if (share <= 0.0) return;
	// How uneven it is there: the same swell for all clouds round one place, so that they stay one body.
	vec3 at = from + way * clamp(nearest, CLEAR.x, ends);
	vec2 q = vec2(at.x - axle.w + 0.7 * at.y, at.z + 0.45 * at.y);
	float swell = 0.6 * Noise(q / LARGE) + 0.4 * Noise(q / SMALL + 9.1) - 0.5;
	float here = dims * exp(-0.5 * off) * 2.5066 / narrow * share * max(1.0 + UNEVEN * swell, 0.1);
	here *= smoothstep(CLEAR.x, CLEAR.y, nearest + 0.5 / narrow);
	met += here;
	light += here * clamp(0.25 + 1.3 * at.y + 0.5 * swell, 0.0, 1.0);
}

// `tyre` is how far downstream it stands, how far to the left, and how much it throws.
void Stream(vec3 tyre, float own) {
	if (tyre.z < 0.01) return;
	for (int k = 0; k < STREAM; ++k) {
		float down = DOWN[k], s = tyre.x + down;
		Meet(vec3(s, HIGH[k] * rear.z, tyre.y + own * 0.10 * down + 0.5 * eye.w * s * s), HALF[k] * vec3(1.0, rear.z, 1.0), DIMS[k] * tyre.z * THICK);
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
	Stream(vec3(side * HALF_TRACK - back * BASE, course.z), 1.0);
	Stream(vec3(-side * HALF_TRACK - back * BASE, course.w), -1.0);
	Stream(vec3(side * HALF_TRACK, rear.x), 1.0);
	Stream(vec3(-side * HALF_TRACK, rear.y), -1.0);
	vec3 tail = vec3(back * TAIL, 0.5 * (rear.x + rear.y));
	if (tail.z > 0.01) for (int k = 0; k < WAKE; ++k) {
		float s = tail.x + WAKE_DOWN[k];
		Meet(vec3(s, WAKE_HIGH[k] * rear.z, tail.y + 0.5 * eye.w * s * s), WAKE_HALF[k] * vec3(1.0, rear.z, 1.0), WAKE_DIMS[k] * tail.z * THICK);
	}
	if (met < 0.004) return vec4(0.0);

	float covers = 1.0 - exp(-met);
	vec3 mist = mix(SHADED, LIT, light / met) * mix(1.0, 0.85, covers);
	// Sharpness goes with the light that is scattered on its way.
	vec3 behind = Colour(i.UV).rgb;
	float blur = BLURS * smoothstep(0.08, 1.1, met);
	if (blur > 0.3) {
		vec2 a = vec2(0.92, 0.38) * blur * lighting.Target.zw, b = vec2(-0.38, 0.92) * blur * lighting.Target.zw;
		behind = 0.2 * behind + 0.2 * (Colour(i.UV + a).rgb + Colour(i.UV - a).rgb + Colour(i.UV + b).rgb + Colour(i.UV - b).rgb);
		return vec4(mix(behind, mist, covers), 1.0);
	}
	return vec4(mist, covers);
}
]]

-- Metres from the car's middle to its tail.
local TAIL = 2.0

return (string.gsub(SOURCE, "%u+_HERE", {
	TRACK_HERE = string.format("%.4f", Vehicle.Track / 2),
	BASE_HERE = string.format("%.4f", Vehicle.WheelBase),
	TAIL_HERE = string.format("%.4f", TAIL - Vehicle.WheelBase / 2),
}))
