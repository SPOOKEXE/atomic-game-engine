--!strict
-- The glass of the left door mirror as the driver sees it. The body's own glass faces straight back, so from the seat it
-- shows nothing but the asphalt beside the car. This one lies a millimetre before it and is set for the driver's eye, as he
-- would have set it, and is slightly domed. `Mirror.new(folder, settle)`, then `Step` once a tick and `Draw` once a frame.
--
-- No second view of the world is drawn. The shader follows each pixel's ray back from the glass to the car's flank, the road
-- with its lines, three rows of trees or the sky. Where the road goes behind the car and how high the wood stands there is
-- read from the road itself, so the picture agrees with the drive.

local Builder = require(script.Parent.Builder)
local Types = require(script.Parent.Parent.RallyShared.Types)
local Woods = require(script.Parent.Parent.RallyBody.Woods)

local Mirror = {}
Mirror.__index = Mirror

-- The middle of the glass and its half size, from the mirror in RallyBody/Fittings.luau. `Stack` there puts the glass 4 mm
-- under its frame's lip, and this one lies between the two.
local AT = Vector3.new(-0.858, 1.005, -0.4605)
local HALF = Vector2.new(0.0785, 0.0502)
local ROUND = 0.026
-- Where the ray from the middle of the glass goes, in the car's space: back, a little outwards, so that the car's flank
-- lies along the inner edge and the horizon near the middle.
local LOOKS = Vector3.new(-0.135, 0.005, 1).Unit
-- The eye it is set for, as in RallyDrive/Cameras.luau.
local EYE = Vector3.new(-0.385, 1.14, 0.135)
-- Metres behind the car at which the road's course is read.
local NEAR, FAR = 25, 60
-- The upscaler builds a thing that lies still out of the last 32 pictures, half a second, in which the wood behind the car goes
-- by and leaves one brown. What is drawn over the solid picture and changes it, it builds out of three. So the glass counts as a
-- trace clear, though it lets nothing through; the body's own pale glass behind it is what it changes.
local CLEAR = 0.01
-- Trees are told apart by the metre of the road they stand at, which starts anew here to stay exact.
local WRAP = 3120
-- The share of the car's pace at which the wood goes by in the glass. A still glass has no motion the upscaler could follow, so
-- it lays the last few pictures over each other, and at the full pace trunks and crowns close to the car melt into one brown.
local PACE = 0.3

