--!strict
-- The car's two shaders: one for all that is solid, one for glass. Both read a vertex's colour, finish and place in the
-- car from the mesh, so paint, dirt and water run across panels without a texture.
--
-- `Kind`, the fourth number of a vertex's colour, picks what is drawn over the plain finish:
--   0 plain   1 painted panel with the livery   3 lamp dish   4 thin rubber   5 bulb   6 tail lamp
--   7 tail and brake lamp   8 reverse lamp   9 number plate   10 tyre   11 spokes at rest   12 spokes at speed
--   18 aerial   19 tread of a tyre at speed   20 what goes from a wheel's picture at speed: letters and nuts
--   13 lettering   14 the rest of a wheel   15 slats of the bonnet's outlets   16 door mirror   17 turn lamp

local Paint = {}

Paint.Solid = "RallyCarSolid"
Paint.Glass = "RallyCarGlass"

local SHARED = [[
// A shader holds sixteen numbers, in rows of four that none may straddle. The solid one uses them all, so mind the order.
// `wood...` is what Woods.luau tells of the wood round the car.
#pragma parameter vec4 woodBack = 1, 1, 0, 0
#pragma parameter vec3 woodPlace = 0, 0, 0
#pragma parameter float flow = 0
#pragma parameter vec2 woodFore = 1, 1
#pragma parameter float wind = 0
#pragma parameter float dirt = 0.7

// One switch for each thing, 1 or 0, so that each can be taken out alone.
const float GLOSS = 1.0; // water stands on the tail in sheets, dark and crisp, and dull grime lies between them
const float RILLS = 1.0; // drops and runs wide enough to be seen from behind the car
const float FACES = 1.0; // what looks up is bright, the tail darker, the underside black
const float GRIME = 1.0; // the bonnet and the roof are stained, never one even tone
const float MIRROR_LIGHT = 0.28; // how bright the glass of the door mirrors is; 0.5 stands out of the picture like a lamp
const float NO_DOTS = 1.0; // lamps no brighter than the film shader can bear
const float CALM_RIMS = 1.0; // rubber strips seen edge-on do not break into dots along the car's outline
const float ROAD_FILM = 1.0; // grey road dirt climbs the flanks behind the wheels and the tail, ragged at its upper edge
const float WASHED = 1.0; // the rain wets the dirt, dark and brown, and keeps the paint between it deep and shining; 0 is a dry pale film
const float TREE_LINE = 1.0; // roof, shoulder, flank and panes show one clear line between the dark wood and the sky; 0 is an even grey
const float TORN = 1.0; // the sky's bars on the tail are torn, with bare paint between
const float SIDES = 1.0; // the flanks look at the wood and are darker than the roof, most of all low down
const float SMOOTH_SPIN = 1.0; // spokes at speed are one even blur and no pattern of dots
const float FINE = 1.0; // what is finer than a drawn pixel goes over into what lies beside it: rubber seen from the side, twigs in the panes, the rim's edge
const float WET_TYRE = 1.0; // tyres are black with wet, and blackest where they stand

// A direction from one space into another, given two steps along the surface as both spaces see them. It loses what
// stands on the surface, which no lean of a drop has.
vec3 Carry(vec3 d, vec3 fromX, vec3 fromY, vec3 toX, vec3 toY) {
	float xx = dot(fromX, fromX), xy = dot(fromX, fromY), yy = dot(fromY, fromY);
	float size = xx * yy - xy * xy;
	if (size < 1e-30) return vec3(0.0);
	float x = dot(d, fromX), y = dot(d, fromY);
	return (toX * (x * yy - y * xy) + toY * (y * xx - x * xy)) / size;
}

float Hash(vec2 p) {
	vec3 q = fract(vec3(p.xyx) * 0.1031);
	q += dot(q, q.yzx + 33.33);
	return fract((q.x + q.y) * q.z);
}

vec3 Hash3(vec2 p) {
	vec3 q = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
	q += dot(q, q.yxz + 33.33);
	return fract((q.xxy + q.yzz) * q.zyx);
}

// Four at a time, which is less code and less work than four calls.
vec4 Hash4(vec4 x, vec4 y) {
	vec4 a = fract(x * 0.1031), b = fract(y * 0.1031);
	vec4 add = a * (b + 33.33) + b * (a + 33.33) + a * (a + 33.33);
	return fract((a + b + 2.0 * add) * (a + add));
}

vec4 Noise4(vec4 x, vec4 y) {
	vec4 cx = floor(x), cy = floor(y), fx = x - cx, fy = y - cy;
	fx = fx * fx * (3.0 - 2.0 * fx);
	fy = fy * fy * (3.0 - 2.0 * fy);
	return mix(mix(Hash4(cx, cy), Hash4(cx + 1.0, cy), fx), mix(Hash4(cx, cy + 1.0), Hash4(cx + 1.0, cy + 1.0), fx), fy);
}

// Three layers of noise at four places.
vec4 Clouds(vec4 x, vec4 y) {
	vec4 sum = vec4(0.0);
	float share = 0.55;
	for (int layer = 0; layer < 3; ++layer) {
		sum += share * Noise4(x, y);
		x = x * 2.17 + 7.1;
		y = y * 2.17 + 3.3;
		share *= 0.53;
	}
	return sum;
}

// Beads that sit on a surface, `cell` metres apart: xy how far the water leans, z how much of the pixel is water.
// `turn` is the cosine and sine by which this layer's rows are turned, so that no two layers show the same rows. They fade
// out until a pixel is `lasts` cells wide.
vec3 Beads(vec2 at, float cell, float share, float pixel, vec2 turn, float lasts) {
	float shown = 1.0 - smoothstep(0.3 * lasts, lasts, pixel / cell);
	if (shown <= 0.0) return vec3(0.0);
	vec2 p = vec2(at.x * turn.x - at.y * turn.y, at.x * turn.y + at.y * turn.x) / cell;
	p.x += 0.37 * sin(floor(p.y) * 2.4);
	vec2 c = floor(p);
	vec3 seed = Hash3(c);
	if (Hash(c + 71.0) > share) return vec3(0.0);
	float radius = mix(0.12, 0.42, seed.z * seed.z);
	vec2 off = (p - c - mix(vec2(radius), vec2(1.0 - radius), seed.xy)) / radius;
	float rr = dot(off, off);
	if (rr >= 1.0) return vec3(0.0);
	off = vec2(off.x * turn.x + off.y * turn.y, off.y * turn.x - off.x * turn.y);
	return vec3(off * (0.35 + 0.5 * rr), smoothstep(1.0, 0.8, rr)) * shown;
}

// Water that runs along +y of `at`, `ran` metres so far: a head with a tail that breaks up behind it.
vec3 Runs(vec2 at, float lane, float share, float ran, float pixel) {
	float shown = 1.0 - smoothstep(0.1, 0.35, pixel / lane);
	if (shown <= 0.0) return vec3(0.0);
	at.x += 0.4 * lane * sin(at.y * 21.0 + 9.0 * Hash(vec2(floor(at.x / lane), 5.0)));
	float column = floor(at.x / lane);
	vec3 seed = Hash3(vec2(column, 13.0));
	if (seed.x > share) return vec3(0.0);
	float length = mix(0.12, 0.3, seed.y);
	float along = (at.y - ran * mix(0.6, 1.3, seed.z)) / length + seed.x * 9.0;
	float t = fract(along);
	float across = (fract(at.x / lane) - 0.5) * 2.0;
	float wide = mix(0.12, 0.42, t * t);
	float off = across / wide;
	if (abs(off) >= 1.0) return vec3(0.0);
	float broken = smoothstep(0.15, 0.5, 0.5 + 0.3 * sin(at.y * 310.0 + column * 4.0) + 0.2 * sin(at.y * 737.0) + t * 0.6 - 0.2);
	return vec3(off * 0.6, 0.0, (1.0 - off * off) * smoothstep(0.0, 0.35, t) * smoothstep(1.0, 0.97, t) * broken) * shown;
}

// Metres along the road's way at which a ray meets the wood on one side: `off` metres lie between, the ray leaves the
// middle by `leaves` a metre, and `bend` turns the road towards that side.
float Meets(float off, float leaves, float bend) {
	float root = leaves * leaves + 4.0 * bend * off;
	if (root < 0.0) return 300.0;
	float down = leaves + sqrt(root);
	return down > 1e-3 ? min(2.0 * off / down, 300.0) : 300.0;
}

// The road as wet paint and glass mirror it, `way` in the car's own space: the wood that stands on both sides there with
// bright cloud over it, open where the road runs, so that the sky is a wedge that points down it. `at` is a place in the
// world.
// `blur` softens it, in rises a metre, and takes the twigs out of the edge first. The spires stay: without them the wood's edge
// is a row of lumps, which reads as painted.
vec3 Lane(vec3 way, vec3 at, vec3 sky, float blur) {
	const float ASIDE = 12.0;
	float level = max(length(way.xz), 0.001), rise = way.y / level;
	vec4 stand = way.z > 0.0 ? woodBack : vec4(woodFore, -woodBack.z, 0.0);
	float leaves = way.x / max(abs(way.z), 0.004), lean = leaves - stand.z;
	float right = Meets(ASIDE, lean, -stand.w), left = Meets(ASIDE, -lean, stand.w);
	bool onRight = right < left;
	float run = min(right, left), far = max(run * sqrt(1.0 + leaves * leaves), 6.0), aside = ASIDE / far;
	// Where along the road the mirrored ray arrives, in trees of 3 m each: so they pass as the wood itself does.
	float spot = (dot(at.xz, woodPlace.xy) + woodPlace.z + (way.z > 0.0 ? -run : run)) / 3.0 + (onRight ? 0.0 : 40.0);
	float high = onRight ? stand.y : stand.x;
	float tree = floor(spot), off = abs(fract(spot) - 0.5) * 2.0;
	vec4 noise = Noise4(vec4(spot * 0.4, spot * 3.0, tree * 0.71, spot * 0.12), vec4(1.0, rise * 2.5, 4.0, rise * 1.7 + 8.0));
	// Spires close by. Down the road they stand so close that only a soft edge is left of them.
	float near = smoothstep(0.12, 0.5, aside);
	// Two rows of them, of every height, the second one in the gaps of the first.
	float more = spot * 1.63 + 0.4 * noise.x, second = floor(more);
	float tall = Hash(vec2(tree, 4.0)), other = Hash(vec2(second, 9.0));
	float spire = max((1.0 - off) * (0.1 + 1.1 * tall * tall), (1.0 - abs(fract(more) - 0.5) * 2.0) * (0.15 + 0.75 * other * other));
	spire = mix(0.35, spire, near);
	float twigs = (noise.y - 0.5) * (1.0 - smoothstep(0.05, 0.16, blur));
	float tops = aside * high * 1.1 * (0.66 + 0.26 * noise.x + 0.4 * spire + 0.3 * twigs), soft = clamp(max(1.5 * fwidth(rise), blur), mix(0.09, 0.035, near), 0.3);
	float haze = exp(-aside * 6.0);
	vec3 wood = mix(vec3(0.019, 0.025, 0.015) * (0.5 + noise.y + 0.5 * noise.x), sky * 0.42, haze);
	// Pale haze stands between the trunks, which makes the wood a row of upright strokes and not one dark cloth.
	wood = mix(wood, sky * 0.36, 0.75 * near * smoothstep(0.56, 0.8, noise.y) * smoothstep(tops, 0.3 * tops, rise) * (1.0 - smoothstep(0.05, 0.14, blur)));
	// The cloud over the road is brighter than the sky behind the wood.
	vec3 cloud = sky * (0.85 + 0.9 * smoothstep(0.05, 1.6, rise) * (0.9 + 0.2 * noise.w));
	// The road shines too, most of it far off, in streaks that run along it.
	vec3 road = mix(vec3(0.045, 0.047, 0.046), sky * 0.34, smoothstep(-0.9, -0.03, rise) * mix(0.25 + 0.75 * haze, 1.0, 0.6 * smoothstep(0.35, 0.65, noise.x)));
	return mix(road, mix(wood, cloud, smoothstep(tops - soft, tops + soft, rise)), smoothstep(-0.04, 0.03, rise));
}

// A thread of water that has found its way and keeps to it, `lane` metres from the next: it winds down +y of `at`, swells and
// thins as it runs, and breaks off here and there. As `Runs` it gives a lean and how wet the pixel is.
vec3 Thread(vec2 at, float lane, float share, float ran, float pixel) {
	float shown = 1.0 - smoothstep(0.08, 0.2, pixel / lane);
	if (shown <= 0.0) return vec3(0.0);
	float column = floor(at.x / lane);
	vec3 seed = Hash3(vec2(column, 29.0));
	if (seed.x > share) return vec3(0.0);
	float winds = 0.13 * sin(at.y * 17.0 + 20.0 * seed.y) + 0.07 * sin(at.y * 47.0 + 40.0 * seed.z);
	float off = (fract(at.x / lane) - mix(0.36, 0.64, seed.y) - winds) * lane;
	float swells = 0.5 + 0.5 * sin((at.y - ran * (0.5 + seed.z)) * 31.0 + 9.0 * seed.y);
	float wide = mix(0.004, 0.0105, swells * swells) * (0.6 + 0.7 * seed.z);
	off /= wide;
	if (abs(off) >= 1.0) return vec3(0.0);
	float runs = smoothstep(0.25, 0.45, 0.5 + 0.32 * sin(at.y * 6.1 - ran * 0.7 + 30.0 * seed.z) + 0.2 * sin(at.y * 14.3 + 12.0 * seed.x));
	return vec3(off * 0.6, 0.12 * swells, (1.0 - off * off * off * off) * runs) * shown;
}

// The drops that still show from some metres off, `at` in metres with y up: x how much of the pixel one covers, y 1 in its light
// foot and 0 in its dark crown, for a drop shows what lies behind the eye upside down. Few are large and most are faint. None
// is finer than a pixel, so that they stand still while the car moves in the picture.
vec2 Drops(vec2 at, float cell, float share, float pixel) {
	vec2 p = at / cell;
	p.y += Hash(vec2(floor(p.x), 11.0));
	vec2 c = floor(p);
	vec3 seed = Hash3(c + 17.0);
	float gather = 0.5 + 0.5 * sin(at.x * 8.0 + 2.0 * sin(at.y * 6.0)) * sin(at.y * 11.0 + 1.7 * sin(at.x * 13.0));
	if (Hash(c + 43.0) > share * (0.3 + 1.1 * gather * gather)) return vec2(0.0);
	float radius = mix(0.0025, 0.0085, seed.z * seed.z * seed.z), drawn = max(radius, 0.6 * pixel);
	vec2 off = (p - c - mix(vec2(0.2), vec2(0.8), seed.xy)) * cell / drawn;
	off.y *= 0.72 + 0.4 * seed.x;
	return vec2(smoothstep(1.25, 0.5, length(off)) * min(1.0, 1.3 * radius * radius / (drawn * drawn)), smoothstep(0.35, -0.45, off.y));
}

// Runs and drops on what stands upright, wide enough to be seen from some metres behind, `at` in metres with y up. x is how
// much of the pixel the water darkens, y how much of it shows the bright cloud. A run is a lens: dark on one side, bright on
// the other, with a fat drop at its foot, and it stands still for a while before it goes on.
vec2 Rills(vec2 at, float pixel, float ran) {
	const float LANE = 0.088;
	float winds = 0.06 * sin(at.y * 13.0 + 3.0 * at.x) + 0.025 * sin(at.y * 41.0 + 11.0 * at.x);
	float spot = at.x / LANE + winds, column = floor(spot);
	vec3 seed = Hash3(vec2(column, 53.0));
	vec2 seen = vec2(0.0);
	if (seed.x < 0.6) {
		float goes = 0.05 * ran * (0.4 + seed.y) + seed.z * 5.0, step_ = floor(goes);
		float foot = 1.0 - fract((step_ + smoothstep(0.6, 1.0, fract(goes))) * 0.37 + seed.y);
		// Its foot in the car's space, and how far above it the pixel lies, both in metres.
		float above = at.y - mix(0.36, 1.3, foot);
		float wide = max(mix(0.0035, 0.0055, seed.z), 0.75 * pixel), swell = 1.0 + 0.8 * smoothstep(0.03, 0.0, abs(above));
		float off = (fract(spot) - mix(0.3, 0.7, seed.y)) * LANE / (wide * swell);
		float here = smoothstep(-0.012, 0.0, above) * smoothstep(0.42, 0.04, above) * (0.55 + 0.45 * sin(above * 70.0 + 9.0 * seed.y)) * smoothstep(1.35, 0.7, abs(off));
		// Few are full. Most are a thin film that hardly shows.
		seen = here * mix(0.3, 1.0, seed.x * seed.x / 0.36) * vec2(smoothstep(0.7, -0.5, off), smoothstep(-0.1, 0.6, off) + 0.3 * smoothstep(0.012, 0.0, abs(above)));
	}
	// Fat drops between them, in gatherings.
	vec2 q = at / 0.043;
	q.y += Hash(vec2(floor(q.x), 5.0));
	vec2 c = floor(q);
	vec3 drop = Hash3(c + 91.0);
	float gather = 0.5 + 0.5 * sin(at.x * 7.0 + 1.0 + 2.0 * sin(at.y * 9.0)) * sin(at.y * 12.0 + 1.7 * sin(at.x * 10.0));
	if (Hash(c + 23.0) < 0.5 * gather * gather * gather) {
		float radius = mix(0.0024, 0.0105, drop.z * drop.z * drop.z * drop.z), drawn = max(radius, 0.8 * pixel);
		vec2 from = (q - c - mix(vec2(0.25), vec2(0.75), drop.xy)) * 0.043 / drawn;
		float here = smoothstep(1.2, 0.7, length(from * vec2(1.0, 0.85))) * min(1.0, radius * radius / (drawn * drawn));
		seen = max(seen, here * vec2(smoothstep(-0.3, 0.4, from.y), 0.55 * smoothstep(0.0, -0.6, from.y)));
	}
	return seen;
}

// Water that runs along `along`, one thread in each `lane` metres of `over`: bright, broken, as wide as a pixel if need be
// and paler then. `ran` metres it has run.
float Threads(float over, float along, float lane, float share, float ran) {
	float at = over / lane + 0.14 * sin(along * 5.0 + 3.0 * over) + 0.06 * sin(along * 23.0 + 9.0 * over), column = floor(at), wide = max(0.0022, 0.7 * fwidth(over));
	vec3 seed = Hash3(vec2(column, 7.0));
	float run = smoothstep(1.5 * wide, 0.5 * wide, abs(fract(at) - 0.3 - 0.4 * seed.x) * lane) * 0.0022 / wide;
	return run * step(1.0 - share, seed.z) * smoothstep(0.35, 0.8, 0.5 + 0.5 * sin(along * mix(4.0, 11.0, seed.y) - ran * 3.0 + column * 2.4));
}

// All the water on a face: returns a lean in the car's own space, and in w how wet the pixel is.
// `flow` is metres of water run by the wind of driving, `wind` 0 at rest to 1 at speed.
// `pools` where water can lie, which it does not on a pane.
vec4 Water(vec3 p, vec3 n, float pixel, float flow, float wind, bool pools) {
	vec2 at;
	vec3 u, v;
	vec3 a = abs(n);
	float lies = 0.0;
	if (a.y > 0.62) {
		at = p.xz; u = vec3(1, 0, 0); v = vec3(0, 0, 1); lies = 1.0;
	} else if (a.x > a.z) {
		// Down at rest, back at speed.
		vec2 way = normalize(vec2(mix(0.05, 1.0, wind), mix(1.0, 0.3, wind)));
		vec2 q = vec2(p.z, -p.y);
		at = vec2(q.x * way.y - q.y * way.x, dot(q, way));
		v = vec3(0.0, -way.y, way.x); u = vec3(0.0, way.x, way.y);
	} else {
		at = vec2(p.x, n.z < 0.0 ? p.y : -p.y); u = vec3(1, 0, 0); v = vec3(0, n.z < 0.0 ? 1 : -1, 0);
	}
	vec3 water = vec3(0.0);
	for (int layer = 0; layer < 2; ++layer) {
		bool big = layer == 0;
		vec3 more = Beads(
			big ? at : at + 3.7, big ? 0.0085 : 0.0045, big ? 0.6 - 0.25 * wind : 0.66, pixel,
			big ? vec2(0.921, 0.389) : vec2(0.697, -0.717), 0.26
		);
		if (more.z > water.z) water = more;
	}
	// On what lies flat the drops run together into pools as wide as a coin, which still show from behind the car.
	if (lies > 0.5 && pools) {
		vec3 pool = Beads(at + 1.3, 0.052, 0.62 - 0.2 * wind, pixel, vec2(0.857, 0.515), 0.26);
		if (pool.z > water.z) water = pool;
	}
	if (pools) {
		// The largest drops and the widest runs, which are all that shows of the water from behind the car.
		// They gather in some places and leave others bare.
		float gather = 0.5 + 0.5 * sin(at.x * 9.0 + 2.0 * sin(at.y * 7.0)) * sin(at.y * 13.0 + 1.7 * sin(at.x * 11.0));
		vec3 heavy = Beads(at + 9.1, 0.027, (lies > 0.5 ? 0.6 : 0.42) * gather * gather, pixel, vec2(0.788, -0.616), 0.7);
		if (heavy.z > water.z) water = heavy;
		vec3 wide = Runs(at + 4.4, 0.046, lies > 0.5 ? 0.16 : 0.34, flow * 0.6, pixel);
		if (wide.z > water.z * 0.6) water = wide;
		// Upright panels carry threads of it, down at rest and slanting back in the wind.
		if (lies < 0.5) {
			vec3 thread = Thread(at + 1.9, 0.062, a.x > a.z ? 0.62 - 0.4 * wind : 0.62, flow, pixel);
			if (thread.z > water.z * 0.5) water = thread;
		}
	}
	vec3 run = Runs(at, 0.014, mix(lies > 0.5 ? 0.05 : 0.2, 0.55, wind), flow, pixel);
	if (run.z > water.z * 0.6) water = run;
	return vec4(u * water.x + v * water.y, water.z);
}
]]

