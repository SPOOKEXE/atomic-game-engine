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
const float GLOSS = 1.0; // the cloud lies in the lamps' wet glass
const float RILLS = 1.0; // drops and runs wide enough to be seen from behind the car
const float GRIME = 1.0; // the bonnet and the roof are stained, never one even tone
const float MIRROR_LIGHT = 0.28; // how bright the glass of the door mirrors is; 0.5 stands out of the picture like a lamp
const float NO_DOTS = 1.0; // lamps no brighter than the film shader can bear
const float CALM_RIMS = 1.0; // rubber strips seen edge-on do not break into dots along the car's outline
const float ROAD_FILM = 1.0; // grey road dirt climbs the flanks behind the wheels and the tail, ragged at its upper edge
const float WASHED = 1.0; // the rain wets the dirt, dark and brown, and keeps the paint between it deep and shining; 0 is a dry pale film
const float TREE_LINE = 1.0; // the panes show one clear line between the dark wood and the sky; 0 is an even grey
const float SIDES = 1.0; // the wing and the frame shade the rear pane's upper edge
const float SPIN_HAZE = 1.0; // a wheel at speed is a dark see-through haze with fine rings and a soft rim; 0 is a clean gold plate
const float ROOF_OVER_TAIL = 1.0; // the roof takes more of the sky and the tail less, so that the car is lit from above
const float SMOOTH_SPIN = 1.0; // spokes at speed are one even blur and no pattern of dots
const float FINE = 1.0; // what is finer than a drawn pixel goes over into what lies beside it: rubber seen from the side, twigs in the panes, the rim's edge
const float CREW = 1.0; // two helmets and seats behind the rear pane
const float SPLASHED = 1.0; // wet dirt over the lower half, highest behind the wheels
const float MIRROR = 0.95; // how much the paint mirrors along its face; straight on it is a twelfth
const float WET_EDGES = 0.42; // the cloud in the film of water that hangs over every rolled edge: lid, shoulder, arches, bumper
const float ROAD_SHADE = 0.5; // light at the sills, against that at the shoulder
const float DEEP_WHEELS = 1.0; // dark hub, dirt to the rim, a lit lip and the arch's shade
const float JOINTS = 1.0; // round every shut line the panels fall away into shade and hold wet dirt
const float SHEEN = 1.0; // the film of rain mirrors the sky at flat angles, with a clear edge between cloud and wood; 0 is a dull mirror
const float BEADED = 1.0; // that mirror is broken by beads and by runs, as large as the eye behind the car can make out
const float DEPTH = 1.0; // no grey lies on what stands upright: deep colour, wet earth nearly black, black gaps and sills
const float READS = 1.0; // stripes, names and numbers mirror less than the paint round them, or the sky would wash them out
const float DIM_BEADS = 0.5; // how bright a bead on red or dark paint is against one on white, or the tail looks snowed on; the largest beside the lamps stay bright
const float WIDE_ROOF = 1.0; // beads spread what the roof and the scoop mirror, so wood goes over into sky without an edge
const float WET_SIDES = 1.0; // the lower doors mirror the bright wet road at flat angles; 0 leaves them dull
const float WET_ROOF = 1.0; // water lies on the roof in long uneven sheets that shine, and between them it beads and stays dull; 0 is one even gloss
const float TAIL_FILM = 1.0; // road water hangs on the tail and takes the edge off what is written there; 0 leaves it wiped
const float DARK_TREAD = 1.0; // the tread is black and shines only where one looks along it; 0 is an even grey on its ribs
const float BUILT_UP = 1.0; // dirt lies thick behind the wheels and runs down from lips, lamps and plate; 0 is an even speckle
const float CABIN = 1.0; // the rear pane shows a dark cabin with seats, helmets and the cage's cross; 0 mirrors a pale cloud over them
const float DIM_CAGE = 1.0; // the cage behind the rear pane is a little brighter than the seats, round, with a lit upper edge; 0 is a pale cross
const float RIM_SMEAR = 1.0; // a wheel at speed has no lip of its own: its edge goes over into the tyre and its dirt is drawn out along the turn
const float LAMP_DIRT = 1.0; // road film, drops and a dirty foot on the tail lamps; 0 is glass that has just been wiped
const float PLATE_DIRT = 1.0; // splashes hide part of the plate's letters
const float SOFT_FOOT = 1.0; // the tail's lower edge sinks into the dark under the car; 0 leaves a pale line there
const float LACQUER = 1.0; // roof and flanks show wood against sky, moving as the car turns; 0 is a dull even mirror
const float DIRECTED = 1.0; // what stands upright is clearly darker than what looks up; 0 is an even light
const float GLINTS = 1.0; // a bead is dark with one small bright point; 0 is a pale dot
const float PANE_WOOD = 1.0; // wood and sky pass over the rear pane
const float SOAKED = 1.0; // the dirt is wet through: dark, glossy, thin enough for the paint to show, with washed ways in it; 0 is dusty
const float OWN_SHADE = 1.0; // arches, shut lines and sills sink into the car's own shade
const float SKY_EDGE = 1.0; // a thin line of cloud on the roof's edge and on the shoulder
const float BOARDS = 1.0; // the door's number board and the tail's plate keep their own light, black on white; 0 lets shade and mirror swallow them
const float LAMPS_BLOOM = 1.0; // the tail lamps have a wide hot core and redden the wet paint round them
const float FORM = 1.0; // the flank is darker under the shoulder, so that the bright line stands out
const float CLEAR_SKY = 1.0; // roof and lid mirror one bright field of sky that ends softly at the dark wood; 0 is an even grey
const float DEEP_SIDES = 1.0; // white cloud lies on what looks up, and what stands upright is dark
// How much of the sky over the road behind the rear glass throws back in its upper part, added to the crew and the cage behind
// it; 0 leaves an evenly dark pane.
const float PANE_SKY = 0.13;
// How much of the wood itself the rear pane throws back, up to its edges: dark trunks with a little haze between them.
const float PANE_TRUNKS = 0.11;
const float LID_SOFT = 1.0; // the sky on the lid ends softly along the panel; 0 leaves it the wood's ragged edge
// How much the wet roof takes of the sky before it, also over stripes and number; 0 leaves them one strong colour, as if dry.
const float ROOF_SKY = 0.16;
// How much less light the roof's outer edges get where they mirror the wood. The number and the stripes keep theirs.
const float ROOF_WOOD = 0.25;
// How much of the paint the road's wet film covers on tail and sides, over all the dirt above; 0 leaves them as if just washed.
const float ROAD_COAT = 0.74;
const float WET_LID = 0.27; // how bright the sky lies in the water that stands on the lid, seen from behind the car; 0 leaves the lid's even red
const float LID_DEEP = 0.22; // how much darker the wet paint between that water is
const float TAIL_LIT = 1.0; // the tail is lighter under its lip and unevenly dark further down; 0 is one even red
const float TAIL_HAZE = 0.022; // the light in the road water that hangs over the letters and the paint round them
const float TAIL_SEAMS = 0.55; // shade under the tail's lip, under its lamps and in the tailgate's gap
const float ARCH_WORN = 1.0; // the arches are as dirty as the paint round them, darker at their feet and in the gap to the body
const float EDGE_BROKEN = 0.58; // the bright line along the shoulder and the pillars comes and goes
const float LAMP_CELLS = 1.0; // each tail lamp is a lit cell of its own, red down to its foot, with dirt only there and in the corners; 0 is one lit spot under a film
const float LAMP_FRAME = 0.006; // metres of black that each cell has inside its edge, more from afar so that a coarse picture keeps it
const float LAMP_GLINT = 0.75; // how bright the one patch of sky on each lamp is
const float LAMP_HALO = 0.5; // the red that a lamp throws on the paint right beside its frame
const float LETTERS_HOLD = 0.65; // how much of the wear and the film the name between the lamps is spared, so that no letter fades out; 0 spares none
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
	// At speed a panel shows them smeared along the wood and not one after the other, or it would flicker.
	spire = mix(0.35, spire, near * (1.0 - 0.8 * smoothstep(0.17, 0.25, blur)));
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