local SOURCE = [[
#pragma parameter vec4 road = 3, 0, 0, 0
#pragma parameter vec4 wood = 1, 1, 1, 0
#pragma parameter float gap = 1
// Metres along the road at which the wood is drawn.
#pragma parameter float passed = 0
// The drive's seconds, and how the glass shakes in its housing, in radians across and up.
#pragma parameter vec3 wet = 0, 0, 0
const vec3 AT = vec3(%.4f, %.4f, %.4f), SET = vec3(%.5f, %.5f, %.5f);
const vec2 HALF = vec2(%.4f, %.4f);
const float ROUND = %.4f, WRAP = %.1f;
const float DOME = 1.15; // metres, the radius of the glass
const vec3 SKY = vec3(0.60, 0.65, 0.68);
const float GAIN = 0.62; // a mirror takes some of the light, and its wet film some more
// The haze of the day, as RallyWeather/Day.luau has it: metres to where it begins, and metres that leave 1/e of the view.
const float HAZE_START = 60.0, HAZE_WAY = 107.0;
// Seconds the shutter is open: what rushes past close to the car is drawn out by this much of its way.
const float OPEN = 0.010;
// How much light the wood gives, and how far apart its lit and its dark places lie.
const float WOOD = 1.6, DEPTH = 1.0;
const vec3 MIST = vec3(0.044, 0.051, 0.047); // what lies between the trunks deep in the wood
// How much of the sky the wet road shows where the wood would stand in its mirror: its grain spreads what it mirrors upwards.
const float SHINE = 0.13;
const float PLUME = 1.6; // how thick the car's own spray is at full speed

void Vertex(inout VertexInput v) { PassObjectSpace(v); }
vec3 Light(SurfaceOutput s, LightSample l) { return vec3(0.0); }

vec3 TurnBack(vec4 q, vec3 v) {
	vec3 t = 2.0 * cross(-q.xyz, v);
	return v + q.w * t + cross(-q.xyz, t);
}
vec4 Hash(vec2 p) {
	vec4 q = fract(vec4(p.xyx, p.y) * vec4(0.1031, 0.1030, 0.0973, 0.1099));
	q += dot(q, q.wzxy + 33.33);
	return fract((q.xxyz + q.yzzw) * q.zywx);
}
float Noise(vec2 p) {
	vec2 c = floor(p), f = p - c;
	f = f * f * (3.0 - 2.0 * f);
	return mix(mix(Hash(c).x, Hash(c + vec2(1, 0)).x, f.x), mix(Hash(c + vec2(0, 1)).x, Hash(c + vec2(1, 1)).x, f.x), f.y);
}
// Metres back to where a ray that leaves the road's middle by `leaves` a metre is `off` metres aside; `bend` turns the road
// to that side.
float Meets(float off, float leaves, float bend) {
	float root = leaves * leaves + 4.0 * bend * off;
	if (root < 0.0) return 400.0;
	float down = leaves + sqrt(root);
	return down > 1e-3 ? clamp(2.0 * off / down, 0.5, 400.0) : 400.0;
}
// The share of a pixel `pixel` metres wide that a line `wide` metres across covers.
float Line(float off, float wide, float pixel) {
	return clamp((0.5 * (wide + pixel) - abs(off)) / pixel, 0.0, 1.0) * min(1.0, wide / pixel);
}

// What the haze leaves of a colour `far` metres away.
vec3 Hazed(vec3 colour, float far) { return mix(SKY * 0.74, colour, exp(-max(far - HAZE_START, 0.0) / HAZE_WAY)); }

// One row of trees `off` metres from the road's middle, laid over `seen`; `mist` is what stands before it.
vec3 Row(vec3 seen, float off, float seed, float mist, float c0, float leaves, float up, float height, float spread) {
	float right = Meets(off - c0, leaves, -road.z), left = Meets(off + c0, -leaves, road.z);
	bool onRight = right < left;
	float s = min(right, left), far = s * sqrt(1.0 + leaves * leaves);
	float h = height + up * s, stand = onRight ? wood.y : wood.x;
	if (s > 390.0 || h < -0.5 || h > 20.0 * stand + 1.0) return seen;
	float across = abs(leaves - 2.0 * road.z * s), graze = across / sqrt(1.0 + across * across);
	float pixel = max(far * spread, 0.03), drawn = 0.7 * pixel + 0.5 * OPEN * wood.w * graze, fine = smoothstep(0.7, 0.15, pixel);
	// Looking along the road many trees stand behind each other and only a few are seen. So of the far ones every second is left
	// out, again and again, and the rest keep their shape, their size and their place however far away they are.
	const float CELL = 2.6;
	float thins = clamp(log2(1.8 / (CELL * graze)), 0.0, 4.0), level = floor(thins), step_ = exp2(level), going = 1.0 - smoothstep(0.3, 0.95, thins - level);
	float at = (passed - wood.z * s) / CELL, k = floor(at / step_), side = onRight ? 0.0 : 57.0;
	float cover = 0.0;
	vec3 colour = vec3(0.0);
	for (int j = -1; j <= 1; ++j) {
		float cell = mod((k + float(j)) * step_, WRAP / CELL), stays = mod(k + float(j), 2.0) > 0.5 && level < 4.0 ? going : 1.0;
		vec4 own = Hash(vec2(cell, seed + side)), more = Hash(vec2(cell + 3.7, seed + side));
		float tall = mix(9.0, 19.0, own.y) * stand * mix(0.6, 1.0, stays), share = h / tall;
		float aside = (at - (k + float(j)) * step_ - own.x) * CELL * graze, x = abs(aside);
		// Most are spruces with boughs down to the ground, some stand on a bare trunk, and some are birches on a pale one.
		bool leafy = more.x > 0.84, bare = more.x > 0.32;
		float foot = leafy ? 0.30 : bare ? 0.30 : 0.05, crown = clamp((share - foot) / (1.0 - foot), 0.0, 1.0);
		// Boughs hang, so their tiers are steeper the further out.
		float tier = fract((h + 0.8 * x) * (0.65 + 0.4 * own.z) + own.w), torn = (Noise(vec2(aside * 3.0 + own.w * 40.0, h * 2.4)) - 0.5) * fine;
		float reach = leafy ? mix(1.3, 2.1, own.z) * sqrt(max(4.0 * crown * (1.0 - crown), 0.0)) * (0.9 + 0.8 * torn)
			: mix(1.25, 2.1, own.z) * pow(1.0 - crown, 0.8) * smoothstep(0.0, 0.10, crown) * mix(0.85, 0.70 + 0.35 * (1.0 - tier) + 0.7 * torn, fine);
		reach *= stays;
		float covers = smoothstep(reach + drawn, reach - drawn, x) * smoothstep(0.0, 0.1 + drawn, reach) * smoothstep(0.0, 0.5 * pixel, tall - h);
		float stem = Line(aside, leafy ? 0.22 : 0.26, drawn) * smoothstep(0.8, 0.6, share) * stays;
		// Light comes from above: the ends of the boughs have it, the inside and the foot are nearly black.
		float lit = (0.75 + 0.6 * share) * mix(1.0, 0.55 + 0.9 * tier + 1.8 * torn, fine) * mix(0.55, 1.25, smoothstep(0.0, 1.0, x / max(reach, 0.1)));
		lit = mix(1.0, lit * mix(0.5, 1.6, more.z), DEPTH);
		vec3 leaf = leafy ? mix(vec3(0.034, 0.034, 0.019), vec3(0.024, 0.032, 0.020), more.y) : mix(vec3(0.016, 0.022, 0.018), vec3(0.022, 0.027, 0.019), more.y);
		vec3 bark = leafy ? vec3(0.135, 0.137, 0.128) : vec3(0.030, 0.029, 0.027);
		float both = max(covers, stem);
		colour = mix(colour, mix(mix(bark, leaf * lit * WOOD, covers), MIST, mist), both);
		cover = max(cover, both);
	}
	// Undergrowth closes the wood at its foot.
	float bush = smoothstep(0.5 + 1.2 * Noise(vec2(at * 1.7, seed)) + pixel, 0.3, h);
	colour = mix(colour, mix(vec3(0.020, 0.025, 0.012), vec3(0.036, 0.034, 0.017), Noise(vec2(at * 1.9, 4.0))) * (0.5 + 0.8 * Noise(vec2(at * 5.0, h * 3.0))), bush);
	cover = max(cover, bush);
	return mix(seen, Hazed(colour, far), cover * smoothstep(390.0, 300.0, s));
}

// What lies behind the car in the direction `way` from `m` on the glass. `spread` is the width of a pixel in radians.
vec3 Behind(vec3 m, vec3 way, float spread) {
	float speed = wood.w;
	way.z = max(way.z, 0.05);
	float leaves = way.x / way.z - road.y, up = way.y / way.z, c0 = m.x - road.x;
	vec3 seen = SKY * (0.86 + 0.45 * smoothstep(0.0, 0.5, up) + 0.10 * (Noise(vec2(leaves * 5.0, up * 9.0)) - 0.5));
	// Behind the rows the wood is closed, with an uneven top. Low down pale mist stands between its dark trunks, as in the real one.
	float right = Meets(23.0 - c0, leaves, -road.z), left = Meets(23.0 + c0, -leaves, road.z), s = min(right, left), far = s * sqrt(1.0 + leaves * leaves);
	float place = passed - wood.z * s, h = m.y + up * s, stand = right < left ? wood.y : wood.x;
	float top = (7.5 + 6.0 * Noise(vec2(place * 0.11, 2.0)) + 4.0 * Noise(vec2(place * 0.31, 8.0))) * stand;
	float trunks = smoothstep(0.48, 0.60, Noise(vec2(place * 1.5, h * 0.03))) * smoothstep(1.0, 0.2, far * spread);
	vec3 deep = mix(mix(MIST * (0.45 + 1.0 * Noise(vec2(place * 0.8, h * 1.3))), vec3(0.020, 0.027, 0.021), smoothstep(1.0, 8.0, h / max(stand, 0.2))), vec3(0.012, 0.014, 0.012), 0.8 * trunks) * WOOD;
	seen = mix(seen, Hazed(deep, far), smoothstep(0.5, -0.5, (h - top) / max(0.6, 2.0 * far * spread)) * smoothstep(400.0, 300.0, s));
	seen = Row(seen, 18.5, 3.0, 0.35, c0, leaves, up, m.y, spread);
	seen = Row(seen, 15.0, 2.0, 0.15, c0, leaves, up, m.y, spread);
	seen = Row(seen, 12.0, 1.0, 0.0, c0, leaves, up, m.y, spread);
	if (up < -0.002) {
		float g = -m.y / up;
		s = min(Meets(12.0 - c0, leaves, -road.z), Meets(12.0 + c0, -leaves, road.z));
		if (g < s) {
			float q = c0 + leaves * g - road.z * g * g, along = road.w - wood.z * g, wide = g * spread, aside = abs(q);
			// Along the road a pixel covers far more than across it, and the drive draws it out further.
			float drawn = max(g * wide / m.y, 0.012 * speed);
			// Where a line runs across the picture a pixel looks along the road and so covers more of its width.
			float slant = length(vec2(wide, (leaves - 2.0 * road.z * g) * g * wide / m.y));
			float mottle = Noise(vec2(q * 1.7, along * 0.22)), streak = Noise(vec2(q * 7.0, along * 0.9)), grit = mix(0.5, Noise(vec2(q * 30.0, along * 6.0)), smoothstep(0.4, 0.1, drawn));
			// Wet tar: what stands behind it is mirrored upside down, broken by the grain. The wood's shade lies at both sides.
			float steep = -way.y / length(way), shine = 0.03 + 0.97 * pow(1.0 - steep, 5.0);
			float wall = 12.0 * (q > 0.0 ? wood.y : wood.x) / max(s * sqrt(1.0 + leaves * leaves), 6.0);
			float open = smoothstep(wall - 0.12, wall + 0.12, -up * (1.0 + 0.5 * (mottle - 0.5)) + 0.04 * (streak - 0.5));
			vec3 mirror = mix(vec3(0.030, 0.036, 0.028), SKY * 0.95, max(open, SHINE));
			float wet = 0.55 + 0.45 * smoothstep(0.35, 0.65, mottle * 0.6 + streak * 0.4);
			wet = max(wet, smoothstep(0.5, 0.2, abs(abs(aside - 3.3) - 0.8)));
			vec3 tar = vec3(0.040, 0.041, 0.042) * (0.6 + 0.5 * mottle + 0.3 * grit) + mirror * (0.10 + 0.75 * shine) * wet;
			float paint = max(Line(aside - 0.16, 0.12, slant), Line(aside - 6.62, 0.16, slant));
			float dash = smoothstep(0.0, 0.1 + drawn, 1.5 - abs(mod(along, 12.0) - 6.0));
			paint = max(paint, Line(aside - 3.3, 0.12, slant) * mix(dash, 0.25, smoothstep(3.0, 9.0, drawn)));
			tar = mix(tar, SKY * 0.62, paint * (0.75 + 0.25 * streak));
			vec3 verge = mix(vec3(0.044, 0.041, 0.030), vec3(0.028, 0.035, 0.016), smoothstep(7.6, 9.2, aside + mottle)) * (0.45 + 0.7 * streak + 0.5 * grit);
			vec3 ground = mix(tar, verge, smoothstep(6.95 - wide, 7.25 + wide, aside + 0.5 * (streak - 0.5)));
			seen = Hazed(ground, g * sqrt(1.0 + leaves * leaves));
		}
	}
	// The spray of the wheels hangs over the car's own way, low, wider and thinner the further behind.
	float thick = 0.0;
	for (int j = 0; j < 4; ++j) {
		float z = 4.0 * exp2(0.75 * float(j)), x = m.x + way.x / way.z * z - (road.y + road.z * z) * z, y = m.y + up * z;
		float wide = 0.30 + 0.07 * z, high = 0.24 + 0.026 * z, out_ = max(abs(x) - 0.75, 0.0) / wide, over = max(y, 0.0) / high;
		thick += exp(-out_ * out_ - over * over) * (0.35 + 1.3 * Noise(vec2(x * 1.1 + 3.0 * float(j), (road.w - wood.z * z) * 0.35 + 4.0 * y))) * smoothstep(-0.25, 0.0, y) / (1.0 + 0.05 * z);
	}
	seen = mix(seen, SKY * 0.62, 1.0 - exp(-PLUME * thick * smoothstep(8.0, 28.0, speed)));
	// The car's own flank stands along the inner edge: below it the door and the arch, then the shoulder that looks up at the
	// sky, and above that the side windows, which lean in.
	if (way.x > 0.0) {
		float lower = max((-0.795 - m.x) / way.x, 0.0), lean = way.x - 0.364 * way.y;
		float upper = lean > 1e-4 ? max(-(m.x + 0.74 - 0.364 * (m.y - 0.94)) / lean, 0.0) : 1e4;
		float shoulder = way.y < -1e-4 ? (0.925 - m.y) / way.y : 1e4;
		vec3 hit = m + way * lower;
		bool low = hit.y < 0.925;
		if (!low) hit = m + way * min(upper, shoulder);
		float ends = low || shoulder < upper ? 1.95 : 1.45, edge = smoothstep(ends, ends * 0.88, hit.z);
		vec3 body = vec3(0.17, 0.175, 0.17);
		if (low) {
			body = mix(vec3(0.20, 0.028, 0.008), body, smoothstep(-0.01, 0.01, hit.y - (0.335 + 0.215 * (hit.z + 0.95)))) * (0.35 + 0.9 * smoothstep(0.3, 0.92, hit.y));
			body *= 1.0 - 0.6 * smoothstep(0.5, 0.25, hit.y + 0.2 * Noise(hit.zy * 9.0));
			body *= 1.0 - 0.8 * Line(hit.z - 0.525, 0.012, 0.008);
		} else if (shoulder < upper) {
			body = SKY * 0.42 * (0.7 + 0.5 * Noise(hit.zx * vec2(9.0, 60.0)));
		} else {
			float glass = smoothstep(0.955, 0.970, hit.y) * smoothstep(1.27, 1.25, hit.y) * max(step(hit.z, 0.40), step(0.52, hit.z));
			// A pane seen so flat mirrors the wood across the road and the sky over it.
			body = mix(vec3(0.012), mix(vec3(0.030, 0.036, 0.028), SKY * 0.62, smoothstep(0.98, 1.14, hit.y + 0.12 * Noise(vec2(hit.z * 3.0 - road.w * 0.2, 1.0)))), glass);
		}
		seen = mix(seen, body, edge);
	}
	return seen;
}

// Water on the glass, in metres on it: xy bends what is seen, z how much of the pixel is water, w its bright foot. Each cell of
// the grid holds at most one drop. It lands, grows a little, is dried or blown off, and another lands elsewhere in the cell.
vec4 Drops(vec2 at, float cell, float share, float least, float most, float lives, float pixel) {
	vec2 p = at / cell;
	p.x += 0.4 * sin(floor(p.y) * 2.4);
	vec2 c = floor(p);
	float life = wet.x / lives + 7.0 * Hash(c + 3.0).x, age = fract(life);
	vec4 own = Hash(c + 11.0 + 5.3 * mod(floor(life), 64.0));
	if (own.w > share * (0.25 + 1.5 * Noise(at * 62.0 + 5.0))) return vec4(0.0);
	float grown = smoothstep(0.0, 0.03, age) * (0.80 + 0.20 * age) * smoothstep(1.0, 0.94, age);
	// Most are small and a few are much larger.
	float radius = mix(least, most, own.z * own.z * own.z) * grown;
	if (radius < 1e-5) return vec4(0.0);
	vec2 off = (p - c - mix(vec2(0.3), vec2(0.7), own.xy)) * cell;
	// Large ones hang lower and are pushed out of the round, each its own way.
	float big = smoothstep(0.0008, 0.0035, radius);
	off.y *= off.y > 0.0 ? mix(0.95, 0.55 + 0.35 * own.x, big) : 1.05;
	off.x += big * 0.45 * (own.y - 0.5) * off.y + 0.22 * radius * sin(off.y / radius * 2.0 + own.x * 9.0);
	float lump = 1.0 + 0.30 * (own.x - 0.5) + big * 0.34 * (Noise(off / radius * 1.3 + 20.0 * own.xy) - 0.5);
	float far = length(off) / (radius * lump);
	return vec4(off / radius, smoothstep(1.0 + pixel / radius, 1.0 - pixel / radius, far), smoothstep(-0.1, -0.8, off.y / radius) * step(far, 1.0));
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 turn = i.Attributes[2];
	turn /= length(turn);
	vec3 m = i.Attributes[3].xyz, eye = normalize(TurnBack(turn, i.View));
	vec2 at = m.xy - AT.xy;
	vec3 way = reflect(-eye, normalize(SET + vec3(at / DOME, 0.0)));
	float spread = max(0.5 * (length(dFdx(way)) + length(dFdy(way))), 1e-4), pixel = max(length(fwidth(at)) * 0.7, 1e-5);

	// Fine beads between large drops. None stays long: it is blown off, dries or is taken along.
	way = normalize(way + vec3(wet.yz, 0.0));
	vec4 water = Drops(at, 0.0046, 0.30, 0.0003, 0.0016, 5.0, pixel), big = Drops(at + 0.31, 0.0180, 0.36, 0.0010, 0.0056, 6.5, pixel);
	vec4 middling = Drops(at + 0.73, 0.0092, 0.24, 0.0007, 0.0034, 3.8, pixel);
	if (middling.z > 0.05) water = middling;
	// Drops that got too heavy: each hangs, breaks loose and runs down by fits and starts. It drinks what is in its way, grows
	// by it and leaves a clear track, on which new beads settle.
	float run = 0.0;
	vec4 runs = vec4(0.0);
	for (int k = 0; k < 6; ++k) {
		vec4 mine = Hash(vec2(float(k), 8.0));
		float life = wet.x / mix(3.6, 7.0, mine.x) + mine.y * 5.0, age = fract(life);
		vec4 own = Hash(vec2(float(k) + 0.5, 21.0 + 3.7 * mod(floor(life), 64.0)));
		float from = mix(-0.15, 0.95, own.y) * HALF.y, gone = clamp((age - 0.30) / 0.42, 0.0, 1.0);
		float down = from - (gone + 0.034 * sin(gone * 25.0 + own.w * 6.0) - 0.034 * sin(own.w * 6.0)) * (from + HALF.y + 0.012);
		// Its way bends a little to where the next bead hangs.
		float x = at.x - mix(-0.9, 0.9, own.x) * HALF.x - 0.0018 * sin(at.y * 210.0 + 9.0 * own.w) - 0.0010 * sin(at.y * 640.0 + 5.0 * own.z);
		float radius = mix(0.0018, 0.0036, own.z) * smoothstep(0.0, 0.26, age) * (1.0 + 0.30 * gone), wide = 0.62 * radius;
		if (radius < 1e-5) continue;
		float track = smoothstep(wide + pixel, wide - pixel, abs(x)) * smoothstep(down - 0.001, down + 0.001, at.y) * smoothstep(from + 0.002, from - 0.001, at.y);
		run = max(run, track * smoothstep(1.0, 0.80, age) * step(0.001, gone));
		vec2 off = vec2(x, at.y - down);
		// Round while it hangs, drawn out behind while it runs.
		off.y *= off.y > 0.0 ? mix(0.80, 0.48, smoothstep(0.0, 0.1, gone)) : 1.0;
		float far = length(off) / radius, covers = smoothstep(1.0 + pixel / radius, 1.0 - pixel / radius, far);
		if (covers > runs.z) runs = vec4(off / radius, covers, smoothstep(-0.1, -0.8, off.y / radius) * step(far, 1.0));
	}
	big *= 1.0 - smoothstep(0.3, 0.6, run);
	water *= 1.0 - 0.9 * run;
	if (big.z > 0.05) water = big;
	if (runs.z > 0.05) water = runs;
	// A drop shows the world upside down and wide. Between drops lies a film that is nowhere quite even.
	vec2 film = 0.0022 * vec2(Noise(at * 260.0) - 0.5, Noise(at * 230.0 + 9.0) - 0.5) + run * vec2(0.014 * sin(at.y * 500.0), 0.0);
	vec3 bent = normalize(way + vec3(film - water.z * (water.xy * vec2(0.75, 0.62) + 2.0 * vec2(0.0, way.y)), 0.0));
	vec3 seen = Behind(m, bent, spread * (1.0 + 5.0 * water.z));
	float ring = length(water.xy);
	seen *= 1.0 - water.z * 0.55 * smoothstep(0.55, 1.0, ring);
	seen += SKY * 0.20 * water.z * water.w * smoothstep(1.0, 0.7, ring);
	// Road film dulls the lower corner, and the frame shades the glass along its upper edge.
	vec2 q = abs(at) - HALF + ROUND;
	float inside = -(length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - ROUND);
	float dirt = 0.02 + 0.20 * smoothstep(0.012, 0.0, inside) + 0.16 * smoothstep(0.3, 0.8, Noise(at * 60.0 + 3.0)) * smoothstep(0.02, -0.05, at.y);
	seen = mix(seen, SKY * 0.13, dirt * (1.0 - water.z));
	seen *= mix(0.45, 1.0, smoothstep(0.0, 0.006, inside + 0.004 * step(at.y, 0.0)));
	o.Albedo = vec3(0.0);
	o.Normal = i.Normal;
	o.Occlusion = 0.0;
	o.Specular = 0.0;
	o.Roughness = 1.0;
	o.Alpha = 1.0;
	o.Emissive = seen * GAIN * mix(1.0, sqrt(gap), 0.5);
}
]]