Paint.SolidSource = SHARED
	.. [[
#pragma parameter float brake = 0
#pragma parameter float reverse = 0
#pragma parameter float turning = 0
#pragma parameter float caked = 0

const float PERIOD = 0.78539816, TYRE = 0.315;
const vec3 SKY = vec3(0.62, 0.66, 0.68);

// The way round a wheel. At its very middle there is none, and `atan` of nothing is no number.
float Angle(vec3 p) {
	return dot(p.yz, p.yz) > 1e-10 ? atan(p.z, p.y) : 0.0;
}

// The livery in linear colour. A pale shell, a rust wedge that climbs from the front sill to the rear shoulder with a
// dark line ahead of it, and a dull dark bonnet so that it does not dazzle the driver.
vec3 Livery(vec3 p, vec3 n, vec3 base, inout float rough) {
	const vec3 RUST = vec3(0.52, 0.062, 0.012), COAL = vec3(0.02, 0.022, 0.026);
	float line = 0.55 * (fwidth(p.z) + fwidth(p.y)) + 0.0012;
	float x = abs(p.x);
	bool roof = p.y > 1.0 && n.y > 0.55;
	if (n.y > 0.6 && p.z < -0.8 && p.y > 0.6) {
		// Bonnet.
		float edge = 0.27 + 0.1 * smoothstep(-1.9, -0.95, p.z);
		float inside = smoothstep(edge + line, edge, x);
		rough = mix(rough, 0.42, inside);
		base = mix(base, COAL, inside);
		base = mix(base, RUST, smoothstep(line, 0.0, abs(x - edge - 0.022) - 0.011));
	} else if (!roof) {
		// The wedge's upper edge, and the band below it that thins forwards.
		float rise = 0.335 + 0.215 * (p.z + 0.95) + 0.035 * smoothstep(0.4, 1.6, p.z);
		float off = p.y - rise;
		base = mix(base, RUST, smoothstep(line, -line, off));
		base = mix(base, COAL, smoothstep(line, -line, abs(off - 0.026) - 0.012));
		if (p.z < -1.787) base = mix(base, RUST, smoothstep(line, -line, p.y - 0.47));
	} else {
		// Only the pixel's width across counts: taken along the roof as well, a flat view would wash the stripes out.
		line = 0.55 * fwidth(p.x) + 0.0012;
		base = mix(base, RUST, smoothstep(line, -line, abs(x - 0.41) - 0.036));
		base = mix(base, COAL, smoothstep(line, -line, abs(x - 0.352) - 0.012));
	}
	return base;
}

// How much of the turn a spoke covers at `angle`, seen for the time in which it moves by `arc`.
float Spokes(float angle, float radius, float arc) {
	float half_ = (0.0145 + 0.013 * smoothstep(0.14, 0.189, radius)) / max(radius, 0.02);
	float a = (mod(angle + PERIOD * 0.5, PERIOD) - PERIOD * 0.5);
	arc = max(arc, 0.01);
	if (arc >= PERIOD) return min(1.0, 2.0 * half_ / PERIOD);
	float covered = 0.0;
	for (int k = -1; k <= 1; ++k) {
		float middle = a + float(k) * PERIOD;
		covered += max(0.0, min(middle + arc * 0.5, half_) - max(middle - arc * 0.5, -half_));
	}
	return min(1.0, covered / arc);
}

// How much of a pixel a shut line `wide` metres across covers, `off` metres from its middle. Finer than a pixel it grows
// faint instead of breaking up.
float Cut(float off, float wide, float pixel) {
	return clamp((0.5 * (wide + pixel) - abs(off)) / pixel, 0.0, 1.0) * min(1.0, wide / pixel);
}

// Distance from the edge of a box, negative inside.
float Box(vec2 p, vec2 half_, float round_) {
	vec2 q = abs(p) - half_ + round_;
	return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - round_;
}

// Where the tail is cut open: the hatch round its glass and down to the bumper.
float Hatch(vec3 p, float pixel) {
	float up = (p.y - 0.955) / 0.375;
	float above = p.y > 0.93 ? Box(vec2(p.x / max(0.62 - 0.06 * up, 0.3) * 0.6, p.y - 1.0), vec2(0.614, 0.341), 0.03) : 1.0;
	float below = p.y < 0.722 && p.z > 1.88 ? Box(vec2(p.x, p.y - 0.8), vec2(0.672, 0.222), 0.02) : 1.0;
	return max(Cut(above, 0.005, pixel), Cut(below, 0.005, pixel));
}

// What the mirror of a headlamp shows towards `eye`: sky, wood and road, upside down and bent by the dish. Rays would
// answer with grain on a mirror this small and this bent.
vec3 Dish(vec3 p, vec3 eye, float pixel) {
	bool square = abs(p.x) > 0.385;
	vec2 middle = square ? vec2(abs(p.x) > 0.5155 ? 0.588 : 0.443, 0.642) : vec2(abs(p.x) > 0.206 ? 0.305 : 0.107, 0.672);
	vec2 off = vec2(abs(p.x) - middle.x, p.y - middle.y);
	if (p.x < 0.0) off.x = -off.x;
	// The square ones have ribs in their glass that spread the beam.
	float ribs = square ? 0.3 * sin(off.x * 560.0) * smoothstep(0.004, 0.0015, pixel) : 0.0;
	vec3 n = normalize(vec3(-off * 17.0 + vec2(ribs, 0.0), -1.0));
	vec3 way = reflect(-eye, n);
	// What does not leave by the mouth strikes the other side of the dish first.
	float twice = smoothstep(-0.45, -0.15, way.z);
	float rise = mix(way.y, -0.7 * way.y, twice), soft = 0.04 + 6.0 * pixel;
	vec3 seen = mix(vec3(0.1, 0.105, 0.11), vec3(0.025, 0.03, 0.024), smoothstep(-soft, soft, rise));
	seen = mix(seen, vec3(0.6, 0.64, 0.67), smoothstep(0.24 - soft, 0.24 + soft, rise + 0.05 * sin(way.x * 9.0)));
	float far = length(off);
	return seen * mix(0.85, 0.5, twice) * smoothstep(0.012, 0.03, far) * (square ? 1.0 : smoothstep(0.082, 0.07, far) * 0.6 + 0.4);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	int kind = int(i.Attributes[0].w + 0.5);
	vec3 p = i.Attributes[2].xyz;
	vec3 n = normalize(i.Attributes[3].xyz);
	vec3 carX = dFdx(p), carY = dFdy(p), worldX = dFdx(i.WorldPosition), worldY = dFdy(i.WorldPosition);
	float pixel = max(length(fwidth(p)), 1e-5);
	vec3 base = i.Attributes[0].rgb;
	float rough = i.Attributes[1].x, metal = i.Attributes[1].y, holds = i.Attributes[1].z;
	vec3 lean = vec3(0.0), glow = vec3(0.0), coat = vec3(0.0); // light of its own, and what the lacquer mirrors
	// Even over neighbours and over frames, so that the upscaler makes a smooth blur of it.
	float grain = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))) + fract(i.Time * 37.082));
	// Tread blocks pass the eye faster than any picture is taken, so they, the letters and the nuts give way to rings.
	float spun = smoothstep(0.05, 0.2, turning);
	bool ring = kind == 19;
	if (ring) {
		if (grain >= spun) discard;
		kind = 10;
	} else if (kind == 20) {
		if (grain < spun) discard;
		kind = metal > 0.5 ? 14 : 10;
	}
	bool wheel = (kind >= 10 && kind <= 12) || kind == 14;


	// All the noise there is, at the places where this kind of surface wants it.
	vec2 at = abs(n.x) > 0.6 ? p.zy : (abs(n.y) > 0.6 ? p.xz : p.xy);
	float front = p.z + 1.27, back = p.z - 1.27;
	// Each wheel throws a fan back and up from the ground: its streaks run along the flight.
	float after = back > -0.05 ? back : front;
	vec2 flight = abs(n.x) > 0.6 ? vec2(after * 8.0 - at.y * 2.5, at.y * 27.5 - after * 13.0) : at * vec2(30.0, 7.0);
	vec2 wave = p.zy * 95.0 + p.x * 60.0;
	vec2 round = wheel ? vec2(Angle(p) * 5.0 * (1.0 - spun), length(p.yz) * 40.0) : at * 7.0;
	vec4 clouds = Clouds(vec4(round.x, flight.x, at.x * 38.0, p.x * 11.0), vec4(round.y, flight.y, at.y * 46.0, p.y * 6.0));
	vec4 grains = Noise4(vec4(wave.x, wave.x + 19.0, wave.x + 47.0, at.x * 210.0), vec4(wave.y, wave.y + 19.0, wave.y + 47.0, at.y * 210.0));

	if (kind == 1 || kind == 13) {
		if (kind == 1) base = Livery(p, n, base, rough);
		// Sprayed paint is never quite flat: slow waves that bend what it mirrors.
		float shown = 1.0 - smoothstep(0.002, 0.006, pixel);
		lean += shown * 0.012 * (grains.xyz - 0.5);
		rough = min(rough, 0.42);
	} else if (kind == 3) {
		vec3 eye = normalize(Carry(i.View, worldX, worldY, carX, carY) + n * dot(i.View, i.Normal));
		// The beam leaves straight ahead: who stands in it sees the whole dish burn, who stands aside sees a mirror.
		float beam = max(-eye.z, 0.0);
		glow = Dish(p, eye, pixel) + vec3(1.0, 0.9, 0.72) * (0.05 + 0.25 * pow(beam, 8.0) + 2.5 * pow(beam, 60.0));
	} else if (kind == 18) {
		// Drawn thicker than it is, it hides that much less of what lies behind it, which is mostly wet road.
		base = mix(vec3(0.19), base, 0.85 * i.Tint.r);
	} else if (kind == 4) {
		// Thinner than a pixel it would break into dashes, so it takes on what lies beside it, as a lens would mix the two.
		base = mix(base, vec3(0.3, 0.3, 0.29), 0.85 * smoothstep(0.01, 0.028, pixel));
		// Edge-on it lies on the car's outline, between bright paint and bright road.
		float flat_ = CALM_RIMS * smoothstep(0.42, 0.2, abs(dot(normalize(i.Normal), i.View)));
		// From the seats the side windows' rubber lies before a dark pillar and stays black.
		float inward = -sign(p.x) * normalize(Carry(i.View, worldX, worldY, carX, carY) + n * dot(i.View, i.Normal)).x;
		if (abs(p.x) > 0.6) flat_ *= smoothstep(0.35, 0.18, inward);
		// On the flank it lies between a dark pane and dirty paint, and as bright as the sky it would be a row of pale dots.
		float beside = FINE * step(0.6, abs(p.x));
		base = mix(base, vec3(mix(0.36, 0.16, beside)), flat_);
		glow += SKY * mix(0.16, 0.05, beside) * flat_;
	} else if (kind == 5) {
		// No brighter: rays that meet so small a light by chance speckle all that is near it.
		glow = vec3(1.0, 0.9, 0.72) * 3.0;
	} else if (kind == 6 || kind == 7 || kind == 8 || kind == 17) {
		// Four chambers behind one plastic: a bulb in a bowl a hand's breadth deep, which slides against the eye, under it a
		// strip of reflector, and in front of both the thick level ribs that lamps of that time had.
		vec3 eye = Carry(i.View, worldX, worldY, carX, carY);
		vec2 cell = kind == 7 ? vec2(0.629, 0.054) : kind == 6 ? vec2(0.5355, 0.0355) : kind == 17 ? vec2(0.474, 0.022) : vec2(0.425, 0.023);
		vec2 off = vec2(abs(p.x), p.y) - vec2(cell.x, 0.797);
		vec2 slide = vec2(p.x < 0.0 ? -eye.x : eye.x, eye.y);
		vec2 bowl = off - vec2(0.0, 0.014) - slide * 0.06;
		float rib = fract(p.y / 0.0212), shown = 1.0 - smoothstep(0.35, 0.8, fwidth(p.y) / 0.0212);
		float lens = mix(0.5, smoothstep(0.0, 0.25, rib) * smoothstep(1.0, 0.55, rib), shown);
		float wall = min(cell.y - abs(off.x), 0.074 - abs(off.y));
		float sunk = smoothstep(0.0, 0.011, wall) * mix(0.35, 1.0, smoothstep(0.074, 0.035, off.y));
		float glass = smoothstep(-0.044 - pixel, -0.044 + pixel, off.y);
		float far = dot(bowl, bowl);
		// The bowl gathers light round its middle and is dark at its rim.
		// Facets of the reflector stand round it as a net.
		vec2 net = abs(fract(bowl / 0.0145) - 0.5);
		float facet = mix(0.8, 0.45 + 1.1 * smoothstep(0.5, 0.2, max(net.x, net.y)), 1.0 - smoothstep(0.3, 0.8, pixel / 0.0145));
		float dish = exp(-far * 900.0) * facet, bulb = exp(-far * 6500.0);
		base *= sunk * mix(0.55, 0.3 + 1.1 * dish, glass) * (0.45 + 0.9 * lens);
		if (kind < 8) {
			float burns = kind == 7 ? brake : 0.0;
			glow = vec3(1.0, 0.02, 0.007) * glass * ((0.02 + 0.36 * dish) + burns * (0.3 + 2.2 * dish));
			glow += vec3(1.0, 0.14, 0.04) * glass * bulb * (1.6 + 7.0 * burns);
			glow *= sunk * (0.4 + 1.1 * lens);
			// The film shader looks for bright spots with few scattered reads, and a spot brighter than this one strews red dots
			// over the road beside the car.
			if (NO_DOTS > 0.5) glow /= pow(1.0 + pow(glow / 1.5, vec3(4.0)), vec3(0.25));
		} else if (kind == 8) {
			glow = vec3(1.0, 0.95, 0.86) * 3.0 * reverse * sunk;
		}
		// Each rib shows the cloud on the side that looks up.
		glow += SKY * sunk * (0.012 + 0.09 * shown * smoothstep(0.55, 0.9, rib) * smoothstep(1.0, 0.92, rib));
		// Wet glass: the cloud lies along its upper edge, torn where water runs over it.
		vec2 rill = Rills(p.xy, pixel, flow);
		glow *= 1.0 - 0.45 * RILLS * rill.x;
		glow += GLOSS * SKY * 0.3 * smoothstep(0.03, 0.045, off.y) * smoothstep(0.072, 0.06, off.y) * smoothstep(0.35, 0.6, clouds.x + 0.12 * sin(p.x * 31.0));
		glow += RILLS * SKY * 0.3 * rill.y;
		rough = 0.65;
	} else if (kind == 15) {
		// Slats over a hollow, which run into one dark face before they get as fine as a pixel.
		float each = (p.z + 1.36) / 0.0375, fine = fwidth(each);
		float slat = smoothstep(0.25 - fine, 0.25 + fine, abs(fract(each) - 0.5));
		base = mix(vec3(0.007), mix(vec3(0.0015), vec3(0.02), slat), 1.0 - smoothstep(0.15, 0.45, fine));
	} else if (kind == 16) {
		// Rays would answer with grain on so small a mirror.
		vec3 eye = normalize(Carry(i.View, worldX, worldY, carX, carY) + n * dot(i.View, i.Normal));
		glow = MIRROR_LIGHT * Lane(reflect(-eye, n), i.WorldPosition, SKY, 0.0);
	} else if (kind == 11) {
		if (grain < smoothstep(0.12, 0.42, turning)) discard;
	} else if (kind == 12) {
		float r = length(p.yz);
		float covered = Spokes(Angle(p), r, turning);
		if (r < 0.056) covered = 1.0;
		float whole = SMOOTH_SPIN * smoothstep(0.25, 0.5, turning);
		if (grain > mix(covered * smoothstep(0.12, 0.42, turning), 1.0, whole)) discard;
		// Between the spokes lie the disc and the dark of the wheel.
		base = mix(base, mix(vec3(0.03, 0.028, 0.026), vec3(0.005), smoothstep(0.13, 0.15, r)), whole * (1.0 - covered));
		metal *= mix(1.0, covered, whole);
	}

	// Water on all of it: beads, runs and threads near the eye, a smoother and darker skin from further off.
	vec4 water = !wheel && holds > 0.0 ? Water(p, n, pixel, flow, wind, true) : vec4(0.0);

	// Dirt. A film over all that is low, thick behind the wheels and over the tail, where the car's own wake lays it down.
	float mud = 0.0;
	if (wheel) {
		mud = holds * dirt * (0.32 + 0.5 * clouds.x);
		if (kind == 10) mud *= 0.55;
	} else {
		float cloud = clouds.x, streak = clouds.y, fine = grains.w;
		float low = smoothstep(0.98, 0.24, p.y);
		float fan = smoothstep(-0.12, 0.3, front) * exp(-max(front, 0.0) * 1.3) * smoothstep(0.4 + 0.3 * front, 0.08, p.y - 0.22);
		fan = max(fan, smoothstep(-0.12, 0.3, back) * smoothstep(0.72, 0.05, p.y - 0.22));
		// The wake lays a film over the tail, thickest low down and behind the wheels.
		float behind = smoothstep(0.35, 0.8, n.z);
		float tail = behind * mix(0.3, 1.0, smoothstep(1.02, 0.5, p.y)) * (0.32 + 0.5 * smoothstep(0.3, 0.7, clouds.w) + 0.35 * smoothstep(0.3, 0.7, abs(p.x)));
		float sill = smoothstep(0.5, 0.27, p.y) * (1.0 - behind);
		float film = low * low * mix(0.62, 0.36, behind) + 0.75 * sill + fan * 1.15 * (1.0 - 0.6 * behind) + tail;
		// Water from the lid and from under the lamps has washed a few crooked tracks through it.
		float track = p.x * 13.0 + 0.35 * sin(p.y * 23.0 + 5.0 * floor(p.x * 13.0)), lane = Hash(vec2(floor(track), 3.0));
		float ran = smoothstep(0.24, 0.1, abs(fract(track) - 0.5)) * step(0.62, lane) * smoothstep(0.5 + 0.2 * lane, 0.62 + 0.2 * lane, p.y);
		film *= 1.0 - 0.45 * behind * ran;
		// All of it wears a thin film, streaked back by the wind on the flanks and thicker along every joint, where water
		// brings it and a sponge does not reach.
		float joint = min(abs(p.z + 0.7), abs(p.z - 0.525)) + 10.0 * smoothstep(0.35, 0.6, max(behind, n.y));
		if (behind > 0.5) joint = min(joint, min(abs(p.y - 0.575), abs(abs(p.x) - 0.68)) + 0.02 * step(0.95, p.y));
		float veil = 0.12 + 0.3 * cloud * cloud + 0.22 * streak + 0.3 * smoothstep(0.035, 0.0, joint) * (0.4 + cloud);
		mud = clamp(film * (0.5 + 0.35 * cloud + 0.55 * streak) + veil * (1.0 - 0.55 * smoothstep(0.6, 0.9, n.y)), 0.0, 1.0);
		// Where it is thick it dries in grains.
		mud = holds * dirt * mix(mud, mud * (0.82 + 0.36 * fine), smoothstep(0.0022, 0.0009, pixel)) * 1.25;
		// Stones have chipped the paint to its primer on the nose and behind the wheels.
		if (kind == 1) {
			float struck = max(smoothstep(0.25, 0.8, -n.z), 0.8 * fan) * smoothstep(0.003, 0.0012, pixel);
			base = mix(base, vec3(0.1, 0.095, 0.09), struck * smoothstep(0.915, 0.94, fine) * smoothstep(0.42, 0.55, cloud));
		}
		// What the wheels throw at the car dries in no even veil: it climbs in tongues, highest close behind each wheel.
		if (ROAD_FILM > 0.0 && n.y < 0.5) {
			float ragged = 0.62 * (streak - 0.5) + 0.42 * (cloud - 0.5) + 0.2 * (clouds.w - 0.5);
			ragged *= 1.0 - 0.45 * behind;
			float reach = behind > 0.5 ? 0.57 + 0.12 * smoothstep(0.25, 0.7, abs(p.x))
				: 0.36 + 0.3 * smoothstep(0.3, 0.5, front) * exp(-max(front - 0.45, 0.0) * 1.1) + 0.32 * smoothstep(0.2, 0.45, back);
			float covers = smoothstep(reach + 0.09, reach - 0.13, p.y + ragged);
			mud = max(mud, holds * dirt * ROAD_FILM * (covers * mix(0.3, 1.45, smoothstep(0.41, 0.58, mix(0.6 * streak + 0.4 * cloud, 0.3 * streak + 0.7 * cloud, behind))) + 0.08 * smoothstep(reach + 0.5, reach, p.y + 1.6 * ragged)));
		}
		// Clods stick where the spray is thickest.
		float clods = smoothstep(0.5, 0.76, clouds.z + 0.42 * (film - 0.72)) * smoothstep(0.3, 0.9, film);
		mud = max(mud, min(holds, 1.2) * dirt * 1.25 * clods);
		// Splashes flung from the wheels.
		vec2 cell = floor(at * 85.0);
		vec3 seed = Hash3(cell);
		float spot = length(fract(at * 85.0) - 0.3 - 0.4 * seed.xy);
		float spots = smoothstep(0.24 * seed.z + 0.002, 0.1 * seed.z, spot) * step(1.0 - 0.32 * film * dirt, Hash(cell + 9.0)) * smoothstep(0.0045, 0.002, pixel);
		// Larger ones low down and round the arches, wide enough to be seen from behind.
		vec2 wide = at * 29.0;
		vec3 thrown = Hash3(floor(wide) + 31.0);
		float drop = length((fract(wide) - 0.3 - 0.4 * thrown.xy) * vec2(1.0, 0.8));
		spots = max(spots, smoothstep(0.06 + 0.17 * thrown.z * thrown.z, 0.04 + 0.1 * thrown.z * thrown.z, drop) * step(1.0 - 0.5 * film * dirt, Hash(floor(wide) + 57.0)) * smoothstep(0.012, 0.006, pixel));
		mud = max(mud, holds > 0.0 ? spots * 0.85 : 0.0);
	}
	// Rain keeps the roof, the lid and the arches' tops clean.
	if (!wheel && p.y > 0.8) mud *= 1.0 - 0.75 * smoothstep(0.5, 0.85, n.y);
	// The rear bumper's shelf and strip are wiped by the water that runs off the tail: much dirt there would only fray its edge.
	if (!wheel && p.z > 1.8 && p.y > 0.455 && p.y < 0.56) mud = min(mud, 0.2 + 0.2 * clouds.x);
	// Names and numbers are wiped before a stage, or nobody could read them.
	if (kind == 13 || kind == 9) mud *= p.y < 0.715 ? 0.4 : 0.65;
	// What a tyre has picked up beside the road fills its grooves first and flies off again on the tar.
	if (kind == 10) mud = max(mud, caked * (0.55 + 0.6 * clouds.x));
	// Where water runs it takes the dirt along.
	mud = clamp(mud, 0.0, 0.93) * (1.0 - 0.6 * water.w);
	vec3 earth = mix(vec3(0.05, 0.039, 0.029), vec3(0.118, 0.1, 0.08), smoothstep(0.25, 0.9, p.y));
	// Wet tar gives a greyer and paler dirt than a verge does.
	// Only where it lies thick: a thin veil of it would turn the red paint pink. Bare trim has no shade of its own below.
	float thick = ROAD_FILM * smoothstep(0.35, 0.8, mud);
	if (!wheel) earth = mix(earth, mix(vec3(0.13, 0.109, 0.083), vec3(0.18, 0.156, 0.124), smoothstep(0.25, 0.8, p.y)) * (kind == 1 || kind == 13 || kind == 9 ? 1.0 : 0.4), thick);
	// Wet earth is darker than dry, and nothing dries here.
	if (!wheel) earth = mix(earth, mix(vec3(0.05, 0.032, 0.018), vec3(0.085, 0.057, 0.034), smoothstep(0.25, 0.8, p.y)) * (0.75 + 0.5 * clouds.w), WASHED);
	// Letters and numbers have faded: neither their black nor their white is whole any more.
	if (kind == 13 || kind == 9) base = mix(base, vec3(0.17, 0.165, 0.15), 0.05 + 0.1 * clouds.x);
	// What is written on the tail is worn at its edges down to what lies below, and too fine to stay crisp from afar.
	if (kind == 13 && p.z > 1.8) {
		vec3 below = p.y < 0.72 ? vec3(0.3, 0.05, 0.014) : vec3(0.3);
		base = mix(base, below, clamp(0.4 * smoothstep(0.5, 0.75, 0.5 * (clouds.x + grains.w)) + 0.04 * smoothstep(0.002, 0.008, pixel), 0.0, 0.26));
	}
	if (kind == 9) {
		// The plate sits in a dark frame and hangs on two bolts.
		vec2 off = vec2(abs(p.x), p.y - 0.63);
		float rim = max(off.x - 0.209, abs(off.y) - 0.039), bolt = length(off - vec2(0.192, 0.0));
		base = mix(base, vec3(0.012), smoothstep(-0.5 * pixel, 0.5 * pixel, rim));
		base = mix(base, vec3(0.05), smoothstep(0.008 + 0.4 * pixel, 0.008 - 0.4 * pixel, bolt));
	}
	// Rain never washes a flat panel clean. Grey dirt stays in blotches, is drawn back by the wind behind what stands up, and
	// is thickest along the panel's edges.
	if ((kind == 1 || kind == 13) && n.y > 0.5 && p.y > 0.7 && GRIME > 0.5) {
		vec4 stain = Noise4(vec4(p.x * 3.1, p.x * 14.0, p.x * 31.0, p.x * 7.0), vec4(p.z * 2.3, p.z * 1.7, p.z * 5.0, p.z * 8.0));
		float edges = p.y > 1.0 ? smoothstep(0.4, 0.62, abs(p.x)) + smoothstep(1.2, 1.44, p.z) : smoothstep(0.45, 0.74, abs(p.x)) + smoothstep(-1.55, -1.9, p.z);
		float dirty = smoothstep(0.3, 0.8, 0.35 * stain.x + 0.3 * stain.y + 0.15 * stain.z + 0.2 * stain.w + 0.22 * edges);
		base = mix(base, base * vec3(0.5, 0.46, 0.4) + 0.012, (0.25 + 0.6 * dirty) * (kind == 13 ? 0.5 : 1.0));
	}
	// A thin wet film only stains what it lies on. It hides the paint where it is thick.
	float hides = mix(mud, mud * smoothstep(0.3, 0.72, mud), wheel ? 0.0 : WASHED);
	base = mix(base * mix(vec3(1.0), vec3(0.72, 0.62, 0.52), clamp(mud - hides, 0.0, 1.0)), earth, hides);
	rough = mix(rough, 0.5, smoothstep(0.1, 0.7, mud));
	metal *= 1.0 - mud;
	if (kind == 10) {
		// The film of water and grit on what has just left the road. It hangs on the ground's side, not on the wheel's, so it
		// stays there while the tyre rolls. The arch darkens the tyre above it and the road below, which makes it round.
		float down = normalize(i.Normal).y, r = length(p.yz), side = abs(p.x);
		float band = smoothstep(0.45, -0.1, down) * smoothstep(-1.0, -0.45, down);
		base = mix(base, vec3(0.062, 0.057, 0.05) * (0.6 + 0.8 * clouds.x), 0.8 * band);
		// Grooves round the tread, and across it while it turns slowly enough to be seen.
		float soft = 0.5 * fwidth(side) + 0.0005;
		float round_ = smoothstep(0.0045 + soft, 0.0045 - soft, side) + smoothstep(0.0075 + soft, 0.0075 - soft, abs(side - 0.0557));
		float across = smoothstep(0.0, 0.004, TYRE - r) * smoothstep(0.6, 0.15, turning);
		float tread = smoothstep(0.297, 0.301, r);
		base *= 1.0 - 0.85 * tread * max(round_, across) * (1.0 - 0.6 * caked);
		base *= 1.0 - 0.5 * smoothstep(0.075, 0.105, side) * tread;
		// Blocks and gaps in one, with the fine rings that worn edges and grit draw.
		if (ring) base *= 0.6 + 0.45 * Noise4(vec4(p.x * 420.0), vec4(3.0)).x;
		glow += SKY * 0.022 * band * band * tread * (1.0 - round_) * (1.0 - across);
		// Where it stands it sees nothing but its own shade.
		float stands = smoothstep(-0.35, -0.85, down);
		base *= 1.0 - WET_TYRE * mix(0.3, 0.92, smoothstep(-0.6, -0.95, down)) * (1.0 - 0.7 * caked);
		glow *= 1.0 - WET_TYRE * stands;
		// Above that the wet shoulders catch the light of the road.
		glow += WET_TYRE * SKY * 0.03 * smoothstep(0.07, 0.1, side) * smoothstep(-0.7, -0.1, down) * smoothstep(0.5, 0.1, down) * tread;
	} else if (wheel) {
		// The rim's last pixels go over into the tyre: a spinning edge gets no help from the frames before and would stand in steps.
		base *= 1.0 - 0.7 * FINE * smoothstep(0.2035 - 2.0 * pixel, 0.2035, length(p.yz));
	}

	if (!wheel && holds > 0.0) {
		lean += water.xyz * 0.4;
		base *= 1.0 - 0.18 * water.w;
		rough = mix(rough, 0.05, water.w);
		rough = mix(rough, max(0.06, rough * 0.62), 0.8);
		metal *= 1.0 - 0.6 * water.w;
		if (kind == 1 || kind == 13 || kind == 9) {
			// The lacquer and the water on it are a mirror of their own, drawn here: the raster frame has only the open sky to
			// mirror, which would lie as chalk over all of it. Pressed steel is never flat, so panels are bent a little more
			// than their mesh is: from top to bottom sky, the wood and the road, and the wood again to both sides.
			float upright = 1.0 - smoothstep(0.35, 0.8, abs(n.y));
			bool tail = n.z > 0.5 && p.z > 1.8;
			vec3 eye = normalize(Carry(i.View, worldX, worldY, carX, carY) + n * dot(i.View, i.Normal));
			vec3 bend = tail ? vec3(0.45 * p.x, 0.36 * smoothstep(0.55, 0.712, p.y) - 0.26 * smoothstep(0.712, 0.722, p.y) + 0.9 * smoothstep(0.915, 0.94, p.y), 0.0)
				: vec3(0.0, mix(0.42 * smoothstep(0.35, 0.95, p.y), 0.12, smoothstep(0.9, 1.0, p.y)) + 0.1 * sin(p.z * 3.1), 0.0);
			// The blisters over the wheels hang the other way and look at the verge more than at the sky.
			// The cabin's sides roll in towards the roof, so that the tops of the trees and the sky lie along their upper edge.
			bool blister = !tail && abs(p.x) > 0.8 && p.y < 0.8;
			bend.y = blister ? 0.25 * bend.y : bend.y + (tail ? 0.0 : 0.5 * smoothstep(1.08, 1.32, p.y));
			// Along the shoulder the panel turns up to the sky and right under the windows back to the wood, and the cant rail
			// turns up again: so the tree line runs the length of the car twice.
			bool flank = !tail && !blister && abs(n.x) > 0.6 && (p.z < 1.47 || p.y < 1.15); // not the wing's ends
			if (flank) {
				float turns = 0.3 * smoothstep(0.35, 0.8, p.y) + 0.7 * smoothstep(0.78, 0.89, p.y);
				turns = mix(turns, 0.08, smoothstep(0.93, 0.975, p.y)) + 0.8 * smoothstep(1.12, 1.3, p.y);
				bend.y = mix(bend.y, turns + 0.05 * sin(p.z * 3.1) + 0.025 * sin(p.z * 9.7 + 4.0 * p.y), TREE_LINE);
			}
			// The roof is bowed more than its mesh is, so that the wood lies dark along both its sides and the sky between.
			float roofed = smoothstep(1.02, 1.1, p.y) * smoothstep(0.35, 0.75, n.y);
			vec3 bowed = normalize(n + lean * 0.7 + upright * bend + roofed * vec3(mix(0.22, 0.85, TREE_LINE) * p.x, 0.0, 0.0));
			float edge = 1.0 - clamp(dot(bowed, eye), 0.0, 1.0), edge2 = edge * edge;
			// The film of water lies over the dirt too, so that dulls the mirror a little and does not end it.
			// The bonnet lies before the driver's eyes and stays dull.
			bool bonnet = p.z < -0.7 && n.y > 0.5;
			float mirror = ((tail ? 0.27 : bonnet ? 0.17 : 0.2) + 0.8 * edge2 * edge2 * edge) * (1.0 - (bonnet ? 0.6 : 0.45) * mud);
			// The plate hangs a little forwards and must stay legible.
			if (tail && abs(p.x) < 0.225 && p.y < 0.685 && p.y > 0.575) mirror *= 0.4;
			// Below the lamps' black joint the panel rolls in. A bright line there, thinner than a pixel, would flicker.
			if (tail) mirror *= 1.0 - 0.55 * smoothstep(0.69, 0.712, p.y) * step(p.y, 0.722);
			// What looks up is under one whole film of water. Rain dimples it, so that seen flat it takes far less of the sky than
			// a still one: the livery stays whole below. Its shine shows in thin runs.
			float top = smoothstep(0.35, 0.8, n.y) * step(0.8, p.y);
			float run = top > 0.5 ? Threads(p.x, p.z, 0.075, 0.55, flow) : Threads(tail ? p.x : p.z, p.y, 0.083, 0.5, -0.4 * flow) * step(tail ? 0.72 : 0.0, p.y) * (kind == 1 ? 1.0 : 0.0);
			// From afar the drops are points of light. Close by `Water` draws them whole.
			vec2 drops = top > 0.0 ? vec2(0.0) : Drops(tail ? p.xy : p.zy, 0.042, 0.34, pixel);
			drops.x *= smoothstep(0.003, 0.007, pixel);
			mirror = mix(mirror, min(mirror, mix(0.4, 0.3 - (kind == 13 ? 0.12 : 0.0), roofed)) + 0.3 * top * max(run, 0.5 * water.w) * i.Attributes[1].w, top);
			base *= 1.0 - 0.1 * top;
			// Water stands on the tail in sheets that hang from its edges and end in tongues. A sheet is smooth and mirrors crisply;
			// where dirt lies thick there is none. Its slope bends what it shows.
			float sheet = 0.0;
			vec2 rill = vec2(0.0);
			if (tail) {
				// The plate stays free of both, or nobody could read it.
				bool plate = abs(p.x) < 0.225 && p.y > 0.58 && p.y < 0.68 && kind != 1;
				float x = p.x + 0.02 * sin(p.y * 17.0 + 4.0 * p.x);
				vec4 hung = Noise4(vec4(x * 6.1, x * 6.1, x * 17.0, x * 2.3), vec4(p.y * 2.6 + 0.12 * flow, p.y * 2.6 + 0.12 * flow + 0.1, p.y * 3.1, p.y * 1.7 + 3.0));
				float thick = 0.5 * hung.x + 0.25 * hung.z + 0.25 * hung.w;
				sheet = GLOSS * smoothstep(0.42, 0.56, thick + 0.12 * smoothstep(0.86, 0.94, p.y)) * (1.0 - 0.75 * smoothstep(0.35, 0.8, mud)) * (kind == 1 ? 1.0 : plate ? 0.0 : 0.22);
				// The badge would drown in a bright one.
				sheet *= 1.0 - 0.8 * smoothstep(0.16, 0.08, abs(p.x - 0.6)) * smoothstep(0.07, 0.04, abs(p.y - 0.645));
				bowed = normalize(bowed + GLOSS * sheet * vec3(0.25 * (hung.z - 0.5), 0.9 * (hung.x - hung.y) + 0.22 * (hung.z - 0.4), 0.0));
				base *= 1.0 - 0.35 * sheet;
				mirror += (0.34 - 0.3 * mirror) * sheet;
				rill = RILLS * Rills(p.xy, pixel, flow) * (kind == 1 ? smoothstep(0.42, 0.56, p.y) : plate ? 0.0 : 0.3);
			}
			if (flank) {
				// Water runs down the flank and is driven back as it goes.
				rill = TREE_LINE * RILLS * Rills(vec2(p.z - mix(0.05, 0.7, wind) * p.y, p.y), pixel, flow) * (kind == 1 ? smoothstep(0.3, 0.45, p.y) * smoothstep(1.0, 0.9, p.y) : 0.3) * vec2(0.8, 0.4);
				mirror = max(mirror, 0.3 * TREE_LINE * (1.0 - 0.6 * mud));
			}
			vec3 way = reflect(-eye, bowed);
			vec3 seen = Lane(way, i.WorldPosition, SKY, roofed > 0.0 ? mix(mix(0.17, 0.13, GLOSS), 0.06, TREE_LINE) : tail ? mix(0.05, mix(0.12, 0.06, WASHED), wind) * (1.0 - 0.7 * sheet) : bonnet ? mix(0.03, 0.1, wind) : mix(mix(0.02, 0.045, wind), 0.075, TREE_LINE));
			// Fresh water shows the bright brighter and the dark darker than a film of dust would.
			if (!bonnet) seen *= mix(mix(0.3, tail ? 1.15 : 1.45, smoothstep(0.1, 0.5, seen.g)), 0.85, 0.6 * roofed);
			seen = mix(seen, SKY * mix(0.7, 1.3, run), top * mix(0.15 * (1.0 - roofed), 0.9, run));
			// Haze between the trunks would lie on the red as chalk: there the mirror shows cloud or dark wood and little between.
			if (tail || blister) seen *= mix(1.0, mix(0.35, 1.15, smoothstep(0.16, 0.5, seen.g)), WASHED);
			// White paint shows a mirror only where the mirrored thing is dark: there it is grey, and under the sky it is white.
			if (!tail && !bonnet && !blister) base *= mix(1.0, mix(kind == 1 ? 0.58 : 0.85, 1.0, smoothstep(0.1, 0.42, seen.g)), TREE_LINE * max(roofed, flank ? 1.0 : 0.0));
			// The lid lies at the foot of the rear glass and shows that, dark, to an eye behind it. Only what stands up from it,
			// beads and runs, reaches the sky.
			float foot = top * step(1.4, p.z) * step(p.y, 1.1) * smoothstep(0.75, 0.9, n.y) * smoothstep(0.1, 0.5, eye.z);
			seen = mix(seen, vec3(0.055, 0.06, 0.06), 0.85 * foot * (1.0 - max(run, water.w)));
			// The bumper's shelf lies at the foot of the tail and mirrors that, with the lamps in it.
			if (p.z > 1.8 && p.y < 0.56 && n.y > 0.4) {
				float lamp = smoothstep(0.16, 0.04, abs(abs(p.x) - 0.6));
				seen = mix(vec3(0.09, 0.013, 0.006), vec3(0.5, 0.02, 0.01), lamp * (0.35 + brake));
			}
			// A drop holds the bright cloud in its upper rim and shades the paint at its lower one.
			float rim = dot(water.xyz, upright > 0.5 ? vec3(0.0, 1.0, 0.0) : vec3(0.0, 0.0, 1.0)) * water.w;
			float side = upright * abs(water.x) * water.w;
			seen += SKY * (0.85 * smoothstep(0.2, 0.55, rim) + 0.35 * smoothstep(0.3, 0.6, side));
			base *= 1.0 - 0.4 * smoothstep(0.1, 0.5, -rim) * (1.0 - mud);
			coat = seen * mirror * i.Attributes[1].w;
			// The arches lean back under the whole cloud: a full mirror of it would hide their red.
			if (blister) coat *= mix(0.36, 0.1 + 0.2 * smoothstep(0.45, 0.65, 0.6 * clouds.x + 0.4 * clouds.w), WASHED);
			else if (p.z > 1.4 && p.y < 1.1) coat *= mix(1.0, 0.75, WASHED * top);
			// Dirt under the water and the wind that tears it leave no bar whole from side to side.
			float torn = 1.0;
			if (p.z > 1.75) {
				vec4 rags = Noise4(vec4(p.x * 5.3, p.x * 13.0, p.x * 2.9, 0.0), vec4(p.y * 9.0 + 4.0, p.y * 14.0, p.y * 3.0 + 0.05 * flow, 0.0));
				torn = mix(1.0, mix(0.12, 1.0, smoothstep(0.42, 0.64, 0.45 * rags.x + 0.25 * rags.y + 0.3 * rags.z)) * (1.0 - 0.6 * mud), TORN);
				coat *= mix(1.0, torn, smoothstep(0.2, 0.5, seen.g));
			}
			// A far drop is clear: it darkens the paint in its crown and holds a little sky in its foot.
			drops.x *= kind == 1 ? 1.0 : 0.4;
			base *= 1.0 - 0.5 * drops.x * (1.0 - drops.y);
			coat *= 1.0 - 0.6 * drops.x * (1.0 - drops.y);
			coat += SKY * (0.13 * run * (1.0 - top) + 0.13 * drops.x * drops.y) * mix(0.35, 1.0, smoothstep(0.45, 0.8, p.y)) * i.Attributes[1].w;
			base *= 1.0 - mirror;
			base *= 1.0 - 0.6 * rill.x;
			coat = coat * (1.0 - 0.5 * rill.x) + SKY * 0.42 * rill.y * i.Attributes[1].w;
			// The rolled edges of the boot lid and of the roof catch the sky in one line, never thinner than a pixel.
			float thin = fwidth(p.y), turned = fwidth(n.y);
			float lid = step(1.895, p.z) * step(0.92, p.y) * (1.0 - smoothstep(0.12, 0.12 + turned, abs(n.y - 0.72)));
			float roof = step(1.43, p.z) * step(p.z, 1.5) * (1.0 - smoothstep(0.007, 0.007 + 1.2 * thin, abs(p.y - 1.343)));
			// So does the outer lip of the bumper's shelf. Beads break the line and the wind tears it.
			float lip = step(1.8, p.z) * step(p.y, 0.56) * step(0.44, p.y) * (1.0 - smoothstep(0.14, 0.14 + turned, abs(n.y - 0.7)));
			float line = 0.6 * max(max(lid, roof), 0.5 * lip * (0.4 + 0.6 * sin(p.x * 7.0 + 1.0) * sin(p.x * 19.0))) * (0.3 + 0.65 * smoothstep(0.35, 0.65, clouds.x + 0.16 * sin(p.x * 13.0 + 1.0)) + 0.5 * water.w);
			// Water stands on the bumper's rounded shelf in pools, each with the cloud in it.
			float shelf = p.z > 1.8 && p.y < 0.56 && p.y > 0.44 ? smoothstep(0.25, 0.5, n.y) * smoothstep(0.93, 0.7, n.y) : 0.0;
			float pools = smoothstep(0.42, 0.56, 0.6 * clouds.x + 0.2 * clouds.w + 0.2 * (0.5 + 0.5 * sin(p.x * 9.0 + 2.0)));
			line = max(line * mix(1.0, torn, 0.8), GLOSS * 0.42 * shelf * pools);
			coat += SKY * 1.3 * line;
			base *= 1.0 - line;
			rough = 0.65;
			// The tail lamps redden what is round them: the paint, the plate and most of all the shelf below.
			if (p.z > 1.8) {
				vec2 to = vec2(abs(p.x) - 0.59, (p.y - 0.8) * 0.8);
				float near = exp(-dot(to, to) * 34.0) * (n.y > 0.4 ? 1.6 * step(p.y, 0.6) : 0.5);
				coat += (base * 0.5 + 0.02) * vec3(1.0, 0.045, 0.02) * near * (0.42 + 0.8 * brake);
			}
		}
	} else if (wheel) {
		rough *= 0.7;
	}
	// Lamp dishes, tyres, hubs and what lies in the wells send no rays of their own: they are the places whose light goes
	// from wall to wall the longest, and none of them shows a picture of anything.
	// The frame lights an upright panel nearly as well as the roof. Here it has dark wood before it and wet road below, so it
	// gets far less, less still low down, and least of all in folds, under the wing and in the gaps.
	if (kind == 1 || kind == 13 || kind == 9) {
		float open = smoothstep(-0.3, 0.95, n.y), high = smoothstep(0.2, 1.25, p.y), clear = i.Attributes[1].w;
		float light = mix(mix(0.33, 0.5, high), mix(0.42, 0.31, smoothstep(1.02, 1.1, p.y)), open) * mix(0.5, 1.0, smoothstep(0.15, 0.95, clear));
		// The tail looks back down the open road.
		light = mix(light, max(light, 0.62), smoothstep(0.5, 0.9, n.z) * step(p.y, 0.95));
		// Under white cloud a face takes light by how much of the sky it sees: the roof all, the tail half, what looks down none.
		light *= mix(1.0, mix(0.62, p.z < -0.7 ? 1.0 : 1.3, smoothstep(0.0, 0.9, n.y)) * mix(0.25, 1.0, smoothstep(0.24, 0.5, p.y)), FACES);
		if (kind == 9) light *= 1.0 + 0.45 * FACES;
		float flank = SIDES * smoothstep(0.6, 0.85, abs(n.x)) * smoothstep(0.75, 0.4, abs(n.y));
		light *= mix(1.0, mix(0.62, 0.82, smoothstep(0.45, 1.25, p.y)), flank);
		// A dull film scatters light to all sides, so dirt stays in sight where wet paint is all but black.
		light *= 1.0 + 0.9 * thick * (1.0 - WASHED) * smoothstep(0.7, 0.3, n.y);
		coat *= mix(1.0, mix(0.3, 1.0, smoothstep(0.24, 0.48, p.y)), FACES);
		base *= light;
		coat *= mix(0.6, 1.0, smoothstep(0.15, 0.95, clear));
	}
	if (kind == 3 || kind == 5 || kind == 10 || kind == 12 || kind == 14 || i.Attributes[1].w < 0.5) rough = max(rough, 0.65);

	// The arch's edge is a black strip of rubber, so that the painted lip above it is thin.
	if (kind == 1 && abs(p.x) > 0.8) {
		float lip = length(vec2(abs(p.z) - 1.27, max(p.y - 0.33, 0.0)));
		float strip = smoothstep(0.388 + 0.5 * pixel, 0.388 - 0.5 * pixel, lip);
		base = mix(base, vec3(0.008), strip);
		coat *= 1.0 - 0.85 * strip;
	}

	// The shut lines are black. The cast shade knows the car alone, not the dark road that the bumper hangs over, nor that
	// the foot of the tail and the bumper's shelf mostly see each other's dirt.
	if ((kind == 1 || kind == 13 || kind == 9) && p.z > 1.3) {
		float shade = n.z > 0.2 ? 1.0 - 0.92 * Hatch(p, pixel) : 1.0;
		if (p.z > 1.85 && p.y > 0.548 && n.z > 0.4) shade *= mix(0.45, 1.0, smoothstep(0.548, 0.63, p.y));
		if (p.z > 1.85 && p.y < 0.56 && n.y > 0.4) shade *= mix(0.4, 0.85, smoothstep(0.0, 0.1, p.z - 1.915 - 0.02 * (1.0 - p.x * p.x * 2.163)));
		if (p.z > 1.75 && p.y < 0.46 && n.y < 0.4) shade *= mix(0.3, 0.95, smoothstep(0.33, 0.45, p.y));
		base *= shade;
		glow *= shade;
		coat *= shade;
	}
	// Some metres of rain lie before the car, and no black behind them is quite black.
	if (p.y > 0.55 && !wheel && kind != 3 && kind != 5) coat += SKY * (kind == 0 || kind == 4 || kind == 18 ? 0.028 : 0.006) * (0.5 + 0.5 * wind);
	// The wheels' mist hangs behind the tail, thickest low down. RallyWeather draws most of it.
	if (n.z > -0.2 && p.z > 1.4) {
		float mist = mix(0.035, 0.01, WASHED) * wind * smoothstep(0.95, 0.3, p.y);
		base *= 1.0 - mist;
		coat = mix(coat, SKY * 0.5, mist);
	}
	o.Albedo = base;
	o.Normal = normalize(i.Normal + Carry(lean, carX, carY, worldX, worldY));
	o.Roughness = clamp(rough, 0.05, 1.0);
	o.Metalness = metal;
	// The raster frame lights a flank as evenly from below as from above; the road under it is dark, and so is the wood
	// beside it.
	o.Occlusion = i.Attributes[1].w * (wheel ? 1.0 : mix(0.42, 0.88, smoothstep(-0.45, 0.6, n.y + 0.5 * (p.y - 0.6))));
	o.Specular = 1.0;
	o.Emissive = glow * (1.0 - 0.7 * mud) + coat;
	o.Alpha = 1.0;
}
]]