// The same road as a flat panel full of beads mirrors it: each bead looks another way, so the wood's outline is spread wide.
// `Lane` draws that outline spire by spire, which on a roof is a ragged edge from one side to the other.
vec3 Spread(vec3 way, vec3 sky) {
	float level = max(length(way.xz), 0.001), rise = way.y / level, open = 0.0;
	vec4 stand = way.z > 0.0 ? woodBack : vec4(woodFore, -woodBack.z, 0.0);
	for (int k = -2; k <= 2; ++k) {
		float leaves = way.x / max(abs(way.z), 0.004) + 0.12 * float(k), lean = leaves - stand.z, longer = sqrt(1.0 + leaves * leaves);
		vec2 run = vec2(Meets(12.0, -lean, stand.w), Meets(12.0, lean, -stand.w));
		// The inner side of a bend goes out of sight little by little.
		vec2 seen = smoothstep(0.0, 0.08, vec2(lean * lean) + 48.0 * vec2(stand.w, -stand.w));
		vec2 tops = 12.0 * stand.xy * seen / max(run * longer, 6.0);
		open += 0.2 * smoothstep(-0.2, 0.2, rise - max(tops.x, tops.y));
	}
	// A third of the light comes from the open sky above, whichever way the panel looks.
	return mix(vec3(0.05, 0.058, 0.05), sky * (0.85 + 0.9 * smoothstep(0.05, 1.6, rise)), mix(0.33, 1.0, open));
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

// The rain that stands on a face, for an eye too far off to see single beads. x: beads, y: the light foot of each, z: the
// clear track that a run has left. `at` is in metres with y down the way the water goes, and `size` how wide and long a pixel
// is there: on a roof seen from behind it is five times as long as wide. The cells follow it in steps of one size each, so
// that they keep their place on the car.
vec3 Skin(vec2 at, vec2 size, float share) {
	vec2 cell = vec2(0.037, 0.037 * clamp(exp2(floor(log2(max(size.y / max(size.x, 1e-5), 1.0)) + 0.5)), 1.0, 8.0));
	vec3 seen = vec3(0.0);
	// They gather in some places and leave others bare.
	float gather = 0.5 + 0.5 * sin(at.x * 6.0 + 1.0 + 2.0 * sin(at.y * 4.0)) * sin(at.y * 7.0 + 1.7 * sin(at.x * 8.0));
	for (int layer = 0; layer < 2; ++layer) {
		// Many small ones and a few large, of which some have run together.
		vec2 room = cell * (layer == 0 ? 1.0 : 2.1), q = at / room + float(layer) * vec2(0.5, 3.4);
		q.y += Hash(vec2(floor(q.x), 5.0 + float(layer)));
		vec2 c = floor(q);
		vec3 seed = Hash3(c + 61.0 + 40.0 * float(layer));
		if (Hash(c + 19.0) > share * (layer == 0 ? 0.25 + 1.1 * gather * gather : 0.5)) continue;
		float big = seed.z * seed.z * seed.z;
		vec2 drawn = max(vec2(mix(0.1, 0.3, big)), 0.7 * size / room);
		vec2 off = (q - c - mix(vec2(0.3), vec2(0.7), seed.xy)) / drawn, twin = vec2(1.3 * (seed.x - 0.5), 0.9 + 0.8 * seed.y);
		float apart = big > 0.2 ? min(length(off), length(off - twin) * 1.25) : length(off);
		float here = smoothstep(1.25, 0.55, apart) * mix(0.25, 1.0, seed.z * seed.z);
		seen.x = max(seen.x, here);
		seen.y = max(seen.y, here * smoothstep(-0.1, 0.7, off.y));
	}
	// Runs wind, start and end anywhere, and no two are as wide. One is a ridge: the cloud lies along one side of it.
	// Seen flat they are drawn long, or the view would press their windings into scribble.
	float lane = 0.13, flat_ = cell.x / cell.y, winds = 0.24 * sin(at.y * 9.0 * flat_ + 9.0 * at.x) + 0.12 * sin(at.y * 23.0 * flat_ + 17.0 * at.x);
	winds *= max(flat_, 0.2);
	float spot = at.x / lane + winds, column = floor(spot);
	vec3 way = Hash3(vec2(column, floor(at.y / 0.7 + 7.0 * Hash(vec2(column, 3.0))) + 37.0));
	float swells = 0.5 + 0.5 * sin(at.y * 31.0 * flat_ + 30.0 * way.y) * sin(at.y * 12.3 * flat_ + 17.0 * way.z);
	float wide = max(mix(0.004, 0.02, way.y) * (0.4 + swells), 0.7 * size.x), off = (fract(spot) - mix(0.35, 0.65, way.z)) * lane / wide;
	float down = fract(at.y / 0.7 + 7.0 * Hash(vec2(column, 3.0)));
	float runs = step(way.x, 0.36) * mix(0.4, 1.0, way.y) * smoothstep(0.12, 0.45, swells) * smoothstep(0.05, 0.25, down) * smoothstep(0.45 + 0.5 * way.z, 0.4 + 0.45 * way.z, down);
	seen.z = runs * smoothstep(1.3, 0.6, abs(off));
	seen.xy *= 1.0 - seen.z;
	seen.y = max(seen.y, 0.16 * runs * smoothstep(0.2, 1.0, off) * smoothstep(2.2, 1.3, off));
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

// Dirt that water has drawn out in runs below a lip: `over` metres along the lip, `below` metres under it. Every run has its own
// width, length and strength, and some places have none.
float Drawn(float over, float below, float lane) {
	if (below < 0.0) return 0.0;
	float at = over / lane + 0.1 * sin(below * 19.0 + over * 7.0), column = floor(at);
	vec3 seed = Hash3(vec2(column, 17.0 + floor(lane * 1000.0)));
	float long_ = mix(0.05, 0.3, seed.x * seed.x), wide = mix(0.22, 0.48, seed.y) * mix(1.0, 0.55, clamp(below / long_, 0.0, 1.0));
	return step(0.3, seed.z) * seed.z * smoothstep(wide, 0.35 * wide, abs(fract(at) - 0.5)) * smoothstep(long_, 0.25 * long_, below) * smoothstep(0.0, 0.006, below);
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
	const vec3 RUST = vec3(0.42, 0.042, 0.009), COAL = vec3(0.02, 0.022, 0.026);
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
		// Redder than below, as the whole sky is mirrored over it.
		base = mix(base, vec3(0.62, 0.04, 0.008), smoothstep(line, -line, abs(x - 0.41) - 0.036));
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

// How bright a turning wheel's dirt is at `angle`, about 0, when the shutter is open for `arc` of the turn. What is short beside
// that arc is gone and what is long is left as a faint streak along the turn.
float Streaks(float angle, float radius, float arc) {
	float sum = 0.0;
	for (int k = 1; k <= 5; ++k) {
		float waves = float(k), half_ = max(0.5 * waves * arc, 0.01);
		sum += sin(half_) / half_ * cos(waves * angle + waves * waves * 1.7 + radius * (30.0 + 11.0 * waves)) * (k < 3 ? 0.7 : 0.45);
	}
	return sum;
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
	return max(Cut(above, 0.007, pixel), Cut(below, 0.007, pixel));
}

// The lines round the door and along the sill: x how black, y how near.
vec2 Joints(vec3 p, float pixel) {
	float off = p.y > 0.302 ? min(p.y < 0.92 ? abs(p.z + 0.7) : 1.0, p.y < 1.3 ? abs(p.z - 0.525) : 1.0) : 1.0;
	if (abs(p.z) < 0.74) off = min(off, max(abs(p.y - 0.3), -0.7 - p.z));
	return vec2(Cut(off, 0.009, pixel), smoothstep(0.04, 0.0, off));
}

// One layer of spatter, `at` in metres with y down: blots of every size, some with a short run below them.
float Spatter(vec2 at, float cell, float share, float pixel) {
	vec2 spot = at / cell;
	vec3 seed = Hash3(floor(spot) + 131.0);
	if (seed.x > share) return 0.0;
	float size = cell * mix(0.12, 0.30, seed.y * seed.y), soft = 0.5 * pixel;
	vec2 off = (fract(spot) - mix(vec2(0.32, 0.28), vec2(0.68, 0.40), seed.yz)) * cell;
	float run = smoothstep(0.35 * size + soft, 0.35 * size - soft, abs(off.x)) * step(0.0, off.y) * smoothstep(0.55 * cell, 0.0, off.y) * step(0.45, seed.z);
	return max(smoothstep(size + soft, 0.6 * size - soft, length(off)), run) * min(1.0, 1.5 * size / pixel);
}

// What the road throws on tail and sides, over the finished paint: its light in rgb, how much it covers in a. `gap` is how much it
// darkens the shut lines, `dull` how much a lamp behind it loses.
vec4 RoadFilm(vec3 p, vec3 n, int kind, float pixel, out float gap, out float dull) {
	gap = 0.0;
	dull = 0.0;
	bool tail = n.z > 0.35 && p.z > 1.3;
	vec2 q = tail ? p.xy : vec2(p.z * sign(p.x) + 3.0, p.y);
	// On the tail drawn out a little downwards, as water leaves it.
	vec4 a = Clouds(vec4(q.x * 3.6, q.x * (tail ? 13.0 : 9.0), q.x * 28.0, q.x * 9.0 + 9.0), vec4(q.y * 4.5, q.y * (tail ? 7.0 : 11.0), q.y * (tail ? 14.0 : 21.0), q.y * 2.5));
	float broken = 0.45 * a.x + 0.35 * a.y + 0.20 * a.z, tone = 0.55 * a.w + 0.45 * a.z, film;
	if (tail) {
		float aside = abs(p.x), low = smoothstep(0.93, 0.44, p.y), corner = smoothstep(0.38, 0.78, aside) * smoothstep(0.90, 0.55, p.y);
		// The wake eddies round the plate.
		float plate = smoothstep(0.13, 0.0, length(max(abs(p.xy - vec2(0.0, 0.625)) - vec2(0.19, 0.063), 0.0)));
		film = smoothstep(0.34, 0.74, broken + 0.50 * (low - 0.74) + 0.22 * corner + 0.13 * plate);
		// Between them the panel keeps its red.
		film *= mix(0.62, 1.0, max(smoothstep(0.60, 0.50, p.y), max(corner, plate)));
		// Water from the lid's edge washes ways through it, each of its own length.
		float at = p.x / 0.052 + 0.35 * sin(p.y * 13.0 + p.x * 5.0);
		vec3 seed = Hash3(vec2(floor(at), 61.0));
		float run = step(0.52, seed.z) * smoothstep(0.34, 0.12, abs(fract(at) - 0.5) / mix(0.7, 1.5, seed.y)) * smoothstep(0.93 - mix(0.20, 0.52, seed.x), 0.93 - mix(0.10, 0.40, seed.x), p.y);
		film *= 1.0 - 0.75 * run;
		float thrown = max(Spatter(vec2(p.x, -p.y), 0.098, 0.85, pixel), 0.9 * Spatter(vec2(p.x, -p.y) + 3.3, 0.057, 0.70, pixel));
		// Plate and letters are veiled in part and stay to be read.
		if (kind == 9 || (kind == 13 && p.y < 0.72 && aside < 0.20)) film *= kind == 9 ? 0.42 : 0.30;
		if ((kind == 13 && p.y > 0.70) || (kind != 9 && p.y > 0.70 && p.y < 0.86 && aside < 0.42)) film = 0.62 * smoothstep(0.36, 0.66, broken + 0.10 * low + 0.16 * smoothstep(0.80, 0.72, p.y)) * (1.0 - 0.6 * run);
		film = max(film, thrown * (0.45 + 0.55 * max(low, corner)) * (kind == 13 || kind == 9 ? 0.35 : 1.0));
		if (kind >= 6 && kind <= 8) {
			dull = 0.12 + 0.22 * smoothstep(0.40, 0.65, broken);
			film = 0.30 * smoothstep(0.36, 0.62, broken + 0.22 * smoothstep(0.80, 0.72, p.y));
			film *= mix(1.0, smoothstep(0.765, 0.735, p.y), LAMP_CELLS);
			dull *= 1.0 - 0.8 * LAMP_CELLS;
		}
		// The small name under the lamp stays to be read.
		if (p.x > 0.0 && p.y < 0.72) film *= kind == 13 ? 0.25 : mix(0.55, 1.0, smoothstep(0.0, 0.05, length(max(abs(p.xy - vec2(0.555, 0.645)) - vec2(0.075, 0.045), 0.0))));
		// It thins out over the lid's edge and goes on a little way up the pillars.
		film *= p.y > 0.90 ? 0.60 * smoothstep(1.24, 0.96, p.y) * smoothstep(0.50, 0.62, aside) : 1.0;
		gap = Hatch(p, 2.2 * pixel) * (0.35 + 0.75 * a.y);
	} else {
		film = 0.95 * smoothstep(0.32, 0.66, broken + 0.46 * (smoothstep(0.72, 0.30, p.y) - 0.50));
		// Thrown up and back out of each arch: fine rays, each as long as it likes.
		vec2 off = vec2(p.z + (p.z < 0.3 ? 1.27 : -1.27), p.y - 0.33);
		float far = length(off), turn = atan(off.y, off.x);
		vec4 rays = Noise4(vec4(turn * 9.0, turn * 23.0, turn * 51.0, turn * 4.0) + (p.z < 0.3 ? 0.0 : 7.0), vec4(1.0, far * 3.0, far * 7.0, 5.0));
		float reach = 0.40 + mix(0.20, 0.80, 0.55 * rays.x + 0.45 * rays.w) * smoothstep(1.75, 0.55, turn) * smoothstep(-0.25, 0.15, turn);
		film = max(film, smoothstep(reach, reach - 0.22, far) * smoothstep(0.385, 0.41, far) * (0.15 + 1.55 * smoothstep(0.30, 0.72, 0.5 * rays.y + 0.5 * rays.z)) * smoothstep(1.9, 1.2, turn) * smoothstep(-0.35, 0.0, turn));
		film = max(film, 0.8 * Spatter(vec2(q.x, -q.y), 0.075, 0.6 * smoothstep(0.90, 0.50, p.y), pixel));
		vec2 joint = Joints(p, 1.8 * pixel);
		gap = joint.x * (0.4 + 0.7 * a.y) + 0.35 * joint.y * smoothstep(0.35, 0.6, a.x);
		film *= smoothstep(0.93, 0.86, p.y);
	}
	// Wet it is nearly black where it lies thick, and grey-brown where it has run thin.
	vec3 light = mix(vec3(0.0135, 0.0115, 0.0095), vec3(0.060, 0.053, 0.0445), smoothstep(0.32, 0.74, tone + 0.10 * (a.x - 0.5)));
	light *= tail ? mix(0.35, 1.0, smoothstep(0.44, 0.55, p.y)) * mix(0.85, 1.25, smoothstep(0.55, 0.90, p.y)) : mix(0.55, 1.0, smoothstep(0.30, 0.80, p.y));
	return vec4(light, clamp(film, 0.0, 1.0));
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
	// The dark letters of the name between the tail lamps.
	float held = kind == 13 && p.z > 1.8 && p.y > 0.72 && p.y < 0.88 && base.g < 0.2 ? LETTERS_HOLD : 0.0;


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
		base = mix(base, vec3(0.3, 0.3, 0.29), 0.85 * (p.y < 1.27 ? smoothstep(0.022, 0.05, pixel) : smoothstep(0.01, 0.028, pixel)));
		// Edge-on it lies on the car's outline, between bright paint and bright road.
		float flat_ = CALM_RIMS * smoothstep(0.42, 0.2, abs(dot(normalize(i.Normal), i.View)));
		// From the seats the side windows' rubber lies before a dark pillar and stays black.
		float inward = -sign(p.x) * normalize(Carry(i.View, worldX, worldY, carX, carY) + n * dot(i.View, i.Normal)).x;
		if (abs(p.x) > 0.6) flat_ *= smoothstep(0.35, 0.18, inward);
		// On the flank it lies between a dark pane and dirty paint, and as bright as the sky it would be a row of pale dots.
		float beside = FINE * step(0.6, abs(p.x));
		base = mix(base, vec3(mix(0.36, 0.04, beside)), flat_);
		glow += SKY * mix(0.16, 0.012, beside) * flat_;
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
		vec2 bowl = off - vec2(0.0, mix(0.014, 0.006, LAMP_CELLS)) - slide * mix(0.06, 0.035, LAMP_CELLS);
		float rib = fract(p.y / 0.0212), shown = 1.0 - smoothstep(0.35, 0.8, fwidth(p.y) / 0.0212);
		float lens = mix(0.5, smoothstep(0.0, 0.25, rib) * smoothstep(1.0, 0.55, rib), shown);
		// The wing hides the last of the outer lamp, so its frame begins further in.
		float wall = min(cell.y - abs(off.x) - (kind == 7 && off.x > 0.0 ? 0.017 * LAMP_CELLS : 0.0), 0.074 - abs(off.y));
		float sunk = smoothstep(0.0, 0.011, wall) * mix(0.35, 1.0, smoothstep(0.074, 0.035, off.y));
		float glass = mix(smoothstep(-0.044 - pixel, -0.044 + pixel, off.y), 1.0, LAMP_CELLS);
		float far = dot(bowl, bowl);
		// The bowl gathers light round its middle and is dark at its rim.
		// Facets of the reflector stand round it as a net.
		vec2 net = abs(fract(bowl / 0.0145) - 0.5);
		float facet = mix(0.8, 0.45 + 1.1 * smoothstep(0.5, 0.2, max(net.x, net.y)), 1.0 - smoothstep(0.3, 0.8, pixel / 0.0145));
		float dish = exp(-far * mix(mix(900.0, 620.0, LAMPS_BLOOM), 520.0, LAMP_CELLS)) * facet, bulb = exp(-far * mix(mix(6500.0, 3200.0, LAMPS_BLOOM), 2300.0, LAMP_CELLS));
		base *= sunk * mix(0.55, 0.3 + 1.1 * dish, glass) * (0.45 + 0.9 * lens);
		if (kind < 8) {
			float burns = kind == 7 ? brake : 0.0;
			glow = vec3(1.0, 0.02, 0.007) * glass * ((0.02 + 0.025 * LAMP_CELLS + (0.36 + 0.3 * LAMPS_BLOOM) * dish) + burns * (0.3 + 2.2 * dish));
			glow += mix(vec3(1.0, 0.14, 0.04), vec3(1.0, 0.10, 0.03), LAMP_CELLS) * glass * bulb * (mix(1.6, 1.7, LAMP_CELLS) + mix(7.0, 3.0, LAMP_CELLS) * burns);
			glow *= sunk * (0.4 + 1.1 * lens);
			// The film shader looks for bright spots with few scattered reads, and a spot brighter than this one strews red dots
			// over the road beside the car.
			if (NO_DOTS > 0.5) glow /= pow(1.0 + pow(glow / 1.5, vec3(4.0)), vec3(0.25));
		} else if (kind == 8) {
			glow = vec3(1.0, 0.95, 0.86) * 3.0 * reverse * sunk;
		}
		// Each rib shows the cloud on the side that looks up.
		glow += SKY * sunk * (1.0 - 0.7 * LAMP_CELLS * (kind < 8 ? 1.0 : 0.85)) * (0.012 + 0.09 * shown * smoothstep(0.55, 0.9, rib) * smoothstep(1.0, 0.92, rib));
		// Wet glass: the cloud lies along its upper edge, torn where water runs over it.
		vec2 rill = Rills(p.xy, pixel, flow);
		glow *= 1.0 - 0.45 * RILLS * rill.x;
		glow += (1.0 - LAMP_CELLS) * GLOSS * SKY * 0.3 * smoothstep(0.03, 0.045, off.y) * smoothstep(0.072, 0.06, off.y) * smoothstep(0.35, 0.6, clouds.x + 0.12 * sin(p.x * 31.0));
		glow += (1.0 - 0.7 * LAMP_CELLS) * RILLS * SKY * 0.3 * rill.y;
		if (LAMP_DIRT > 0.0) {
			// What the tail wears lies on its lamps too: a film with bare places, thick at the foot and in the corners, and drops, each
			// dark with a light foot. It takes light from the bulb and gives a little of the day's back.
			float film = smoothstep(0.42, 0.85, 0.65 * clouds.x + 0.35 * clouds.y + 0.35 * smoothstep(0.02, -0.07, off.y) + 0.2 * smoothstep(0.02, 0.0, wall) - 0.06);
			// The lens itself is wiped by the rain: there the film stays only at the foot and in the corners.
			film *= mix(1.0, max(smoothstep(-0.035, -0.066, off.y), 0.7 * smoothstep(0.024, 0.008, wall) * smoothstep(0.035, 0.066, abs(off.y))), LAMP_CELLS);
			vec2 down = vec2(p.x, -p.y);
			vec3 skin = Skin(down + 0.4, fwidth(down), 0.85);
			glow *= 1.0 - LAMP_DIRT * min(0.4 * film + 0.45 * (1.0 - 0.6 * LAMP_CELLS) * skin.x * (1.0 - skin.y), 0.8);
			glow += LAMP_DIRT * (vec3(0.02, 0.016, 0.012) * film + SKY * 0.1 * (1.0 - 0.6 * LAMP_CELLS) * skin.y);
			base *= 1.0 - 0.6 * LAMP_DIRT * film;
		}
		// One patch of sky high in each cell, on the side to the car's middle, and round the whole cell its black frame.
		vec2 patch_ = (off - vec2(-0.35 * cell.y, 0.043) - 0.02 * slide) / vec2(0.30 * cell.y, 0.010);
		glow += LAMP_CELLS * LAMP_GLINT * SKY * exp(-dot(patch_, patch_) * 1.4);
		float edge = LAMP_FRAME + min(0.3 * pixel, 0.004), inside = mix(1.0, smoothstep(edge - 0.6 * pixel, edge + 0.6 * pixel, wall), LAMP_CELLS);
		glow *= inside;
		base *= inside;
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
		if (grain < mix(smoothstep(0.12, 0.42, turning), smoothstep(0.05, 0.1, turning), SPIN_HAZE)) discard;
	} else if (kind == 12) {
		float r = length(p.yz);
		float covered = Spokes(Angle(p), r, turning);
		if (r < 0.056) covered = 1.0;
		// The disc takes over as soon as the wheel rolls and shows each spoke as wide as it goes while the shutter is open: sharp at
		// rest, a fan at a walk, one even haze at speed. Mixed in by single pixels it was a pattern of dots at 25 km/h.
		float whole = SMOOTH_SPIN * mix(smoothstep(0.25, 0.5, turning), smoothstep(0.05, 0.1, turning), SPIN_HAZE);
		if (grain > mix(covered * smoothstep(0.12, 0.42, turning) * (1.0 - SPIN_HAZE), 1.0, whole)) discard;
		// Between the spokes lie the disc and the dark of the wheel.
		base = mix(base, mix(vec3(0.03, 0.028, 0.026), vec3(0.005), smoothstep(0.13, 0.15, r)), whole * (1.0 - covered));
		metal *= mix(1.0, covered, whole);
		// Dirt, stones' marks and bolts are drawn out into rings, and the light from above stands still while the spokes run through
		// it: two soft fans, the upper one dull, the lower one catching the sky.
		vec2 ringed = Noise4(vec4(r * 260.0, r * 95.0, 0.0, 0.0), vec4(3.0, 8.0, 0.0, 0.0)).xy;
		float falls = Carry(vec3(0.0, p.yz), carX, carY, worldX, worldY).y / max(r, 0.02);
		float haze = mix(0.7, 1.1, smoothstep(0.0, 0.9, -falls)) * mix(0.6, 1.25, 0.4 * ringed.x + 0.6 * ringed.y);
		base *= mix(1.0, haze * mix(0.85, 1.05, smoothstep(0.1, 0.185, r)), SPIN_HAZE * smoothstep(0.2, 0.7, turning));
	}

	// Water on all of it: beads, runs and threads near the eye, a smoother and darker skin from further off.
	vec4 water = !wheel && holds > 0.0 ? Water(p, n, pixel, flow, wind, true) : vec4(0.0);

	// Dirt. A film over all that is low, thick behind the wheels and over the tail, where the car's own wake lays it down.
	float mud = 0.0, heap = 0.0, rinsed = 0.0;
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
				: 0.36 + 0.09 * SPLASHED + 0.3 * smoothstep(0.3, 0.5, front) * exp(-max(front - 0.45, 0.0) * 1.1) + 0.32 * smoothstep(0.2, 0.45, back);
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
		// Gobs as wide as a hand that the wheels have thrown up and back, for an eye some metres off. The wind has drawn them long.
		vec2 flung = vec2(at.x * 6.0 - at.y * 3.0, at.y * 11.0 + at.x * 2.0);
		vec3 gob = Hash3(floor(flung) + 83.0);
		float large = length((fract(flung) - 0.35 - 0.3 * gob.xy) * vec2(0.75, 1.0)) + 0.12 * (fine - 0.5);
		float splash = smoothstep(0.1 + 0.24 * gob.z, 0.03 + 0.18 * gob.z, large) * step(1.0 - 0.75 * min(film, 1.0) * dirt, Hash(floor(flung) + 21.0));
		spots = max(spots, SPLASHED * splash * smoothstep(0.8, 0.6, p.y)) * (1.0 - 0.7 * BUILT_UP);
		mud = max(mud, holds > 0.0 ? spots * 0.85 : 0.0);
		if (BUILT_UP > 0.0 && holds > 0.0 && n.y < 0.5) {
			// What a wheel throws lies thickest right behind its arch and thins out along the panel; on the tail it creeps in from
			// both corners and up from the bumper.
			float ragged = 0.3 * (streak - 0.5) + 0.3 * (cloud - 0.5);
			float rear = smoothstep(0.3, 0.42, back) * smoothstep(0.8, 0.45, p.y + ragged), fore = smoothstep(0.34, 0.44, front) * exp(-max(front - 0.44, 0.0) * 1.8) * smoothstep(0.86, 0.42, p.y + ragged);
			float corner = smoothstep(0.3, 0.76, abs(p.x) + 0.6 * ragged) * smoothstep(0.98, 0.5, p.y + ragged) + 0.7 * smoothstep(0.66, 0.5, p.y + 0.5 * ragged);
			heap = clamp(mix(max(rear, fore), corner, behind), 0.0, 1.0);
			// Runs of it hang below the lid, the lamps, the letters' panel and the plate, on the flanks below the windows, and lean
			// back there. Dried on, they keep their lean whatever the wind does.
			float over = mix(p.z - 0.2 * p.y, p.x, behind);
			float runs = Drawn(over, 0.925 - p.y, 0.047) * mix(0.55, 0.8, behind);
			if (behind > 0.5) {
				runs = max(runs, 0.8 * Drawn(over + 1.7, 0.715 - p.y, 0.023));
				if (abs(p.x) > 0.35) runs = max(runs, Drawn(over + 0.4, 0.722 - p.y, 0.041));
				else if (abs(p.x) < 0.225) runs = max(runs, Drawn(over + 0.9, 0.59 - p.y, 0.031));
			}
			// Between them clean water has washed narrow ways through what lies thick.
			float washed = Drawn(over + 5.1, 0.72 - p.y, 0.036);
			mud = max(mud, holds * dirt * 1.5 * heap * (0.6 + 0.6 * cloud));
			mud *= 1.0 - 0.75 * washed * (1.0 - runs);
			mud = max(mud, min(holds, 1.0) * dirt * 1.6 * runs);
			heap = max(heap * (1.0 - 0.75 * washed), 0.9 * runs);
			rinsed = washed;
		}
	}
	// Rain keeps the roof, the lid and the arches' tops clean.
	if (!wheel && p.y > 0.8) mud *= 1.0 - 0.75 * smoothstep(0.5, 0.85, n.y);
	// The rear bumper's shelf and strip are wiped by the water that runs off the tail: much dirt there would only fray its edge.
	if (!wheel && p.z > 1.8 && p.y > 0.455 && p.y < 0.56) mud = min(mud, 0.2 + 0.2 * clouds.x);
	// Names and numbers are wiped before a stage, or nobody could read them.
	if (kind == 13 || kind == 9) mud *= p.z > 1.8 ? mix(p.y < 0.715 ? 0.4 : 0.65, 0.85, TAIL_FILM) : (p.y < 0.715 ? 0.4 : 0.65);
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
	if (!wheel) earth = mix(earth, mix(mix(vec3(0.05, 0.032, 0.018), vec3(0.075, 0.055, 0.036), SPLASHED), mix(vec3(0.085, 0.057, 0.034), vec3(0.11, 0.082, 0.056), SPLASHED), smoothstep(0.25, 0.8, p.y)) * (0.75 + 0.5 * clouds.w), WASHED) * mix(1.0, mix(mix(0.4, 0.95, heap), 0.85, smoothstep(0.1, 0.6, n.y)), DEPTH);
	// Where it is caked it is the road's own grey brown, paler than what the rain has soaked.
	if (!wheel) earth = mix(earth, mix(vec3(0.2, 0.158, 0.11), vec3(0.092, 0.054, 0.03), SOAKED) * (0.65 + 0.7 * clouds.w), (kind == 1 || kind == 13 || kind == 9 ? 0.8 : 0.15) * smoothstep(0.1, 0.7, heap));
	// Letters and numbers have faded: neither their black nor their white is whole any more.
	if (kind == 13 || kind == 9) base = mix(base, vec3(0.17, 0.165, 0.15), 0.05 + 0.1 * clouds.x);
	// What is written on the tail is worn at its edges down to what lies below, and too fine to stay crisp from afar.
	if (kind == 13 && p.z > 1.8) {
		vec3 below = p.y < 0.72 ? vec3(0.3, 0.05, 0.014) : vec3(0.3);
		base = mix(base, below, clamp(0.4 * smoothstep(0.5, 0.75, 0.5 * (clouds.x + grains.w)) + (0.04 + 0.16 * TAIL_FILM) * smoothstep(0.002, 0.008, pixel), 0.0, (0.26 + 0.12 * TAIL_FILM) * (1.0 - held)));
	}
	if (kind == 9) {
		// The plate sits in a dark frame.
		vec2 off = vec2(abs(p.x), p.y - 0.634);
		float rim = max(off.x - 0.18, abs(off.y) - 0.054);
		base = mix(base, vec3(0.012), smoothstep(-0.5 * pixel, 0.5 * pixel, rim));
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
	// Rain has soaked it and carries part of it off, so the paint shines through, deepest where water ran. The flaps and the apron stay caked.
	if (!wheel) hides *= 1.0 - SOAKED * (0.2 + 0.45 * rinsed) * smoothstep(0.36, 0.48, p.y);
	base = mix(base * mix(vec3(1.0), vec3(0.72, 0.62, 0.52), clamp(mud - hides, 0.0, 1.0)), earth, hides);
	// What the car's own wake throws at the tail lies on paint, letters and plate alike, so none of them keeps a clean edge.
	if (TAIL_FILM > 0.0 && (kind == 1 || kind == 13 || kind == 9) && p.z > 1.8 && n.z > 0.5) {
		float hung = smoothstep(0.3, 0.75, 0.6 * clouds.w + 0.4 * clouds.x + 0.5 * (0.8 - p.y)) * (0.7 + 0.3 * clouds.y);
		base = mix(base, mix(vec3(0.06, 0.05, 0.041), base * vec3(0.62, 0.5, 0.46), SOAKED), (kind == 1 ? 0.5 : 0.5 - 0.35 * BOARDS) * TAIL_FILM * hung);
	}
	if (kind == 9 && PLATE_DIRT > 0.0) {
		// It climbs from the plate's foot with one ragged edge, over the last letter at one end and only the feet of the others.
		// Scattered over them it would turn them into other letters.
		vec4 thrown = Noise4(vec4(p.x * 11.0 + 2.0, p.x * 34.0, p.x * 90.0, p.x * 19.0), vec4(1.0, p.y * 20.0, p.y * 90.0, p.y * 26.0));
		float top = 0.591 + 0.078 * (0.3 * thrown.x + 0.2 * (thrown.y - 0.5) + 0.1 * (thrown.z - 0.5) + (0.7 - 0.5 * BOARDS) * smoothstep(0.1, 0.17, p.x) - 0.12);
		float lies = smoothstep(top + 0.007 + 0.5 * pixel, top - 0.007 - 0.5 * pixel, p.y);
		base = mix(base, vec3(0.12, 0.097, 0.07) * (0.7 + 0.6 * thrown.w), PLATE_DIRT * (1.0 - 0.8 * BOARDS) * mix(0.04 + 0.08 * thrown.w, 0.84, lies));
	}
	rough = mix(rough, 0.5, smoothstep(0.1, 0.7, mud));
	metal *= 1.0 - mud;
	if (kind == 10) {
		// The film of water and grit on what has just left the road. It hangs on the ground's side, not on the wheel's, so it
		// stays there while the tyre rolls. The arch darkens the tyre above it and the road below, which makes it round.
		float down = normalize(i.Normal).y, r = length(p.yz), side = abs(p.x);
		float band = smoothstep(0.45, -0.1, down) * smoothstep(-1.0, -0.45, down);
		base = mix(base, vec3(0.034, 0.032, 0.029) * (0.6 + 0.8 * clouds.x) * mix(1.0, 0.5, DARK_TREAD), 0.8 * band);
		// Grooves round the tread, and across it while it turns slowly enough to be seen.
		float soft = 0.5 * fwidth(side) + 0.0005;
		float round_ = smoothstep(0.0045 + soft, 0.0045 - soft, side) + smoothstep(0.0075 + soft, 0.0075 - soft, abs(side - 0.0557));
		float across = smoothstep(0.0, 0.004, TYRE - r) * smoothstep(0.6, 0.15, turning);
		float tread = smoothstep(0.297, 0.301, r);
		base *= 1.0 - 0.85 * tread * max(round_, across) * (1.0 - 0.6 * caked);
		base *= 1.0 - 0.5 * smoothstep(0.075, 0.105, side) * tread;
		// Blocks and gaps in one, with the fine rings that worn edges and grit draw.
		if (ring) base *= 0.6 + 0.45 * Noise4(vec4(p.x * 420.0), vec4(3.0)).x;
		// Wet rubber is black to who looks straight at it and mirrors the cloud to who looks along it.
		float along = 1.0 - clamp(dot(normalize(i.Normal), normalize(i.View)), 0.0, 1.0);
		float shines = mix(0.05, 0.009 + 0.05 * along * along * along * along * smoothstep(-0.35, 0.2, down), DARK_TREAD);
		glow += SKY * shines * band * band * tread * (1.0 - round_) * (1.0 - across);
		// The rim's colour strays a little way into the rubber beside it, and grit on the wall is drawn out along the turn.
		float wall = RIM_SMEAR * smoothstep(0.1, 0.5, turning) * (1.0 - tread);
		base = mix(base, vec3(0.05, 0.04, 0.024), 0.55 * wall * smoothstep(0.226, 0.2, r));
		base *= max(1.0 + 0.3 * wall * Streaks(Angle(p) + 0.8, r, turning), 0.3);
		// Where it stands it sees nothing but its own shade.
		float stands = smoothstep(-0.35, -0.85, down);
		base *= 1.0 - WET_TYRE * mix(0.45, 0.96, smoothstep(-0.35, -0.85, down)) * (1.0 - 0.7 * caked);
		glow *= 1.0 - WET_TYRE * stands;
		// Above that the wet shoulders catch the light of the road.
		glow += WET_TYRE * SKY * 0.014 * smoothstep(0.07, 0.1, side) * smoothstep(-0.7, -0.1, down) * smoothstep(0.5, 0.1, down) * tread;
	} else if (wheel) {
		// The rim's last pixels go over into the tyre: a spinning edge gets no help from the frames before and would stand in steps.
		float r = length(p.yz);
		// How far over the axle, 1 at the rim: the arch shades the upper half and the rim's lower lip looks up at the sky.
		float over = Carry(vec3(0.0, p.yz), carX, carY, worldX, worldY).y / 0.2;
		base *= mix(1.0, mix(1.0, 0.3, smoothstep(-0.5, 0.9, over)), DEEP_WHEELS);
		base = mix(base, vec3(0.03, 0.024, 0.017), 0.65 * DEEP_WHEELS * dirt * smoothstep(0.09, 0.18, r) * (0.7 + 0.5 * clouds.x));
		base *= 1.0 - 0.8 * DEEP_WHEELS * smoothstep(0.062 + pixel, 0.05, r);
		float lip = smoothstep(0.183 - 0.5 * pixel, 0.19, r) * smoothstep(0.204, 0.198 - 0.5 * pixel, r);
		float smeared = RIM_SMEAR * smoothstep(0.1, 0.5, turning);
		glow += DEEP_WHEELS * mix(1.0, 0.6, SPIN_HAZE * spun) * (1.0 - 0.72 * smeared) * lip * vec3(0.62, 0.5, 0.3) * mix(0.03, 0.16, smoothstep(0.2, -0.9, over));
		float ebbs = 2.0 + 1.5 * SPIN_HAZE * spun;
		base *= 1.0 - 0.7 * FINE * smoothstep(0.2035 - ebbs * pixel, 0.2035, r);
		if (smeared > 0.0) {
			// The ring outside the spokes is worn and dirty, and no wheel runs quite round: its outer edge fades over two fingers' breadth.
			base = mix(base, vec3(0.034, 0.029, 0.021), smeared * (0.3 * smoothstep(0.12, 0.17, r) + 0.62 * smoothstep(0.172, 0.202, r)));
			base *= max(1.0 + 0.42 * smeared * Streaks(Angle(p), r, turning), 0.25);
		}
	}

	if (!wheel && holds > 0.0) {
		lean += water.xyz * 0.4;
		base *= 1.0 - 0.18 * water.w;
		rough = mix(rough, 0.05, water.w);
		rough = mix(rough, max(0.06, rough * 0.62), 0.8);
		metal *= 1.0 - 0.6 * water.w;
		if (kind == 1 || kind == 13 || kind == 9) {
			// The lacquer under its film of rain is one mirror for the whole car: weak where one looks straight at it and strong
			// along it. It is drawn here because the raster frame has only the open sky to mirror, which would lie as chalk on all.
			vec3 eye = normalize(Carry(i.View, worldX, worldY, carX, carY) + n * dot(i.View, i.Normal));
			vec3 leant = normalize(n + lean * 0.7);
			float edge = 1.0 - clamp(dot(leant, eye), 0.0, 1.0), edge2 = edge * edge;
			// The bonnet lies before the driver's eyes and stays dull.
			// Rain lies as a film on what looks up. From the flanks it runs off, and they mirror as lacquer does.
			float sheet = SHEEN * smoothstep(0.15, 0.6, n.y);
			float mirror = (mix(0.08, 0.035 + 0.045 * smoothstep(0.1, 0.5, n.y), DEPTH) + 0.09 * sheet + MIRROR * mix(edge2 * edge2, edge2 * edge, sheet)) * (1.0 - mix(0.75, 0.35, SOAKED) * mud) * (1.0 - mix(0.7, 0.25, SOAKED) * heap) * (p.z < -0.7 && n.y > 0.5 ? 0.45 + 0.15 * SHEEN : 1.0);
			// Rain dimples the film, so what it shows is soft, but wood and cloud stay apart in it.
			// Not on the bonnet, whose single beads the driver sees.
			float flat_ = WIDE_ROOF * smoothstep(0.55, 0.85, n.y) * smoothstep(1.0, 1.15, p.y);
			vec3 look = reflect(-eye, leant);
			// A flank is rounder than its mesh, and seen from above only its bent parts show more than the road: the sky under the
			// shoulder, the wood below that, and the same once more from the pillars' feet up to the roof.
			float flank = LACQUER * smoothstep(0.55, 0.8, abs(n.x)) * step(p.z, 1.95) * (1.0 - step(1.45, p.z) * step(1.2, p.y));
			if (flank > 0.0) {
				float bends = p.y + 0.012 * sin(p.z * 5.0 + 1.0) + 0.05 * (leant.y - n.y);
				float climbs = p.y < 0.945 ? 1.25 * smoothstep(0.7, 0.96, bends) - 0.6 * smoothstep(0.62, 0.48, bends) : mix(0.05, 1.1, smoothstep(1.02, 1.4, bends));
				look.y = mix(look.y, climbs * max(length(look.xz), 0.05), flank);
			}
			// The roof is crowned more than its mesh: its middle shows the bright gap over the road ahead, its sides the trees.
			// It falls off to the back, so there the trees reach further in and leave a wedge of sky that opens to the front.
			float astern = smoothstep(-0.1, 1.5, p.z + mix(0.9, 0.2, CLEAR_SKY) * (clouds.x - 0.5));
			look.x += LACQUER * flat_ * p.x * (0.5 + 1.2 * abs(p.x)) * mix(0.0, 1.9, astern);
			look.y += LACQUER * flat_ * mix(0.22, -0.02, astern);
			// The lid is bent the same way. Towards the rear glass it shows that, and over its rear edge the sky.
			float lid = CLEAR_SKY * step(1.4, p.z) * step(0.6, p.y) * step(p.y, 1.1) * smoothstep(0.75, 0.9, n.y);
			look.x += lid * 2.6 * p.x;
			look.y += lid * mix(-0.3, 0.12, smoothstep(1.45, 1.85, p.z));
			vec3 seen = Lane(look, i.WorldPosition, SKY, mix(mix(mix(0.1, 0.2, wind), 0.045, SHEEN), 0.17 + 0.09 * wind, LACQUER * max(max(flat_, lid), 0.5 * flank)));
			if (flat_ > 0.0) seen = mix(seen, Spread(look, SKY), flat_ * (1.0 - 0.55 * LACQUER));
			// Between cloud and wood there is one soft edge and nothing half bright on either side of it.
			// The lid is one bent panel: the gap over the road lies on it as one bright field that thins out to both sides along the bend.
			// With single tops in it its ends would look torn.
			float cloudy = smoothstep(1.55, 0.25, abs(look.x / max(abs(look.z), 0.2) + woodBack.z) + 0.35 * (clouds.x - 0.5));
			seen = mix(seen, mix(vec3(0.05, 0.06, 0.058), SKY * 1.1, cloudy), lid * LID_SOFT);
			float open = mix(smoothstep(0.14, 0.74, seen.g), cloudy, lid * LID_SOFT), field = CLEAR_SKY * max(flat_, lid);
			seen = mix(seen, mix(vec3(0.05, 0.06, 0.058), SKY * 1.2, open), 0.75 * field);
			base *= 1.0 - 0.2 * field * (1.0 - open);
			// A panel that looks at the wood gets that much less light, and under rain cloud what light there is has little yellow in it.
			float woods = LACQUER * max(flank, flat_) * smoothstep(0.5, 0.06, seen.g);
			base *= 1.0 - mix(0.3, 0.26, flat_) * woods * vec3(1.12, 1.0, 0.72);
			// Seen along the flank it would be one white line down the car's outline.
			mirror = mix(mirror, min(max(mirror, mix(0.06, 0.15, smoothstep(0.04, 0.25, base.g))), 0.3) * (1.0 - mix(0.6, 0.3, SOAKED) * mud) * (1.0 - mix(0.7, 0.3, SOAKED) * heap), flank);
			// The lid lies at the foot of the rear glass and the bumper's shelf at that of the tail: that is what they show.
			seen = mix(seen, vec3(0.055, 0.06, 0.06), 0.85 * (1.0 - lid) * step(1.4, p.z) * step(p.y, 1.1) * smoothstep(0.9, 0.985, n.y));
			// Water stands on the lid in streaks that run back over its edge: they hold a little of the cloud, and what lies between
			// them shows the dark pane.
			if (LACQUER > CLEAR_SKY && p.z > 1.4 && p.y > 0.6 && p.y < 1.1 && abs(p.x) < 0.72 && n.y > 0.75) {
				float wide = 0.04 * sin(p.z * 9.0 + 7.0 * p.x);
				vec4 stands = Noise4(vec4((p.x + wide) * 8.0, (p.x + wide) * 24.0, (p.x + wide) * 57.0, 0.0), vec4(p.z * 2.0, p.z * 3.0 - 0.1 * flow, p.z * 5.0 - 0.2 * flow, 0.0));
				float standing = smoothstep(0.34, 0.78, 0.5 * stands.x + 0.32 * stands.y + 0.18 * stands.z);
				seen = mix(vec3(0.028, 0.032, 0.032), SKY * 0.36, standing);
				base *= mix(0.8, 0.92, standing);
			}
			if (p.z > 1.8 && p.y < 0.56 && n.y > 0.4) seen = mix(vec3(0.06, 0.012, 0.007), vec3(0.4, 0.02, 0.01), smoothstep(0.16, 0.04, abs(abs(p.x) - 0.6)) * (0.35 + brake));
			// Red paint under too much cloud is only chalk.
			mirror = mix(mirror, min(mirror, 0.2), lid);
			// Number and stripes on the roof stay readable from behind.
			float striped = READS * smoothstep(0.065, 0.05, abs(abs(p.x) - 0.395));
			if (kind == 13 && n.y < 0.5) mirror *= 1.0 - 0.6 * READS;
			mirror *= 1.0 - mix(0.45, kind == 13 ? 0.7 : 0.12 + 0.5 * striped, SHEEN) * smoothstep(1.05, 1.2, p.y) * smoothstep(0.6, 0.9, n.y);
			// Where a panel rolls over, the film is thick and lies open to the cloud. It thins out to the car's corners and swells and
			// ebbs slowly along the edge, so it never ends in a line.
			float rolled = smoothstep(0.2 + 0.25 * SHEEN, 0.65, n.y) * smoothstep(0.985, 0.8, n.y) * smoothstep(0.36, 0.5, p.y) * step(p.y, 1.15);
			float swell = 0.65 + 0.35 * sin(p.x * 5.0 + 1.3) * sin(p.z * 2.3 + p.x * 2.1);
			if (n.z > 0.3) swell *= smoothstep(0.74, 0.35, abs(p.x));
			float hung = WET_EDGES * rolled * swell * (1.0 - 0.6 * mud);
			mirror += hung * (1.0 - mirror);
			seen = mix(seen, SKY, 0.8 * hung / max(mirror, 0.01));
			float skies = 0.0; // what the wet roof takes of the open sky
			// On the roof the wind draws the water out into long sheets that hold the cloud. Between them the soaked paint is darker.
			if (flat_ > 0.0) {
				vec4 sheets = Noise4(vec4(p.x * 4.6 + 3.0, p.x * 11.0, p.x * 27.0, 0.0), vec4(p.z * 1.1, p.z * 2.1 - 0.06 * flow, p.z * 3.4 - 0.14 * flow, 0.0));
				float lying = WET_ROOF * flat_ * smoothstep(0.4, 0.62, 0.5 * sheets.x + 0.32 * sheets.y + 0.18 * sheets.z);
				// Number and stripes keep their colour under it, or they would sink into the white.
				lying *= 1.0 - 0.5 * max(striped, kind == 13 ? 1.0 : 0.0);
				base *= mix(1.0, mix(mix(0.56, 0.74, CLEAR_SKY), 0.95, lying), WET_ROOF * flat_);
				// Not where the roof rolls over: there it mirrors all it can, and any more would fray its edge.
				mirror = mix(mirror * (1.0 - 0.45 * WET_ROOF * flat_ * smoothstep(0.96, 0.99, n.y)), min(mirror + 0.16, max(mirror, 0.42)), lying);
				// Over all of it the film mirrors the road ahead: the sky between the tops, the wood only at the outer edges. Not where
				// the roof rolls over to the tailgate, or its lip is one drawn line.
				float level = flat_ * smoothstep(0.90, 0.97, n.y);
				float above = smoothstep(0.30, 0.75, Lane(reflect(-eye, normalize(n + 0.5 * water.xyz)), i.WorldPosition, SKY, 0.12).g);
				float outer = smoothstep(0.42, 0.62, abs(p.x)) * (1.0 - max(striped, kind == 13 ? 1.0 : 0.0));
				base *= 1.0 - ROOF_WOOD * level * outer * (1.0 - above);
				skies = ROOF_SKY * level * above * mix(0.45, 1.3, smoothstep(0.36, 0.62, 0.45 * sheets.x + 0.35 * sheets.y + 0.2 * sheets.z));
			}
			// A drop holds the bright cloud in its upper rim and shades the paint at its lower one.
			float upright = 1.0 - smoothstep(0.35, 0.8, abs(n.y));
			float rim = dot(water.xyz, upright > 0.5 ? vec3(0.0, 1.0, 0.0) : vec3(0.0, 0.0, 1.0)) * water.w;
			base *= 1.0 - 0.4 * smoothstep(0.1, 0.5, -rim) * (1.0 - mud);
			// The tail mirrors the dark road behind it more than the sky.
			mirror *= 1.0 - 0.45 * ROOF_OVER_TAIL * smoothstep(0.5, 0.9, n.z);
			// Seen from above at a flat angle a wet door shows the road beside it, whose bright and dark strips lie on it as level bands.
			// The strips keep their distance from the car, so they stand still on the door while it drives. Dirt breaks them.
			vec3 falls = reflect(-i.View, normalize(i.Normal));
			vec2 far = falls.xz * p.y / max(-falls.y, 0.05);
			// Counted in doublings, or the strips far off would crowd into hairlines.
			float off_ = length(far), band = 1.6 * log2(off_ + 0.1) + 9.0, strip = Noise4(vec4(band, 0.0, 0.0, 0.0), vec4(0.07 * (dot(i.WorldPosition.xz + far, woodPlace.xy) + woodPlace.z), 0.0, 0.0, 0.0)).x;
			// Near the shoulder the panel shows the road far off, and there the strips would lie as thin dark wires along the car.
			strip = mix(strip, 0.5, smoothstep(0.03, 0.09, fwidth(band)));
			float road = WET_SIDES * smoothstep(0.55, 0.8, abs(n.x)) * smoothstep(0.98, 0.86, p.y) * smoothstep(0.3, 0.4, p.y);
			road *= (1.0 - 0.55 * flank) * smoothstep(0.35, 1.6, off_) * mix(0.12, 1.0, smoothstep(0.34, 0.68, strip)) * (1.0 - 0.75 * mud) * (1.0 - 0.9 * heap) * (0.04 + 0.4 * edge2);
			// Deep colours and dark numbers keep more of their own.
			road *= mix(0.3, 1.0, smoothstep(0.03, 0.2, base.g));
			seen = mix(seen, SKY * 0.85, road / max(mirror + road, 0.01));
			mirror += road * (1.0 - mirror);
			// From afar: where the skin mirrors cloud its beads show the paint, and where it is dark they hold the cloud. A run
			// leaves one clear dark track.
			bool lies = n.y > 0.5;
			vec2 along = lies ? p.xz : (abs(n.x) > 0.6 ? vec2(p.z - mix(0.05, 0.7, wind) * p.y, -p.y) : vec2(p.x, -p.y));
			float share = lies ? (p.z > 1.4 && p.y < 1.1 ? 1.2 : 0.55) : p.y > 0.95 ? 0.26 : mix(0.42, 0.27, BUILT_UP);
			if (n.z > 0.5) {
				// On the tail drops hang below each lip and gather at the corners. The middle of a panel runs dry.
				vec3 below = vec3(0.93, 0.722, 0.56) - p.y;
				vec3 hangs = step(0.0, below) * exp(-below / 0.028);
				share = mix(mix(0.75, 0.3, BUILT_UP), mix(2.4, 1.7, BUILT_UP), max(max(hangs.x, max(hangs.y, hangs.z)), smoothstep(0.56, 0.68, abs(p.x)))) * smoothstep(0.4, 0.5, p.y);
			}
			// The bonnet keeps the drops that the driver sees.
			float deep = p.y < 1.15 && (p.z > -0.7 || !lies) ? smoothstep(0.16, 0.06, base.g) : 0.0;
			vec3 skin = BEADED * smoothstep(0.004, 0.009, pixel) * (1.0 - 0.7 * mud) * Skin(along, fwidth(along), share);
			if (kind != 1 || p.y > 1.36) skin *= mix(0.35, kind == 1 ? 0.85 : 0.5, GLINTS);
			// Off the lid and the shoulders water falls in a sheet.
			if (n.z > 0.2) skin.z *= smoothstep(0.35, 0.1, n.y);
			float bright = smoothstep(0.05, 0.4, seen.g * mirror);
			mirror *= 1.0 - bright * (0.6 * skin.x + 0.5 * skin.z);
			base *= 1.0 - max(0.45 * skin.x * (1.0 - skin.y), (lies ? 0.55 : 0.7) * skin.z);
			if (GLINTS > 0.0) skin.y = mix(skin.y, 1.9 * skin.y * skin.y * skin.y, lies ? 1.0 : 0.6);
			float gleam = lies ? 0.19 : n.z > 0.5 ? 0.16 : 0.11;
			vec2 lamp = vec2(abs(p.x) - 0.59, p.y - 0.8);
			float lit = step(0.5, n.z) * smoothstep(0.34, 0.2, length(lamp)) * smoothstep(0.3, 0.55, skin.x);
			float dim = mix(1.0, mix(DIM_BEADS, 1.0, lit), deep);
			gleam *= dim;
			coat = (seen * mirror + SKY * (0.3 * smoothstep(0.2, 0.55, rim) * dim + gleam * skin.y)) * i.Attributes[1].w;
			base *= 1.0 - mirror;
			// Water stands on the lid in flat patches. Each is a small mirror with a lean of its own: which of them hold the cloud and
			// which the wood depends on where the eye is and how the car lies on the road, and the lid's rear edge shows most of it.
			if (WET_LID > 0.0 && p.z > 1.6 && p.y > 0.9 && p.y < 1.05 && n.y > 0.35) {
				vec2 q = vec2(p.x * 5.0 + 1.5 * p.z, p.z * 24.0);
				vec4 stands = Noise4(vec4(q.x, q.x + 0.3, q.x, p.x * 38.0), vec4(q.y, q.y, q.y + 0.3, p.z * 30.0));
				vec2 leans = (stands.yz - stands.x) / 0.3;
				float pools = smoothstep(0.31, 0.72, 0.58 * stands.x + 0.42 * stands.w) * smoothstep(0.35, 0.6, n.y);
				// The gap over the road travels across the lid as the car turns to it, wider than on the lacquer: the water lies flatter.
				float gap = (look.x - 1.5 * lid * p.x) / max(abs(look.z), 0.2) + (look.z > 0.0 ? -woodBack.z : woodBack.z) + 0.45 * leans.x;
				float climbs = look.y / max(length(look.xz), 0.1);
				float skyward = smoothstep(1.35, 0.15, abs(gap)) * smoothstep(-0.8, 0.7, 0.55 * leans.y + 2.7 * (climbs - 0.20));
				base *= 1.0 - LID_DEEP * (1.0 - pools);
				coat += SKY * WET_LID * pools * skyward * (1.0 - 0.5 * mud) * i.Attributes[1].w;
			}
			// Water that runs down upright panels is seen by the darker track it leaves.
			vec2 rill = upright * RILLS * Rills(n.z > 0.5 ? p.xy : vec2(p.z - mix(0.05, 0.7, wind) * p.y, p.y), pixel, flow) * (kind == 1 ? 1.0 : 0.25);
			base *= 1.0 - 0.4 * rill.x;
			coat += SKY * (0.05 * rill.y * dim + skies) * i.Attributes[1].w;
			rough = 0.65;
			// The tail lamps redden what is round them: the paint, the plate and most of all the shelf below.
			if (p.z > 1.8) {
				vec2 to = vec2(abs(p.x) - 0.59, (p.y - 0.8) * 0.8);
				float near = exp(-dot(to, to) * mix(34.0, 24.0, LAMPS_BLOOM)) * (n.y > 0.4 ? 1.6 * step(p.y, 0.6) : 0.5);
				// Close to the frame the lamp's own light lies on the wet paint.
				float beside = length(max(abs(vec2(abs(p.x) - 0.592, p.y - 0.797)) - vec2(0.091, 0.074), 0.0));
				near += LAMP_HALO * exp(-beside * 26.0) * (kind == 1 ? 1.0 : 0.3);
				coat += (base * 0.5 + 0.02) * vec3(1.0, 0.045, 0.02) * near * mix(0.42 + 0.8 * brake, 0.8 + 2.0 * brake, LAMPS_BLOOM);
			}
		}
	} else if (wheel) {
		rough *= 0.7;
	}
	// Lamp dishes, tyres, hubs and what lies in the wells send no rays of their own: they are the places whose light goes
	// from wall to wall the longest, and none of them shows a picture of anything.
	// The frame lights an upright panel nearly as well as the roof. Under white cloud a face takes light by how much of the sky
	// it looks at, and by how much of that the rest of the car leaves free, which is baked into the vertices. The road below
	// lies in the car's own shade.
	if (kind == 1 || kind == 13 || kind == 9) {
		float clear = i.Attributes[1].w;
		float light = mix(mix(0.2, 1.0, pow(0.5 + 0.5 * n.y, 1.2)), mix(0.06, 1.35, pow(0.5 + 0.5 * n.y, 1.9)), DEEP_SIDES);
		// Under water a colour is deeper than dry, and white stays white.
		base *= mix(vec3(1.0), base / max(max(base.r, max(base.g, base.b)), 1e-4), mix(0.4 * DEEP_SIDES, 0.75, DEPTH) * (1.0 - hides));
		// The tail looks back down the open road.
		light += mix(0.35, 0.18, ROOF_OVER_TAIL) * smoothstep(0.2, 1.0, n.z) * (1.0 - n.y * n.y);
		light *= mix(ROAD_SHADE * (1.0 - 0.6 * DEPTH), 1.0, smoothstep(0.2, 0.8, p.y)) * mix(0.1, 1.0, smoothstep(0.1, 0.95, clear));
		light *= 1.0 + 0.3 * ROOF_OVER_TAIL * smoothstep(0.7, 0.95, n.y) * smoothstep(1.0, 1.15, p.y);
		// The white shell gives up most to the wood: a wall of dark trees stands on either side, and the road gives little back.
		light *= mix(1.0, mix(mix(0.46, 0.7, smoothstep(0.35, 1.0, p.y)), 0.68, smoothstep(0.35, 0.9, n.y)), DIRECTED * smoothstep(0.25, 0.7, max(abs(n.x), n.y)));
		// Dull dirt throws light back to all sides, so a caked door is not lost in the car's own shade.
		// White vinyl on the door and the plate under its own two bulbs.
		float board = kind == 9 ? 1.0 : kind == 13 ? step(0.6, abs(n.x)) * step(0.385, p.y) * step(p.y, 0.845) * step(abs(p.z + 0.15), 0.302) : 0.0;
		light *= 1.0 - 0.25 * FORM * smoothstep(0.55, 0.8, abs(n.x)) * smoothstep(0.93, 0.8, p.y);
		light = mix(light, kind == 9 ? 1.05 : 0.6, 0.8 * BOARDS * board);
		light = max(light, mix(0.46, 0.3, SOAKED) * heap * hides * smoothstep(0.1, 0.8, clear) * smoothstep(0.22, 0.42, p.y));
		base *= 0.42 * light * (1.0 + (0.6 * SPLASHED + 1.0 * heap) * hides * (1.0 - 0.6 * SOAKED));
		if (SKY_EDGE > 0.0 && p.z > -0.75) {
			// The roof's edge and the shoulder are bent so tightly that some part of them always mirrors the cloud.
			float edge = smoothstep(0.3, 0.6, n.y) * smoothstep(0.985, 0.88, n.y) * smoothstep(0.35, 0.6, abs(n.x));
			edge *= p.y > 1.2 ? 1.0 : smoothstep(0.84, 0.9, p.y) * smoothstep(1.02, 0.97, p.y);
			coat += SKY_EDGE * SKY * (0.3 + 0.08 * FORM) * edge * (0.7 + 0.6 * clouds.y) * (1.0 - 0.6 * mud) * clear;
		}
		// The sills see only the car's own shade, and the door's number stays dark whatever the lacquer round it mirrors.
		float side = OWN_SHADE * smoothstep(0.55, 0.8, abs(n.x));
		if (kind == 13) coat *= 1.0 - (0.45 + 0.2 * BOARDS) * side;
		coat *= 1.0 - 0.3 * FORM * side * smoothstep(0.86, 0.74, p.y);
		float sinks = 1.0 - 0.4 * side * (1.0 - board) * smoothstep(0.46, 0.26, p.y);
		base *= sinks;
		coat *= sinks;
	}
	if (kind == 3 || kind == 5 || kind == 10 || kind == 12 || kind == 14 || i.Attributes[1].w < 0.5) rough = max(rough, 0.65);

	// The arch's edge is a black strip of rubber, so that the painted lip above it is thin.
	if (kind == 1 && abs(p.x) > 0.8) {
		float lip = length(vec2(abs(p.z) - 1.27, max(p.y - 0.33, 0.0)));
		float strip = smoothstep(0.388 + 0.5 * pixel, 0.388 - 0.5 * pixel, lip);
		base = mix(base, vec3(0.008), strip);
		coat *= 1.0 - 0.85 * strip;
		// The lip leans in over the gap, so its inner half is in shade.
		float turnsIn = 1.0 - 0.5 * OWN_SHADE * smoothstep(0.45, 0.388, lip);
		base *= turnsIn;
		coat *= turnsIn;
	}

	// The shut lines are black. The cast shade knows the car alone, not the dark road that the bumper hangs over, nor that
	// the foot of the tail and the bumper's shelf mostly see each other's dirt.
	if ((kind == 1 || kind == 13 || kind == 9) && p.z > 1.3) {
		float shade = n.z > 0.2 ? 1.0 - 0.98 * Hatch(p, pixel) : 1.0;
		if (p.z > 1.85 && p.y > 0.548 && n.z > 0.4) shade *= mix(0.45, 1.0, smoothstep(0.548, 0.63, p.y));
		if (p.z > 1.85 && p.y < 0.56 && n.y > 0.4) shade *= mix(0.4, 0.85, smoothstep(0.0, 0.1, p.z - 1.915 - 0.1 * (1.0 - p.x * p.x * 2.163)));
		if (p.z > 1.75 && p.y < 0.46 && n.y < 0.4) shade *= mix(0.3, 0.95, smoothstep(0.33, 0.45, p.y));
		base *= shade;
		glow *= shade;
		coat *= shade;
	}
	if ((kind == 1 || kind == 13) && abs(n.x) > 0.6 && p.z < 1.0) {
		vec2 joint = JOINTS * Joints(p, pixel);
		float shade = (1.0 - 0.98 * joint.x) * (1.0 - mix(mix(0.4, 0.55, DEPTH), 0.75, OWN_SHADE) * joint.y);
		base *= shade;
		coat *= shade;
	}
	// The tail's lowest edge looks at nothing but the dark road it hangs over.
	if (p.z > 1.6 && p.y < 0.4 && !wheel) {
		float sunk = 1.0 - SOFT_FOOT * 0.72 * smoothstep(0.37, 0.29, p.y);
		base *= sunk;
		coat *= sunk;
		glow *= sunk;
		rough = mix(0.8, rough, sunk);
	}
	// Some metres of rain lie before the car, and no black behind them is quite black.
	if (p.y > 0.55 && !wheel && kind != 3 && kind != 5) coat += SKY * (kind == 0 || kind == 4 || kind == 18 ? 0.028 : 0.006) * (0.5 + 0.5 * wind);
	// The wheels' mist hangs behind the tail, thickest low down. RallyWeather draws most of it.
	if (n.z > -0.2 && p.z > 1.4) {
		float mist = mix(0.035, 0.01, WASHED) * wind * smoothstep(0.95, 0.3, p.y);
		base *= 1.0 - mist;
		coat = mix(coat, SKY * 0.5, mist);
	}
	// Last of all the road's film. The bonnet and what else the driver sees of his car stay as they are.
	bool thrownOn = kind == 1 || kind == 13 || kind == 9 || (kind >= 6 && kind <= 8) || (kind == 0 && p.y < 0.47 && p.z > 1.88);
	if (ROAD_COAT > 0.0 && thrownOn && n.y < 0.6 && ((n.z > 0.35 && p.z > 1.3 && p.y < 1.24) || (abs(n.x) > 0.55 && p.y < 0.93 && (p.z > -0.7 || p.y < 0.72)))) {
		float gap, dull;
		vec4 road = RoadFilm(p, n, kind, pixel, gap, dull);
		road.a *= 1.0 - 0.7 * held;
		float stays = 1.0 - ROAD_COAT * road.a, shut = 1.0 - 0.62 * min(gap, 1.0);
		base *= stays * shut;
		coat = (coat * stays * (1.0 - 0.55 * dull) + road.rgb * (1.0 - stays)) * shut;
		glow *= stays * (1.0 - 0.55 * dull);
	}
	// Then the large light and shade on tail, arches and edges, over paint and dirt alike.
	if ((kind == 1 || kind == 13 || kind == 9) && p.y < 1.4) {
		float aside = abs(p.x), lit = 1.0;
		if (p.z > 1.86 && n.z > 0.45 && p.y > 0.55 && p.y < 0.94) {
			// It leans to the sky at its upper edge and turns away from it at both corners. Water drains down it in soft ways.
			vec4 wet = Noise4(vec4(p.x * 2.6 + 3.0, p.x * 7.0, p.x * 31.0 + 2.0 * clouds.x, p.x * 5.0), vec4(p.y * 3.1, p.y * 5.0, p.y * 2.6, p.y * 3.5 + 9.0));
			float upper = smoothstep(0.76, 0.88, p.y) * smoothstep(0.45, 0.2, n.y), way = smoothstep(0.55, 0.85, wet.z) * smoothstep(0.3, 0.65, wet.w);
			lit += TAIL_LIT * (0.55 * upper - 0.22 * smoothstep(0.80, 0.735, p.y) * smoothstep(0.70, 0.735, p.y));
			lit *= 1.0 - 0.30 * TAIL_LIT * smoothstep(0.42, 0.84, aside) * (1.0 - 0.5 * upper);
			lit *= 1.0 + TAIL_LIT * (0.95 * (0.6 * wet.x + 0.4 * wet.y - 0.5) + 0.30 * way - 0.20 * smoothstep(0.42, 0.15, wet.z));
			float seams = smoothstep(0.016 + pixel, 0.0, abs(p.y - 0.888)) + 0.8 * smoothstep(0.009 + pixel, 0.0, abs(p.y - 0.710)) + Hatch(p, 1.6 * pixel);
			lit *= 1.0 - TAIL_SEAMS * min(seams, 1.0) * (0.45 + 0.75 * wet.y);
			coat *= 1.0 - 0.5 * held;
			coat += SKY * TAIL_HAZE * (1.0 - 0.7 * held) * smoothstep(0.71, 0.90, p.y) * (0.55 + 0.45 * way + 0.6 * wet.x) * smoothstep(0.6, 0.2, n.y) * (1.0 - 0.4 * smoothstep(0.5, 0.84, aside));
		} else if (aside > 0.66 && n.z < 0.8) {
			float hub = p.z > 0.0 ? p.z - 1.27 : p.z + 1.27, around = length(vec2(hub, p.y - 0.315));
			vec4 worn = Noise4(vec4(p.z * 3.1, p.z * 9.0, p.z * 23.0, p.z * 5.0), vec4(p.y * 4.0 + 2.0, p.y * 7.0, p.y * 9.0, p.y * 3.0));
			if (aside > 0.765 && around < 0.56 && p.y > 0.3) {
				// Only the top of an arch looks at the sky. Its foot behind the wheel wears the most dirt, and the body shades its root.
				float top = smoothstep(0.15, 1.0, (p.y - 0.315) / around), on = ARCH_WORN * smoothstep(0.56, 0.51, around);
				float stained = 0.55 * worn.y + 0.45 * worn.z, foot = smoothstep(0.75, 0.1, top + 0.5 * (worn.y - 0.5));
				lit *= mix(1.0, mix(0.50, 0.92, top * top) * (0.55 + 0.75 * stained), on);
				lit *= 1.0 - on * 0.62 * exp(-pow((around - 0.512) / (0.016 + pixel), 2.0)) * (0.5 + 0.8 * worn.x);
				coat = mix(coat, coat * vec3(1.0, 0.90, 0.78), on * foot);
			} else {
				// The flank gets darker and more uneven towards the sill.
				lit *= 1.0 - 0.38 * ARCH_WORN * smoothstep(0.84, 0.45, p.y) * smoothstep(0.35, 0.7, 0.6 * worn.x + 0.4 * worn.y);
			}
			// Not along the front wings, which the driver sees.
			float line_ = smoothstep(-0.72, -0.55, p.z) * smoothstep(0.80, 0.88, p.y) * smoothstep(0.98, 0.85, n.y);
			lit *= 1.0 - EDGE_BROKEN * line_ * smoothstep(0.30, 0.55, 0.6 * worn.x + 0.4 * worn.w);
		}
		base *= lit;
		coat *= lit;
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
	float swept = 0.0;
	if (kind == 2 && n.z > 0.3) {
		// The rear wiper keeps a fan clear in the dirt that the wake lays on the rest.
		vec2 off = vec2(p.x, (p.y - 0.948) / 0.73);
		float far = length(off), soft = 0.012 + pixel;
		float fan = smoothstep(0.43 + soft, 0.43 - soft, far) * smoothstep(0.035 - soft, 0.035 + soft, off.y);
		swept = fan;
		// Thicker to the pane's edges, and pushed up in a seam where the blade turns back.
		float side = smoothstep(0.3, 0.62, abs(p.x)) + smoothstep(1.2, 1.31, p.y);
		float seam = smoothstep(0.012 + pixel, 0.003, abs(far - 0.437)) * smoothstep(0.0, 0.06, off.y);
		film = mix(dirt * (0.6 + 0.9 * clouds.y + 0.4 * side), film * 0.25, fan) + 0.6 * dirt * seam * (0.4 + clouds.x);
	}
	vec3 glare = vec3(0.015) * mirror;
	vec2 rill = vec2(0.0);
	float covered = 0.0; // by the crew
	vec3 open_ = vec3(0.0); // the sky that the rear pane throws back
	float shut = 0.0; // how much the drawn cabin hides of what stands behind the pane
	if (!inside) {
		// The panes mirror the road as the paint does. The rear one is bent more than its mesh is, so that the wood stands
		// in its foot and at both sides, with the cloud between.
		vec3 eye = normalize(Carry(i.View, worldX, worldY, carX, carY) + n * dot(i.View, i.Normal));
		vec3 bent = n + water.xyz * 0.9;
		if (kind == 2 && n.z > 0.3) {
			bent += vec3(0.5 * p.x, mix(-0.62, -0.1, smoothstep(0.95, 1.3, p.y)), 0.0);
			mirror = mix(max(mirror, 0.17), clamp((0.3 + 0.2 * PANE_WOOD) * mirror, 0.015 + 0.015 * PANE_WOOD, 0.05 + 0.03 * PANE_WOOD), CABIN);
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
			float bar = 0.0, lit = 0.0;
			for (int k = 0; k < 4; ++k) {
				float s = (k & 1) == 0 ? 1.0 : -1.0;
				vec3 from = k < 2 ? vec3(0.5 * s, 0.66, 1.4) : vec3(0.52 * s, 0.62, 1.45), way = (k < 2 ? vec3(-0.5 * s, 1.24, 0.6) : vec3(0.535 * s, 1.285, 0.53)) - from;
				// How far the ray through the pane passes above the tube's middle.
				vec3 over = normalize(cross(way, eye));
				over *= over.y < 0.0 ? -1.0 : 1.0;
				float thick = mix(0.0195, 0.024, CABIN), off = dot(p - from, over) / thick, soft = pixel / thick;
				vec3 cut = cross(way, over);
				float along = dot(way, p - eye * dot(p - from, cut) / dot(eye, cut) - from) / dot(way, way);
				float on = smoothstep(1.0 + soft, 1.0 - soft, abs(off)) * step(0.0, along) * step(along, 1.0);
				bar = max(bar, on);
				lit = max(lit, on * smoothstep(0.35, 0.95, off));
				tube = max(tube, on * mix(0.012, 0.085, smoothstep(-0.2, 0.9, off)) * mix(1.0, 0.9, CABIN));
			}
			// The two in front, as far as an eye behind the car makes them out: the crown of a helmet over the head rest and the
			// shell of a seat, all of it behind the cage. They sit nearer to the pane than the real seats, which its upper edge
			// would hide.
			vec3 crew = p - eye * (p.z - 1.0) / max(eye.z, 0.2);
			vec2 head = vec2(abs(crew.x) - mix(0.32, 0.28, CABIN), crew.y - (crew.x > 0.0 ? 0.955 : 0.97) + 0.025 * CABIN);
			float blur = 0.012 + pixel;
			float rest = length(max(abs(head + vec2(0.0, mix(0.035, 0.105, CABIN))) - vec2(0.055, 0.03), 0.0)) - 0.035;
			float shell = length(max(abs(head + vec2(0.0, 0.33)) - vec2(0.115, 0.135), 0.0)) - 0.1;
			float seat = CREW * smoothstep(blur, -blur, min(rest, shell));
			float helmet = CREW * smoothstep(0.115 + blur, 0.115 - blur, length(head * vec2(1.0, 0.88))) * (1.0 - seat);
			float hidden = 1.0 - 0.6 * min(film, 1.0);
			covered = hidden * max(helmet, seat);
			glare *= 1.0 - 0.8 * covered;
			if (CABIN > 0.0) {
				// Daylight from the doors' windows and the windscreen lies weakly on roof and pillars, and as a rim on the seats' shoulders.
				float edge = smoothstep(-0.034, -0.008, min(rest, shell)) * smoothstep(-0.32, -0.05, head.y);
				float dusk = 0.004 + 0.022 * smoothstep(0.35, 0.75, abs(crew.x)) + 0.02 * smoothstep(1.0, 1.25, crew.y);
				glare += CABIN * hidden * sky * (dusk * (1.0 - max(helmet, seat)) + (0.09 * edge + 0.016) * seat);
				shut = 0.92 * CABIN * hidden;
			}
			glare += sky * hidden * (helmet * (crew.x > 0.0 ? vec3(0.9) : vec3(0.75, 0.2, 0.14)) * mix(0.01, mix(0.17, 0.2, CABIN), smoothstep(0.0, 1.1, (head.y + 0.4 * head.x) / 0.115)) + 0.012 * seat);
			// Where the pane shows the sky it hides them.
			// Dirt and water on the pane weaken the tubes in places, but never cut them.
			float weakens = 0.6 + 0.4 * smoothstep(0.32, 0.58, 0.65 * clouds.x + 0.35 * clouds.y) * hidden;
			glare *= 1.0 - DIM_CAGE * 0.6 * bar;
			glare += DIM_CAGE * sky * weakens * (0.034 * bar + 0.055 * lit);
			glare += (1.0 - DIM_CAGE) * sky * min(tube, vec3(0.1)) * (1.0 - 0.6 * min(film, 1.0)) * mix(smoothstep(0.09, 0.03, glare.g), 1.0, 0.7 * CABIN);
			glare += sky * 0.05 * Threads(p.x, p.y, 0.09, 0.4, 0.3 * flow);
			// The sky over the road behind, between the tops of the wood on both sides. The pane is bent more than its mesh is, so the
			// gap stands in its upper part, and in a slide, when it looks at the wood beside the road, the sky over the tops does. It
			// only adds light: the people and the tubes go on through it.
			float high = clamp((p.y - 0.95) / 0.36, 0.0, 1.0);
			vec3 up = reflect(-eye, normalize(n + 0.3 * water.xyz + vec3(0.26 * p.x + 0.03 * (clouds.y - 0.5), (0.62 + min(abs(woodBack.z), 0.6)) * high * sqrt(high) - 0.80 + 0.06 * (clouds.x - 0.5), 0.0)));
			// Where the mirrored ray runs sideways to the car the tops would lie down and end in shards, so there the sky goes out softly.
			float straight = smoothstep(0.20, 0.62, up.z / max(length(up.xz), 0.001));
			vec3 mirrored = Lane(up, i.WorldPosition, sky, mix(0.16, 0.07, straight));
			vec3 gap = max(mirrored - sky * 0.36, 0.0) * straight * smoothstep(0.42, 0.74, high) * mix(0.7, 1.35, high) * mix(0.65, 1.25, smoothstep(0.3, 0.7, clouds.y));
			// Under the sky and out to both edges the wood goes on, very low.
			vec3 wood = Lane(normalize(vec3(up.x * 0.8, abs(up.y) * 0.25 + 0.05, max(up.z, 0.25))), i.WorldPosition, sky, 0.045);
			open_ = (PANE_SKY * gap + PANE_TRUNKS * max(min(wood, sky * 0.36) - sky * 0.10, 0.0) * smoothstep(0.10, 0.45, abs(p.x))) * (1.0 - 0.85 * covered);
			// Each run has washed its way clean of dirt.
			rill = RILLS * Rills(p.xy + vec2(0.31, 0.0), pixel, flow);
			film *= 1.0 - 0.8 * max(rill.x, rill.y);
			glare *= 1.0 - 0.65 * rill.x;
			glare += sky * 0.3 * rill.y;
		}
	}
	if (kind == 2 && !inside) {
		// Beads hold the cloud where the pane is dark and break it where it shows cloud. The wiper leaves fewer in its fan.
		// Moved aside on the rear pane, or a large drop would sit right on the cage's crossing, and none there is as bright as a lamp.
		vec2 along = n.z > 0.3 ? vec2(p.x + 0.47 * DIM_CAGE, -p.y) : vec2(p.z - mix(0.05, 0.7, wind) * p.y, -p.y);
		vec3 skin = BEADED * smoothstep(0.004, 0.009, pixel) * Skin(along, fwidth(along), n.z > 0.3 ? mix(mix(1.5, 1.1, DIM_CAGE), mix(1.2, 0.5, DIM_CAGE), swept) : 0.7);
		glare *= 1.0 - max(0.55 * skin.x, 0.5 * skin.z);
		glare += sky * 0.16 * (n.z > 0.3 ? min(skin.y, 1.0 - 0.45 * DIM_CAGE) : skin.y) * (1.0 - 0.6 * covered);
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
		// The mirror lies on the film, not under it: dimmed by it, the sky would end in the round edge of the wiper's fan.
		glare += open_;
	}
	// The road's film creeps from the frame into the pane's two lower corners, ragged, and leaves the rest of it alone.
	float crept = kind == 2 && n.z > 0.3 && !inside ? ROAD_COAT * smoothstep(0.42, 0.72, 0.55 * clouds.x + 0.45 * clouds.y + 0.75 * smoothstep(0.42, 0.62, abs(p.x)) + 0.75 * smoothstep(1.04, 0.955, p.y) - 0.92) : 0.0;
	float body = kind == 4 ? 0.05 : (inside ? 0.1 : kind == 2 && n.z > 0.3 ? 0.18 : 0.28);
	if (screen) body = 0.2;
	float alpha = clamp(mix(body, 1.0, mirror) + film * (kind == 2 && n.z > 0.3 ? 0.35 + 0.25 * ROAD_FILM : 0.35) + water.w * 0.12 + 0.25 * rill.x, 0.0, 1.0);
	alpha = max(alpha, max(0.85 * covered, shut));
	o.Albedo = mix(i.Attributes[0].rgb * (1.0 - 0.8 * step(0.01, shut)), kind == 2 && n.z > 0.3 ? vec3(0.050, 0.053, 0.052) : mix(vec3(0.13, 0.112, 0.092), vec3(0.085, 0.074, 0.062), SPLASHED), min(film * 0.8, 1.0));
	o.Emissive = glare / max(alpha, 0.05) + (kind == 4 ? vec3(1.0, 0.93, 0.8) * 0.015 : vec3(0.0));
	o.Normal = normal;
	o.Roughness = 0.08;
	o.Albedo *= 1.0 - crept;
	o.Emissive = (o.Emissive * alpha * (1.0 - crept) + vec3(0.034, 0.030, 0.026) * mix(0.6, 1.3, clouds.y) * crept) / max(max(alpha, crept), 0.05);
	alpha = max(alpha, crept);
	o.Occlusion = inside ? 0.25 : 0.6;
	o.Specular = inside ? 0.0 : kind == 2 && n.z > 0.3 ? 0.5 * (1.0 - 0.85 * CABIN) : 0.5;
	o.Alpha = alpha;
}
]]

return Paint