type Fields = {
	Part: MeshPart,
	Paint: Material,
	Woods: Woods.Woods?,
	Resets: number,
	Course: Vector3, -- of the road behind: metres of its middle to the car's right, its lean, its bend
	Aim: Vector3, -- where that is going
	Along: number, -- metres along the road in the drawn frame
	Passed: number, -- metres of wood that have gone by in the glass
	Speed: number,
	Points: number, -- 1 while the car goes the way the road is counted
	Real: number, -- metres along in the last tick
	Shown: boolean,
	Path: any, -- the road, or nil in a scene without one
}
export type Mirror = typeof(setmetatable({} :: Fields, Mirror))

-- The road module, if the scene has it.
local function Road(): any
	local folder = script.Parent.Parent:FindFirstChild("RallyTrack")
	local module = folder and folder:FindFirstChild("Path")
	return if module then (require :: any)(module) else nil
end

-- Puts the mirror's shader in the world once, whoever asks.
function Mirror.Install()
	-- The glass halves the angle between the eye and where it should look.
	local set = ((EYE - AT).Unit + LOOKS).Unit
	if workspace:FindFirstChild("RallyMirror") == nil then
		local shader = Instance.new("ShaderScript")
		shader.Name = "RallyMirror"
		shader.Source = string.format(SOURCE, AT.X, AT.Y, AT.Z, set.X, set.Y, set.Z, HALF.X, HALF.Y, ROUND, WRAP)
		shader.Parent = workspace
	end