-- Glass is drawn over the picture and sees no rays, so it brings the wood and the white sky it mirrors along.
Paint.GlassSource = SHARED
	.. [[
#pragma parameter vec3 sky = 0.62, 0.66, 0.68

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	int kind = int(i.Attributes[0].w + 0.5);
	vec3 p = i.Attributes[2].xyz;
	vec3 n = normalize(i.Attributes[3].xyz);
	vec3 carX = dFdx(p), carY = dFdy(p), worldX = dFdx(i.WorldPosition), worldY = dFdy(i.WorldPosition);
	float pixel = max(length(fwidth(p)), 1e-5);
	vec4 water = Water(p, n, pixel, flow, wind, false);
	vec3 normal = normalize(i.Normal + Carry(water.xyz, carX, carY, worldX, worldY) * 0.9);
	// Panes are drawn from both sides and the engine hands over the outer face's normal, so it is turned to the eye here.
	bool inside = dot(i.Normal, i.View) < 0.0;
	bool screen = kind == 21;
	if (screen && inside) discard;
	if (inside) normal = -normal;
	float facing = clamp(dot(normal, i.View), 0.0, 1.0);
	float mirror = 0.04 + 0.96 * pow(1.0 - facing, 5.0);
	// Two faces of a pane mirror nearly twice as much as one. From the seats they mirror the dark cabin, which hides little.
	mirror = inside ? mirror * 0.25 : min(1.0, mirror * 1.8);
	vec2 at = abs(n.x) > 0.6 ? p.zy : p.xy;
	vec4 clouds = Clouds(vec4(at.x * 14.0, at.x * 24.0, 0.0, 0.0), vec4(at.y * 14.0, at.y * 3.0, 0.0, 0.0));
	float film = dirt * (0.08 + 0.3 * smoothstep(0.55, 0.8, clouds.x));
	if (kind == 2 && n.z > 0.3) {
		// The rear wiper keeps a fan clear in the dirt that the wake lays on the rest.
		vec2 off = vec2(p.x, (p.y - 0.948) / 0.73);
		float far = length(off), soft = 0.012 + pixel;
		float fan = smoothstep(0.43 + soft, 0.43 - soft, far) * smoothstep(0.035 - soft, 0.035 + soft, off.y);
		// Thicker to the pane's edges, and pushed up in a seam where the blade turns back.
		float side = smoothstep(0.3, 0.62, abs(p.x)) + smoothstep(1.2, 1.31, p.y);
		float seam = smoothstep(0.012 + pixel, 0.003, abs(far - 0.437)) * smoothstep(0.0, 0.06, off.y);
		film = mix(dirt * (0.6 + 0.9 * clouds.y + 0.4 * side), film * 0.25, fan) + 0.6 * dirt * seam * (0.4 + clouds.x);
	}
	vec3 glare = vec3(0.015) * mirror;
	vec2 rill = vec2(0.0);
	if (!inside) {
		// The panes mirror the road as the paint does. The rear one is bent more than its mesh is, so that the wood stands
		// in its foot and at both sides, with the cloud between.
		vec3 eye = normalize(Carry(i.View, worldX, worldY, carX, carY) + n * dot(i.View, i.Normal));
		vec3 bent = n + water.xyz * 0.9;
		if (kind == 2 && n.z > 0.3) {
			bent += vec3(0.5 * p.x, mix(-0.62, -0.1, smoothstep(0.95, 1.3, p.y)), 0.0);
			mirror = max(mirror, 0.17);
		}
		// The side panes lean in, and more so to their upper edge, where they reach the sky over the trees.
		if (kind == 2 && abs(n.x) > 0.6) {
			bent.y += TREE_LINE * 0.75 * smoothstep(1.02, 1.3, p.y);
			mirror = max(mirror, 0.2 * TREE_LINE);
		}
		// Two bent panes with a film of dirt and water on them show it dim and without an edge, the more so the faster it goes by.
		glare = Lane(reflect(-eye, normalize(bent)), i.WorldPosition, sky, kind == 2 ? mix(mix(0.06, 0.12, wind), mix(0.045, 0.045 + 0.06 * smoothstep(0.002, 0.006, pixel), FINE), TREE_LINE) : 0.0);
		if (kind == 2) glare = mix(glare, sky * 0.42, 0.1);
		glare *= mirror;
		if (kind == 2 && n.z > 0.3) {
			// Light falls in through the pane on the cage right behind it, whose tubes cross there. The frame has no light that does.
			vec3 tube = vec3(0.0);
			for (int k = 0; k < 4; ++k) {
				float s = (k & 1) == 0 ? 1.0 : -1.0;
				vec3 from = k < 2 ? vec3(0.5 * s, 0.66, 1.4) : vec3(0.52 * s, 0.62, 1.45), way = (k < 2 ? vec3(-0.5 * s, 1.24, 0.6) : vec3(0.535 * s, 1.285, 0.53)) - from;
				// How far the ray through the pane passes above the tube's middle.
				vec3 over = normalize(cross(way, eye));
				over *= over.y < 0.0 ? -1.0 : 1.0;
				float off = dot(p - from, over) / 0.0195, soft = pixel / 0.0195;
				vec3 cut = cross(way, over);
				float along = dot(way, p - eye * dot(p - from, cut) / dot(eye, cut) - from) / dot(way, way);
				tube += smoothstep(1.0 + soft, 1.0 - soft, abs(off)) * step(0.0, along) * step(along, 1.0) * mix(0.012, 0.085, smoothstep(-0.2, 0.9, off));
			}
			// Where the pane shows the sky it hides them.
			glare += sky * min(tube, vec3(0.1)) * (1.0 - 0.6 * min(film, 1.0)) * smoothstep(0.09, 0.03, glare.g);
			vec2 drops = Drops(p.xy, 0.036, 0.36, pixel);
			drops.x *= smoothstep(0.003, 0.007, pixel);
			glare *= 1.0 - 0.6 * drops.x * (1.0 - drops.y);
			glare += sky * (0.1 * drops.x * drops.y + 0.05 * Threads(p.x, p.y, 0.09, 0.4, 0.3 * flow));
			// Each run has washed its way clean of dirt.
			rill = RILLS * Rills(p.xy + vec2(0.31, 0.0), pixel, flow);
			film *= 1.0 - 0.8 * max(rill.x, rill.y);
			glare *= 1.0 - 0.65 * rill.x;
			glare += sky * 0.3 * rill.y;
		}
	}
	if (screen) {
		// The two wipers keep the glass clear but for its corners.
		vec2 left = vec2(p.x + 0.3, p.y - 0.93), right = vec2(p.x - 0.32, p.y - 0.93);
		float wiped = min(length(left * vec2(1.0, 1.9)), length(right * vec2(1.0, 1.9)));
		film *= mix(0.25, 1.6, smoothstep(0.5, 0.56, wiped));
	}
	if (kind == 4) film *= 0.4;
	if (kind == 2) {
		// Dirt is dull and hides what the pane shows. The wing and the frame shade the pane's upper edge.
		glare *= 1.0 - 0.6 * ROAD_FILM * min(film, 1.0);
		if (n.z > 0.3) glare *= mix(1.0, mix(0.4, 1.0, smoothstep(1.32, 1.2, p.y)), SIDES);
	}
	float body = kind == 4 ? 0.05 : (inside ? 0.1 : kind == 2 && n.z > 0.3 ? 0.18 : 0.28);
	if (screen) body = 0.2;
	float alpha = clamp(mix(body, 1.0, mirror) + film * (kind == 2 && n.z > 0.3 ? 0.35 + 0.25 * ROAD_FILM : 0.35) + water.w * 0.12 + 0.25 * rill.x, 0.0, 1.0);
	o.Albedo = mix(i.Attributes[0].rgb, vec3(0.13, 0.112, 0.092), min(film * 0.8, 1.0));
	o.Emissive = glare / max(alpha, 0.05) + (kind == 4 ? vec3(1.0, 0.93, 0.8) * 0.015 : vec3(0.0));
	o.Normal = normal;
	o.Roughness = 0.08;
	o.Occlusion = inside ? 0.25 : 0.6;
	o.Specular = inside ? 0.0 : 0.5;
	o.Alpha = alpha;
}
]]

return Paint