end

function Mirror.new(folder: Instance, settle: (part: BasePart, name: string) -> ()): Mirror
	Mirror.Install()
	local builder = Builder.new()
	local middle = builder:Vertex(AT, Vector3.zAxis, 0, 0)
	local first: number? = nil
	local last = middle
	for corner = 0, 3 do
		local sideX, sideY = if corner == 0 or corner == 3 then 1 else -1, if corner < 2 then 1 else -1
		for step = 0, 5 do
			local angle = math.rad(corner * 90 + step * 18)
			local at = AT + Vector3.new(sideX * (HALF.X - ROUND) + ROUND * math.cos(angle), sideY * (HALF.Y - ROUND) + ROUND * math.sin(angle), 0)
			local vertex = builder:Vertex(at, Vector3.zAxis, 0, 0)
			if first == nil then
				first = vertex
			else
				builder:Triangle(middle, last, vertex)
			end
			last = vertex
		end
	end
	builder:Triangle(middle, last, first :: number)

	local part = Instance.new("MeshPart")
	settle(part, "Mirror")
	part.MeshId = builder:Finish("MirrorMesh", folder).ContentId
	local paint = Instance.new("Material")
	paint.Name = "Paint"
	paint.Shader = "RallyMirror"
	paint.Parent = part
	part.Transparency = 1
	part.Parent = folder
	return setmetatable({
		Part = part,
		Paint = paint,
		Woods = nil,
		Resets = -1,
		Course = Vector3.zero,
		Aim = Vector3.new(-3, 0, 0),
		Along = 0,
		Passed = 0,
		Speed = 0,
		Points = 1,
		Real = 0,
		Shown = false,
		Path = Road(),
	} :: Fields, Mirror)
end

function Mirror.Show(self: Mirror, shown: boolean)
	self.Shown = shown
	self.Part.Transparency = if shown then CLEAR else 1
end

-- One tick: reads how the road goes behind the car and what stands beside it.
function Mirror.Step(self: Mirror, state: Types.CarState, dt: number)
	if not self.Shown then
		return
	end
	local fresh = state.Resets ~= self.Resets
	self.Resets = state.Resets
	self.Speed, self.Real = state.Speed, state.Along
	local path = self.Path
	if path then
		local frame, along = state.Frame, state.Along
		self.Points = if frame.LookVector:Dot(path.Point(along + 1, 0) - path.Point(along - 1, 0)) < 0 then -1 else 1
		local function Off(far: number): Vector3
			return frame:PointToObjectSpace(path.Point((along - self.Points * far) % path.Length, 0))
		end
		local at, near, distant = Off(0), Off(NEAR), Off(FAR)
		-- Beside a car that stands across the road the course means nothing, so it is held within what a road can do.
		local s1, s2 = math.max(near.Z - at.Z, 5), math.max(distant.Z - at.Z, 12)
		local x1, x2 = (near.X - at.X) / s1, (distant.X - at.X) / s2
		local bend = math.clamp((x2 - x1) / math.max(s2 - s1, 5), -0.012, 0.012)
		self.Aim = Vector3.new(math.clamp(at.X, -11, 11), math.clamp(x1 - bend * s1, -1.5, 1.5), bend)
	end
	local woods = Woods.Look(state, if fresh then nil else self.Woods, dt)
	self.Woods = woods
	if fresh then
		self.Course, self.Along, self.Passed = self.Aim, state.Along, state.Along
	end
end

-- One drawn frame: the picture goes by with the car, not with the ticks.
function Mirror.Draw(self: Mirror, gap: number, clock: number, rattle: number, dt: number)
	local woods = self.Woods
	if not self.Shown or woods == nil then
		return
	end
	self.Course = self.Course:Lerp(self.Aim, 1 - math.exp(-dt * 25))
	self.Along += self.Points * self.Speed * dt
	self.Passed = (self.Passed + PACE * self.Points * self.Speed * dt) % WRAP
	local behind = self.Real - self.Along
	-- Over the start line the count jumps by the whole road.
	self.Along += if math.abs(behind) > 20 then behind else behind * (1 - math.exp(-dt * 4))
	local paint = self.Paint
	paint:SetMaterialParameter("road", Rect.new(self.Course.X, self.Course.Y, self.Course.Z, self.Along % WRAP))
	paint:SetMaterialParameter("wood", Rect.new(woods.Back.Min.X, woods.Back.Min.Y, self.Points, math.abs(self.Speed)))
	paint:SetMaterialParameter("gap", gap)
	paint:SetMaterialParameter("passed", self.Passed)
	-- The glass hangs in rubber and trembles.
	paint:SetMaterialParameter("wet", Vector3.new(clock % 4032, math.noise(clock * 19, 3.5) * 0.004 * rattle, math.noise(clock * 21, 13.5) * 0.004 * rattle))
end

return Mirror
