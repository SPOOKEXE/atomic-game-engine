--!strict
-- What the road and the wood's floor look like: two shaders over the surfaces of `Paint`.
--
-- The road is painted from metres along it and metres aside, which every vertex carries: lanes, ruts, repairs and
-- markings follow the bends, and no strip of paint floats over the ground. Anything narrow is drawn as the share of a
-- pixel it covers, so lines stay calm far off. Water is a level laid over the road's own small heights: stones come
-- out of a puddle one by one along its shore.

local Day = require(script.Parent.Parent.RallyWeather.Day)
local Ground = require(script.Parent.Ground)
local Path = require(script.Parent.Path)
local Paint = require(script.Parent.Paint)
local Posts = require(script.Parent.Posts)
local Puddle = require(script.Parent.Puddle)

local Look = {}

local COMMON = [==[
#pragma texture skins[LAYER_COUNT]
#pragma texture reliefs[LAYER_COUNT]

const float HALF_WIDTH = HALF_WIDTH_VALUE;
const float SHOULDER = SHOULDER_VALUE;
const float RIM = HALF_WIDTH + SHOULDER;
const float LANE = LANE_VALUE;
const float ROAD_LENGTH = ROAD_LENGTH_VALUE;
const float START_ALONG = START_ALONG_VALUE;

const float ASPHALT = 0.0;
const float REPAIR = 1.0;
const float BREAKS = 2.0;
const float GRAVEL = 3.0;
const float LITTER = 4.0;
const float MOSS = 5.0;
const float MUD = 6.0;
const float MACRO = 7.0;
const float THATCH = 8.0;

float Hash(vec2 p) {
	vec3 q = fract(vec3(p.xyx) * 0.1031);
	q += dot(q, q.yzx + 33.33);
	return fract((q.x + q.y) * q.z);
}

vec2 Hash2(vec2 p) {
	vec3 q = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
	q += dot(q, q.yzx + 33.33);
	return fract((q.xx + q.yz) * q.zy);
}

// One surface at a place. `Lean` is what its relief adds to the normal, along the two directions of the place.
struct Mat {
	vec3 Colour;
	float Height;
	vec2 Lean;
	float Rough;
	float Open;
};

Mat Read(float layer, vec2 uv, vec2 dx, vec2 dy) {
	vec4 skin = textureGrad(skins, vec3(uv, layer), dx, dy);
	vec4 relief = textureGrad(reliefs, vec3(uv, layer), dx, dy);
	return Mat(skin.rgb * skin.rgb, skin.a, relief.xy * 2.0 - 1.0, relief.b, relief.a);
}

Mat Blend(Mat a, Mat b, float share) {
	return Mat(mix(a.Colour, b.Colour, share), mix(a.Height, b.Height, share), mix(a.Lean, b.Lean, share),
		mix(a.Rough, b.Rough, share), mix(a.Open, b.Open, share));
}

// Lays `b` over `a`: `share` of it, coming in between the high places of `a` first.
Mat Over(Mat a, Mat b, float share) {
	float rise = (b.Height - a.Height) * 0.9;
	return Blend(a, b, smoothstep(0.15, 0.85, share + rise * share * (1.0 - share) * 3.4));
}

// A surface that never shows its tile: two copies, one turned and shifted, which give way to each other in patches.
Mat ReadWide(float layer, vec2 at, vec2 dx, vec2 dy, float metres, float patches) {
	float scale = 1.0 / metres;
	const mat2 TURN = mat2(0.8, 0.6, -0.6, 0.8);
	Mat a = Read(layer, at * scale, dx * scale, dy * scale);
	Mat b = Read(layer, TURN * at * scale * 0.87 + 0.37, TURN * dx * scale * 0.87, TURN * dy * scale * 0.87);
	b.Lean = b.Lean * TURN;
	return Blend(a, b, smoothstep(0.4, 0.6, patches + (b.Height - a.Height) * 0.25));
}

vec4 Macro(vec2 at, float metres) {
	return texture(skins, vec3(at / metres, MACRO));
}

// The wood's floor, by how far aside of the road it lies: grass where light comes in, needles and moss under the trees.
Mat Floor(vec2 at, vec2 dx, vec2 dy, float off, out float wet) {
	vec4 broad = Macro(at, 43.0), near = Macro(at + 17.0, 11.0);
	float grass = smoothstep(19.0, 10.0, off + (broad.r - 0.5) * 26.0);
	float moss = smoothstep(0.44, 0.70, broad.g * 0.6 + near.r * 0.4 + 0.03);
	float mud = smoothstep(0.56, 0.80, broad.b * 0.45 + near.g * 0.55);
	Mat m = ReadWide(LITTER, at, dx, dy, 2.1, near.b);
	if (moss > 0.0) {
		// Old and soaked it is a dull olive. Needles and dead grass lie all through it, or its patches would glow like new turf.
		Mat old = ReadWide(MOSS, at, dx, dy, 1.7, near.g);
		vec4 strewn = Macro(at + 5.0, 2.3);
		old.Colour = mix(old.Colour, dot(old.Colour, vec3(0.2126, 0.7152, 0.0722)) * vec3(1.16, 1.0, 0.62), 0.55) * (0.50 + 0.30 * strewn.r);
		m = Over(m, old, moss * mix(0.30, 0.95, smoothstep(0.42, 0.60, strewn.g)));
	}
	if (grass > 0.0) m = Over(m, ReadWide(THATCH, at, dx, dy, 1.9, near.a), grass * (0.55 + 0.45 * smoothstep(0.35, 0.6, near.r)));
	if (mud > 0.0) m = Over(m, ReadWide(MUD, at, dx, dy, 2.6, near.r), mud * 0.8);
	m.Colour *= 0.62 + 0.76 * broad.a;
	wet = mud;
	return m;
}
]==]

local ROAD = [==[
// What can be taken out alone, each from 0 (as if it were not there) to 1.
// Few wide sheets of standing water with soft torn edges, on tar that hardly shines between them. Set in `Puddle.luau`.
const float SHEETS = SHEETS_VALUE;
// Single spruces stand dark before the pale sky in those sheets.
const float FIRS = 1.0;
// The tail lamps glow red on the wet road behind the car.
const float LAMP_GLOW = 1.0;
// From the driver's seat the sheets are a soft sheen with a broken edge, and the wood lies in them in uneven dark shapes.
const float SEAT_SHEEN = 1.0;
// At speed the car is a dim, torn and drawn out shape in the wet road, and not a second car. At 30 km/h it is still clear.
const float THIN_TAIL = 0.6;
// The tar ends in bites and crumbs, gravel lies over the outer line, and that line is worn. Set in `Ground.luau`.
const float BROKEN = BROKEN_VALUE;
// Paler tar in lengths and repairs of different age, with less of a comb along the lanes.
const float PALE = 1.0;
// How strongly the lines of drawn-out stones show near a fast car. It goes with the shutter: a longer one bears more.
const float STREAKS = 0.30;
// Seams and cracks are thin, grey and interrupted.
const float THIN_SEAMS = 1.0;
// Mud is a thin wash with a wet dark rim, and only by the verge it lies thick.
const float THIN_MUD = 1.0;
// Oil that engines dripped, tongues of running water, needles and leaves on the road close to the eye behind the car.
const float LITTERED = 1.0;
// The white lines are years old: a light grey with bare places.
const float WORN_LINES = 1.0;
// A pool close to the eye behind the car is dark and clear, with a soaked rim round it.
const float CLEAR_POOLS = 1.0;
// From outside the road is one calm wet face: hardly a pool, faint stains, and a broad broken glare where the sky shows between
// the trees. `Puddle.luau` still tells the car of every hollow, and the film is deeper and smoother there.
const float CALM = 1.0;
// How deep a hollow must be to be seen as a pool then, in the measure of `level`.
const float STANDS_FROM = 1.7;
// Two facts that stand only once on the whole loop, in metres aside and along, each as its middle and half its size: a length of
// lane that was sawn out and laid anew in pale tar, and a smaller dark repair in its far corner.
const vec4 PALE_PATCH = vec4(4.7, 43.5, 1.7, 3.5);
const vec4 DARK_PATCH = vec4(5.45, 45.75, 0.60, 0.75);
// And a fan of sand that rain has washed out of the verge on the inside of a bend: from where to where along, and how far in.
const vec3 FAN = vec3(82.0, 112.0, 2.6);

// Where the car's rear axle went a moment ago and how the car lay there, at every WAKE_STEP along and the newest first.
// `Wake.luau` packs the two into one number, see `Kept`.
#pragma parameter vec4 wakeA = 0, 0, 0, 0
#pragma parameter vec4 wakeB = 0, 0, 0, 0
#pragma parameter vec4 wakeC = 0, 0, 0, 0
#pragma parameter vec4 wakeHead = 0, 0, 0, 0 // metres along and aside now, how strong and 2 more for a low eye, 4 more for each sixteenth of its speed and 128 times the bits of the posts that are down, and 0 or how the car lies and brakes (see Mirrored)
const float WAKE_STEP = ROAD_LENGTH / floor(ROAD_LENGTH / 3.0 + 0.5);
// Metres from the car's middle back to its rear axle.
const float REAR = 1.27;

// How strong the car's track in the water is, 0 to 1. `seat` is 1 when the eye is as low as the driver's, from where the road
// is seen along and not from above. A material has room for 16 numbers, so the two share one.
float Strength(out float seat) {
	float rest = mod(wakeHead.z, 4.0);
	seat = rest > 1.5 ? 1.0 : 0.0;
	return rest - 2.0 * seat;
}

// How fast the car goes: 0 up to 30 km/h, 1 from 70 on.
float Fast() {
	return floor(mod(wakeHead.z, 128.0) / 4.0) / 16.0;
}

// The sine of the car's turn to the road's right, and in `eighths` how bright its brake lamps are.
float CarTurned(out float eighths) {
	eighths = floor((wakeHead.w - 1.0) / 4.0);
	return wakeHead.w - 2.0 - 4.0 * eighths;
}

// One kept place: metres aside of the rear axle, and the sine of the car's turn there.
vec2 Kept(float pair) {
	float turned = floor(pair / 8192.0);
	return vec2((pair - 8192.0 * turned) / 256.0 - 16.0, turned / 128.0 - 1.0);
}

// What four tyres have just done to the water here, each 0 to 1.
struct Track {
	float Wiped; // pressed dry
	float Edge; // the line of water pushed up beside it
	float Foam;
};

// The way of one axle past a place, whose tyres run `apart` to both sides of `middle`. `since` is metres from the axle on.
// `wanders` is how many metres its edge lies further in or out here, and `closes` (about 0 to 1) how soon water is back here.
void Roll(inout Track track, float from, float since, float slid, float torn, float wanders, float closes, float strong) {
	if (since <= 0.0) return;
	// A tyre that slides lies across its way and wipes a wider track.
	float half_ = 0.105 + 0.22 * slid, off = abs(from);
	// Water runs back into it, here at once and there some strides later, and from both sides: it gets narrower, fainter and softer.
	float stays = strong * smoothstep(0.0, 0.25, since) * smoothstep(33.0, 15.0, since), filled = clamp(since * (0.05 + 0.10 * closes), 0.0, 1.0);
	float soft = 0.05 + 0.06 * filled, rest = half_ - 0.07 * filled;
	track.Wiped = max(track.Wiped, stays * (1.0 - 0.85 * filled) * smoothstep(rest + soft, rest - soft, off + wanders * (1.0 + filled)));
	// What was pushed aside lies there as a low swell with no line of its own, in some places only.
	float line = (off - half_ - 0.07 + wanders) / (0.050 + 0.03 * slid);
	track.Edge = max(track.Edge, 0.5 * stays * exp(-line * line) * smoothstep(0.36 + 0.02 * since, 0.62 + 0.02 * since, torn + 0.12 * slid) * smoothstep(20.0, 4.0, since));
}

// `stepX` and `stepY` are how far a pixel reaches, metres aside and along.
Track Wake(float along, float aside, vec2 stepX, vec2 stepY) {
	Track track = Track(0.0, 0.0, 0.0);
	float seat, strong = Strength(seat);
	if (strong <= 0.0) return track;
	float behind = mod(wakeHead.x - along + 0.5 * ROAD_LENGTH, ROAD_LENGTH) - 0.5 * ROAD_LENGTH;
	if (behind <= -REAR || behind >= 33.0 || abs(aside - wakeHead.y) > 12.0) return track;
	// Water that a rolling tyre has thrown lies in long rags, a hand wide and a stride long, and in bursts some strides apart.
	float laps = floor(ROAD_LENGTH / 11.0 + 0.5) / ROAD_LENGTH, spells = floor(ROAD_LENGTH / 9.0 + 0.5) / ROAD_LENGTH;
	vec2 across = vec2(stepX.x, stepY.x), onward = vec2(stepX.y, stepY.y);
	vec4 rags = textureGrad(skins, vec3(aside / 1.6, along * laps, MACRO), vec2(across.x / 1.6, onward.x * laps), vec2(across.y / 1.6, onward.y * laps));
	vec4 bursts = textureLod(skins, vec3(aside / 5.0 + 0.4, along * spells, MACRO), 4.0);
	float torn = clamp(0.42 + 2.2 * (rags.g - 0.5) + 2.8 * (bursts.b - 0.5), 0.0, 1.0);
	// Two sizes that do not go together, or the edge would have even knobs.
	float wanders = 0.20 * (rags.a - 0.5) + 0.12 * (rags.g - 0.5) + 0.40 * (bursts.r - 0.5), closes = clamp(0.5 + 1.6 * (rags.r - 0.5) + 2.4 * (bursts.g - 0.5), 0.0, 1.0);
	// Metres from the car back to the newest of the kept places.
	float fresh = mod(wakeHead.x, WAKE_STEP);
	float kept[12] = { wakeA.x, wakeA.y, wakeA.z, wakeA.w, wakeB.x, wakeB.y, wakeB.z, wakeB.w, wakeC.x, wakeC.y, wakeC.z, wakeC.w };
	float eighths, turned = CarTurned(eighths), cosine = sqrt(max(1.0 - turned * turned, 0.0));
	vec2 now = vec2(wakeHead.y - REAR * turned, turned);
	// The rear axle came by when the car's middle was a little further on, and the front one before that.
	for (int axle = 0; axle < 2; axle++) {
		float side = axle == 0 ? -REAR : REAR, when = behind + side * cosine, since = behind + side * cosine;
		vec2 there;
		if (when < fresh) {
			there = mix(now, Kept(kept[0]), clamp(when / max(fresh, 1e-3), 0.0, 1.0));
		} else {
			float at = (when - fresh) / WAKE_STEP;
			int first = min(int(at), 10);
			there = mix(Kept(kept[first]), Kept(kept[first + 1]), clamp(at - float(first), 0.0, 1.0));
		}
		float middle = there.x + (axle == 0 ? 0.0 : 2.0 * REAR * there.y), slid = min(abs(there.y), 0.7);
		float from = abs(aside - middle) - 0.76 * sqrt(1.0 - slid * slid);
		Roll(track, from, since, slid, torn, wanders, closes, strong);
		if (axle == 0 && since > 0.0) {
			// Behind a driven tyre the water stays white with air for some metres, in rags that spread and thin out.
			float wide = 0.13 + 0.05 * since + 0.20 * slid;
			track.Foam = strong * smoothstep(0.1, 0.6, since) * smoothstep(7.0 + 5.0 * slid, 1.0, since) * exp(-from * from / (wide * wide))
				* smoothstep(0.48 + 0.03 * since, 0.66 + 0.03 * since, torn);
		}
	}
	return track;
}

// How much of a pixel `wide` across a line covers whose middle is `from` away and which is `line` wide.
float Line(float from, float line, float wide) {
	return clamp((line * 0.5 - abs(from)) / wide + 0.5, 0.0, 1.0) * min(line / wide, 1.0);
}

// The same for what lies between two ends.
float Between(float at, float low, float high, float wide) {
	return clamp((at - low) / wide + 0.5, 0.0, 1.0) * clamp((high - at) / wide + 0.5, 0.0, 1.0);
}

// The share of a pixel that a sawn patch covers, and in `joint` that of the line of tar round it.
float Sawn(vec2 at, vec4 patch_, vec2 wide, out float joint) {
	vec2 inside = patch_.zw - abs(at - patch_.xy);
	float rim = min(abs(inside.x) + max(-inside.y, 0.0) * 9.0, abs(inside.y) + max(-inside.x, 0.0) * 9.0), pixel = max(wide.x, wide.y);
	joint = clamp((0.026 - rim) / max(pixel, 0.012) + 0.5, 0.0, 1.0) * min(0.052 / wide.x, 1.0);
	return clamp(min(inside.x / wide.x, inside.y / wide.y) + 0.5, 0.0, 1.0);
}

// Metres from the middle at which the tar ends. `Ground.TarEdge` reckons the same.
float TarEdge(float along, float side) {
	float turn = along * 6.28318531 / ROAD_LENGTH, shift = side * 1.7;
	float wave = 0.42 * sin(311.0 * turn + shift) + 0.33 * sin(803.0 * turn + 2.3 * shift + 1.1 * sin(97.0 * turn))
		+ 0.25 * sin(1987.0 * turn + 5.1 * shift + 1.3 * sin(311.0 * turn));
	float bite = max(0.5 + 0.62 * wave, 0.0);
	return HALF_WIDTH + BROKEN * (0.12 - 0.80 * bite * bite);
}

// Posts and warning signs, in the order of the road: where each stands, and 2 for a sign. FIRST finds the first one of every 32 m.
const vec4 STAND[STANDINGS_COUNT] = vec4[STANDINGS_COUNT](STANDINGS_VALUE);
const int FIRST[FIRSTS_COUNT] = int[FIRSTS_COUNT](FIRSTS_VALUE);

// The share of the mirror picture that is a post's white, and the red of a post or sign, where the mirrored ray `way` leaves the road
// at `from`, `eye` metres off. A film breaks a picture up the further it is from what stands there, and `torn`, 0 to 1, says where.
vec2 Stands(vec3 from, vec3 way, vec2 ahead, float along, float eye, float torn) {
	vec2 to = normalize(way.xz + 1e-5), shows = vec2(0.0);
	float rises = way.y / max(length(way.xz), 1e-3);
	bool onward = dot(to, ahead) > 0.0;
	int cell = clamp(int(along / 32.0), 0, FIRSTS_COUNT - 2), next = onward ? FIRST[cell] : FIRST[cell + 1] - 1;
	for (int one = 0; one < 7; one++) {
		int place = (next + (onward ? one : -one) + STANDINGS_COUNT) % STANDINGS_COUNT;
		vec4 stand = STAND[place];
		vec2 away = stand.xz - from.xz;
		float run = dot(away, to);
		if (run > 70.0) break;
		// One that is run down has its bit set above the car's speed.
		if (run < 0.5 || ((int(wakeHead.z) >> (7 + place % FALLEN_BITS)) & 1) == 1) continue;
		float side = abs(to.x * away.y - to.y * away.x), high = from.y + rises * run - stand.y, soft = 0.012 + 0.0009 * eye + 0.0010 * run;
		float whole = smoothstep(0.28 * high - 0.18, 0.28 * high + 0.18, torn);
		if (stand.w < 1.5) {
			float post = whole * smoothstep(0.052 + soft, 0.052 - soft, side) * smoothstep(1.45, 0.55, high);
			float band = smoothstep(0.76, 0.86, high) * smoothstep(1.06, 0.96, high);
			shows = max(shows, post * vec2(1.0 - 0.6 * band, 0.65 * band));
		} else {
			shows.x = max(shows.x, 0.6 * whole * smoothstep(0.03 + soft, 0.03 - soft, side) * smoothstep(1.3, 0.9, high));
			shows.y = max(shows.y, whole * smoothstep(0.42 + 2.0 * soft, 0.42 - 2.0 * soft, side) * smoothstep(0.80, 1.10, high) * smoothstep(2.15, 1.65, high));
		}
	}
	return shows * smoothstep(110.0, 70.0, eye);
}

// How high the spruces stand before the sky in the direction `turn`, 0 to 1: pointed, and no two alike. `turn` is 1 for a sixth
// of the way round.
float Spruces(float turn) {
	vec2 place = vec2(turn * 15.0, turn * 10.0 + 0.4), one = mod(floor(place), vec2(90.0, 60.0));
	vec2 slim = 1.0 - abs(2.0 * fract(place) - 1.0);
	return max(slim.x * (0.25 + 0.75 * Hash(vec2(one.x, 3.0))), slim.y * (0.35 + 0.65 * Hash(vec2(one.y, 8.0))));
}

// All white paint of the road, as a share of the pixel.
// A slow noise along the road, from nothing to one, that closes round the loop.
float Swell(float along, float size, float key) {
	float many = floor(ROAD_LENGTH / size), at = along / ROAD_LENGTH * many, cell = floor(at);
	return mix(Hash(vec2(cell, key)), Hash(vec2(mod(cell + 1.0, many), key)), smoothstep(0.0, 1.0, at - cell));
}

float Markings(float along, float aside, vec2 wide) {
	float off = abs(aside);
	float paint = Line(off - 0.15, 0.13, wide.x);
	paint = max(paint, Line(off - 2.0 * LANE, 0.15, wide.x));
	// Dashes of 3 m every 9 m, a whole number of them round the loop.
	float period = ROAD_LENGTH / floor(ROAD_LENGTH / 9.0 + 0.5);
	float step_ = mod(along, period);
	float dash = Between(step_, 1.0, 4.0, wide.y);
	dash = mix(dash, 3.0 / 9.0, smoothstep(2.0, 6.0, wide.y));
	paint = max(paint, dash * Line(off - LANE, 0.12, wide.x));
	// The start: a solid bar, then three rows of squares across the whole road.
	float past = mod(along - START_ALONG + 0.5 * ROAD_LENGTH, ROAD_LENGTH) - 0.5 * ROAD_LENGTH;
	if (abs(past - 4.0) < 3.0) {
		float across = Between(off, -1.0, 2.0 * LANE - 0.2, wide.x);
		float bar = Between(past, 3.0, 3.3, wide.y);
		vec2 square = vec2(aside, past - 3.6) / 0.4;
		vec2 soft = wide / 0.4;
		vec2 wave = clamp((abs(fract(square * 0.5) - 0.5) - 0.25) * 2.0 / soft + 0.5, 0.0, 1.0);
		float board = mix(wave.x, 1.0 - wave.x, wave.y) * Between(past, 3.6, 4.8, wide.y);
		float clear = Between(past, 2.7, 5.1, wide.y) * across;
		paint = mix(paint, max(bar, board), clear);
	}
	return paint;
}

// Rings of rain on standing water, as a lean of its surface.
vec2 Rings(vec2 at, float time) {
	vec2 lean = vec2(0.0);
	for (int layer = 0; layer < 3; layer++) {
		vec2 place = at * (3.1 + 1.3 * float(layer)) + 7.3 * float(layer);
		vec2 cell = floor(place);
		float beat = time * 1.15 + Hash(cell + 3.7 * float(layer));
		vec2 drop = cell + 0.3 + 0.4 * Hash2(cell + floor(beat) * 17.0);
		float age = fract(beat);
		vec2 away = place - drop;
		float far = length(away);
		float ring = far - age * 0.62;
		float swell = sin(ring * 46.0) * exp(-ring * ring * 130.0) * (1.0 - age) * smoothstep(0.5, 0.3, far);
		lean += away / max(far, 1e-3) * swell;
	}
	return lean * 0.16;
}

// The engine's screen space mirror gives nothing from this roughness on.
const float MIRROR_ENDS = 0.6;
// The wood along the road, as its mirror picture needs it: metres from the middle to its front, and to its tops.
const float WOOD_ASIDE = 12.5;
const float WOOD_HIGH = 25.0;
const vec3 HAZE = vec3(HAZE_VALUE);
// The cloud over the gap as wet tar shows it. It is far brighter than all below it, and burns out in the picture.
const vec3 CLOUD = vec3(2.35, 2.46, 2.52);
// What wet stones give back of the sky above the road.
const vec3 OVERHEAD = vec3(0.012, 0.013, 0.0138);
// The sky as rough wet tar smears it over the whole road. The flatter one looks along the road, the more of it.
const vec3 SHEEN = vec3(1.75, 1.84, 1.89);
// From behind the car no water is brighter than this: at a flat look it burns out as the sky does, and at the eye's feet one
// sees into it.
const vec2 WATER_BRIGHTEST = vec2(1.05, 0.30);
// The red streaks of the tail lamps on the wet road, with the brakes off, and more for each eighth of the brake light.
const float STREAK_RESTS = 0.046;
const float STREAK_BRAKES = 0.002;
// And the most red that such a streak may have.
const float STREAK_MOST = 0.030;
// How much more of the car than of the day the wet road shows. The film is thin, and a true share of it would not be seen.
const float TAIL_SHINES = 4.5;
// And how much of it even tar shows that the tyres have just wiped or mud lies on, or the car would hang over the road at speed.
const float CAR_SHEET = 0.6;
// Nothing on the road is brighter than the sky in the picture, so what it gives back ends softly here.
const float BRIGHTEST = 1.15;
// Metres ahead at which every vertex knows how far the road has bent aside. `Ground.luau` measures there.
const float NODES[4] = float[4](NODES_VALUE);

// How steeply a mirrored ray must rise over the road's plane to clear the wood, and in `seen` how that wood looks. The ray
// is followed down the bends of the road till it runs into the trees, and `sway` turns it a little to the side first.
// `i.Attributes` 1 and 2 are how far to the right the road lies at NODES, ahead and back, and 3 how high the wood stands
// there on the left and right, 1 for a wall of firs. MeshUV is the same for the wood right here.
// The haze up to the road itself is laid over the whole picture later and is left out here.
float Tops(SurfaceInput i, vec3 way, vec2 right, vec2 ahead, float eye, float sway, out vec3 seen, out float tips) {
	vec2 to = normalize(vec2(dot(way.xz, right) + sway, dot(way.xz, ahead)) + 1e-5);
	bool back = to.y < 0.0;
	vec4 bends = back ? i.Attributes[2] : i.Attributes[1];
	vec2 beyond = back ? i.Attributes[3].zw : i.Attributes[3].xy;
	float onward = max(abs(to.y), 1e-3), aside = i.Attributes[0].y;
	float from = aside, reached = 0.0, grazed = 0.0, side = 0.0;
	for (int node = 0; node < 4; node++) {
		float next = aside + to.x / onward * NODES[node] - bends[node];
		if (abs(next) > WOOD_ASIDE) {
			side = sign(next);
			reached = mix(reached, NODES[node], clamp((WOOD_ASIDE - side * from) / max(side * (next - from), 1e-3), 0.0, 1.0));
			break;
		}
		// Crowns are cones: a ray that passes close by a wall must clear the lower part of them, so no edge is a ruled line.
		// Here as a height already, for the wall it passes may be another than the one it ends in.
		vec2 walls = mix(i.MeshUV, beyond, smoothstep(15.0, 70.0, NODES[node]));
		grazed = max(grazed, (1.0 - (WOOD_ASIDE - abs(next)) / 5.0) * onward / NODES[node] * (next < 0.0 ? walls.x : walls.y));
		from = next;
		reached = NODES[node];
	}
	// A ray that the last node still finds over the road ends between the two woods.
	float share = 0.5 + 0.5 * (side == 0.0 ? from / WOOD_ASIDE : side);
	float run = clamp(reached / onward, 4.0, 200.0);
	vec2 walls = mix(i.MeshUV, beyond, smoothstep(15.0, 70.0, run));
	// The tops stand still in the world, so the mirror picture slides as it should when the car goes by.
	float place = i.Attributes[0].x + to.y * run;
	float soft = clamp(log2(1024.0 * run / 1300.0), 0.0, 7.0);
	vec4 trees = textureLod(skins, vec3(place * floor(ROAD_LENGTH / 90.0 + 0.5) / ROAD_LENGTH, 0.37 * share, MACRO), soft);
	float hazed = 1.0 - exp((max(eye - HAZE_START_VALUE, 0.0) - max(eye + run - HAZE_START_VALUE, 0.0)) / HAZE_DISTANCE_VALUE);
	seen = mix(vec3(0.022, 0.028, 0.020) * (0.6 + 0.8 * trees.g), HAZE, 0.7 * hazed);
	// Single spruces, some 4 m apart and each of its own height, for water that is calm enough to show them.
	float stem = place / 4.1 + 37.0 * share, one = floor(stem), other = floor(stem * 0.63 + 0.4);
	vec2 slim = 1.0 - abs(2.0 * fract(vec2(stem, stem * 0.63 + 0.4)) - 1.0);
	tips = 0.45 + max(slim.x * (0.30 + 0.50 * Hash(vec2(one, 5.0))), slim.y * (0.25 + 0.70 * Hash(vec2(other, 9.0))));
	// Along the road they stand so close behind each other that each would be a hair, and only the wood is seen.
	tips = mix(tips, 1.0, smoothstep(16.0, 40.0, run));
	return WOOD_HIGH * (0.55 + 0.9 * trees.r) * max(mix(walls.x, walls.y, share) / run, grazed) + 0.01;
}

// One round spot in some of the squares `cell` metres wide, as the share of a pixel it covers. `sizes` is its least and
// largest radius in metres, `kind` which spots, and `number` is its own.
float Spot(vec2 at, float cell, vec2 sizes, float share, float kind, float pixel, out float number) {
	vec2 one = floor(at / cell);
	number = Hash(one + 13.1 * kind);
	if (number > share) return 0.0;
	number /= share;
	float size = mix(sizes.x, sizes.y, number * number);
	vec2 from = at - (one + 0.5 + (0.5 - sizes.y / cell) * (2.0 * Hash2(one + 3.7 * kind) - 1.0)) * cell;
	// Seen smaller than a pixel it only tints it.
	return clamp((size - length(from)) / pixel + 0.5, 0.0, 1.0) * min(2.0 * size / pixel, 1.0);
}

// How high the eye is over the road at its own place. `plane` is its height over the road's plane here. In a bend that plane
// leans, and carried on straight to the eye it is wrong by the lean for every metre the road has bent aside between.
float Over(SurfaceInput i, vec2 right, vec2 ahead, float plane) {
	float onward = dot(lighting.Eye.xz - i.WorldPosition.xz, ahead), far = abs(onward);
	vec4 bends = onward < 0.0 ? i.Attributes[2] : i.Attributes[1];
	float bent = far < NODES[0] ? bends.x * far * far / (NODES[0] * NODES[0]) : mix(bends.x, bends.y, min((far - NODES[0]) / (NODES[1] - NODES[0]), 1.0));
	return plane - bent * dot(i.Normal.xz, right);
}

// How steeply a ray rises over the road's plane.
float Steep(vec3 way, vec3 normal) {
	float up = abs(dot(way, normal));
	return up / sqrt(max(1.0 - up * up, 1e-4));
}

// How much of `value` lies between `low` and `high`, with edges `soft` wide to each side.
float Within(float value, float low, float high, float soft) {
	return smoothstep(low - soft, low + soft, value) - smoothstep(high - soft, high + soft, value);
}

// What the car puts before the day that the road mirrors in `way`: its light, and in `a` how much of the day it hides.
// `torn` moves the picture aside and up for each metre the ray goes, `strand` (0 to 1) is how the film lies along the road,
// `still` is 1 for a pool, which shows it sharp, and `loose` is 1 for a film that a fast car has just stirred. `streak` is that of the sky, about -0.5 to 0.5.
// wakeHead.w is 2 and the sine of the car's turn to the road's right, and 4 more for each eighth of its brake light.
// `lamps` is what the two tail lamps lay on wet tar beyond that picture: a red streak from each towards the eye.
// The dark right under the car and at its tyres is no mirror picture: `RallyBody.Contact` draws that.
vec4 Mirrored(vec3 way, vec2 right, vec2 ahead, float along, float aside, float slope, float streak, vec2 torn, float strand, float still, float loose, out vec3 lamps) {
	lamps = vec3(0.0);
	// From here to the car's middle, metres to the right and ahead.
	vec2 car = vec2(wakeHead.y - aside, mod(wakeHead.x - along + 0.5 * ROAD_LENGTH, ROAD_LENGTH) - 0.5 * ROAD_LENGTH);
	if (wakeHead.w <= 0.0 || dot(car, car) > 900.0) return vec4(0.0);
	float eighths, turned = CarTurned(eighths);
	vec2 nose = vec2(turned, sqrt(max(1.0 - turned * turned, 0.0))), wing = vec2(nose.y, -nose.x);
	vec2 to = vec2(dot(way.xz, right), dot(way.xz, ahead)) / max(length(way.xz), 1e-3), side = vec2(to.y, -to.x);

	// The car is a box of 1.72 by 3.86 m. `ends` is how far the ray goes to its tail (or nose), `flanks` how far to a flank.
	vec2 from = vec2(-dot(car, wing), -dot(car, nose)), run = vec2(dot(to, wing), dot(to, nose));
	run = mix(vec2(-1.0), vec2(1.0), step(0.0, run)) * max(abs(run), 0.02);
	float flanks = -from.x / run.x - 0.86 / abs(run.x), ends = -from.y / run.y - 1.93 / abs(run.y);
	float far = max(max(flanks, ends), 0.0);
	// How far the ray passes beside it. The film and the streaks of the sky fray that edge, and more the further out.
	float fray = 0.15 + 0.10 * far, past = abs(dot(car, side)) - 0.86 * abs(dot(wing, side)) - 1.93 * abs(dot(nose, side));
	past += 0.9 * streak * min(far, 1.0) + (0.9 * torn.x + 1.1 * fray * (strand - 0.5)) * (1.0 - 0.6 * still);
	float up = slope * far + torn.y * far;
	vec2 soft = vec2(0.05 + 0.04 * far, 0.03 + 0.05 * far) * (1.0 - 0.35 * still) + 0.05 * loose;
	// Waves in the film draw what is bright out towards the eye, far more than to the side.
	float drawnOut = 0.05 + 0.09 * far * (1.0 - 0.5 * still) + 0.08 * loose;
	// The cabin is narrower than the body.
	past += 0.28 * smoothstep(0.90, 1.12, up);
	// A rough film scatters the picture: the further from the bumper, the wider its sides run out, and less of it is left.
	float rough = 1.0 - still, spread = fray * (1.0 + 0.8 * rough);
	past += rough * (0.14 + 0.22 * min(far, 2.0)) * (0.8 * (strand - 0.5) + 2.0 * torn.y);
	// Any part of the box ahead will do, not only its middle: beside the front wheel of a sliding car the road still sees the flank.
	float half_ = 0.86 * abs(dot(wing, to)) + 1.93 * abs(dot(nose, to));
	float hides = smoothstep(-half_, 0.9 - half_, dot(car, to)) * smoothstep(spread, -spread, past) * (1.0 - smoothstep(1.36 - soft.y, 1.36 + 2.0 * soft.y, up));
	// Beside and under it the road sees its floor.
	vec2 out_ = max(abs(from) - vec2(0.80, 1.90), 0.0);
	float under = smoothstep(0.42, 0.0, length(out_) + 0.25 * (strand - 0.5));
	hides *= mix(1.0, (1.0 - 0.80 * smoothstep(0.7, 3.2, far)) * clamp(1.0 + min(far, 1.0) * 1.1 * (torn.x + torn.y), 0.45, 1.0), rough);
	float across = from.x + run.x * ends, off = abs(across);
	if (ends > -1.0 && ends < 3.0 && run.y > 0.0) {
		// Wet stones lean every way, but lamp and eye lie so flat that this draws the light out along the road and hardly aside.
		float back = max(ends, 0.0), beside = (off - 0.60 + 0.2 * (strand - 0.5) * min(back, 1.0)) / (0.16 + 0.12 * back), above = slope * back - 0.77;
		// Towards the car it hardly fades, so it comes out from under the bumper and is no patch of its own.
		above /= above < 0.0 ? 1.3 : 0.35 + 0.50 * back;
		lamps = vec3(1.0, 0.060, 0.034) * (LAMP_GLOW * (STREAK_RESTS + STREAK_BRAKES * eighths) * exp(-beside * beside - above * above) * smoothstep(-1.0, 0.15, ends) * smoothstep(2.6, 0.3, ends) * smoothstep(0.10, 0.95, strand + 1.1 * torn.y)
			// A lens throws its light straight back: beside a sliding car little of it is left.
			* mix(0.12, 1.0, smoothstep(0.80, 0.985, run.y)));
	}
	if (max(hides, under) <= 0.0) return vec4(0.0);

	// From behind: a dark skirt, the bumper, red paint with a pale panel and plate, and the glass.
	const vec3 RED = vec3(0.052, 0.018, 0.0150);
	vec3 low = vec3(0.012, 0.008, 0.0075);
	// The red comes in slowly from the bumper's lower edge up, so there is no patch with a beginning of its own.
	vec3 tail = mix(low, RED, smoothstep(0.05, 0.62 + soft.y, up));
	tail = mix(tail, vec3(0.046, 0.043, 0.042), smoothstep(0.46 + soft.x, 0.30 - soft.x, off) * exp(-pow((up - 0.72) / (0.10 + drawnOut), 2.0)) * (0.35 + 0.7 * strand));
	// The tyres stand in it as two black bars that reach the road.
	tail = mix(tail, vec3(0.003), Within(off, 0.64, 0.87, soft.x) * smoothstep(0.62 + 2.0 * soft.y, 0.30, up));
	// From the side: a dark sill between the wheels, rust red, then pale up to the windows.
	vec3 flank = mix(low, 0.8 * RED, smoothstep(0.32 - soft.y, 0.36 + soft.y, up));
	flank = mix(flank, vec3(0.075, 0.077, 0.078), smoothstep(0.60 - soft.y, 0.64 + soft.y, up));
	float wheel = abs(abs(from.y + run.y * flanks) - 1.27);
	flank = mix(flank, vec3(0.006), smoothstep(0.36 + soft.x, 0.28 - soft.x, wheel) * smoothstep(0.66 + soft.y, 0.58 - soft.y, up));
	vec3 seen = mix(tail, flank, smoothstep(-0.10, 0.10, flanks - ends));
	seen = mix(seen, vec3(0.020, 0.022, 0.023), smoothstep(0.95 - soft.y, 0.95 + soft.y, up));
	seen = mix(seen, low, under * step(far, 0.01));
	// Stirred, the sky's grey mixes into its colours and the grain of the tar breaks them.
	float dull = 0.020 + 0.55 * dot(seen, vec3(0.2126, 0.7152, 0.0722));
	seen = mix(seen, vec3(0.92, 1.0, 1.03) * dull, 0.12 * loose) * mix(1.0, clamp(1.0 + 1.2 * torn.y + 0.3 * (strand - 0.5), 0.45, 1.4), (1.0 - still));
	// Water shows it whole, but no brighter than the car itself, rippled across and fading towards the eye.
	float bright = max(seen.r, max(seen.g, seen.b));
	seen = mix(seen, vec3(bright) * vec3(0.55, 0.50, 0.49), 0.30 * still);
	seen *= mix(1.0, (0.62 - 0.40 * smoothstep(0.7, 2.2, far)) * clamp(1.0 + 1.8 * torn.y + 1.1 * (strand - 0.5), 0.3, 1.5), still);
	return vec4(seen, max(hides, under));
}

// What an even surface gives back of a light around it. The engine reckons its mirrors by the same formula.
vec3 GivesBack(vec3 colour, float rough, float facing) {
	vec4 r = rough * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
	float low = min(r.x * r.x, exp2(-9.28 * facing)) * r.x + r.y;
	return colour * (-1.04 * low + r.z) + 1.04 * low + r.w;
}

// How much of a film's light comes back from wet gravel and mud.
float Shines(Mat m) {
	return 0.5 * m.Open * (1.0 - smoothstep(0.3, 0.6, m.Rough));
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	if (!skinsBound() || !reliefsBound()) {
		o.Albedo = vec3(0.04);
		return;
	}
	float along = i.Attributes[0].x, aside = i.Attributes[0].y;
	float off = abs(aside), seat;
	Strength(seat);
	vec2 at = i.WorldPosition.xz, atX = dFdx(at), atY = dFdy(at);
	vec2 right = normalize(i.Attributes[0].zw), ahead = vec2(right.y, -right.x);
	// The road's own measure, turned out of the world's steps so that nothing breaks where the loop closes.
	vec2 stepX = vec2(dot(atX, right), dot(atX, ahead)), stepY = vec2(dot(atY, right), dot(atY, ahead));
	vec2 wide = max(sqrt(stepX * stepX + stepY * stepY), 1e-4);
	float pixel = max(wide.x, wide.y);
	float eye = distance(lighting.Eye.xyz, i.WorldPosition);

	vec4 broad = Macro(at, 61.0), middle = Macro(at + 31.0, 19.0), near = Macro(at + 7.0, 4.7);
	// The same patches drawn out along the road, for all that tyres and running water leave behind.
	float laps = floor(ROAD_LENGTH / 47.0 + 0.5) / ROAD_LENGTH;
	// Each lap of the pattern lies a little further aside than the last (20 widths in all), so none looks like the one before.
	vec4 drawn = textureGrad(skins, vec3(aside / 13.0 + along * 20.0 / ROAD_LENGTH, along * laps, MACRO), vec2(stepX.x / 13.0, stepX.y * laps), vec2(stepY.x / 13.0, stepY.y * laps));

	float wetFloor = 0.0;
	// Calm patches five times as long as wide, which look round to an eye as low as the driver's. Shorter ones are flecks there.
	vec2 uneven = vec2(0.0);
	Mat m;
	vec3 colour;
	vec2 lean;
	float rough, open, silted = 0.0, water = 0.0, film = 0.0, lines = 0.0, sheet = 0.0, gloss = 0.0, soaked = 0.0, rim = 0.0, paved = 1.0, covered = 0.0, edged = 0.0, foam = 0.0, breaks = 0.0, pale = 0.0, gravelled = 0.4, dulls = 0.0, small = 0.0;

	// 1 where one looks down on the road from behind the car, 0 for an eye as low as the driver's, 1.1 to 1.3 m over the
	// road, and far off for both. A road that rises and falls hides that height beyond some 20 m.
	float facing = clamp(dot(i.Normal, i.View), 0.0, 1.0);
	float close = (1.0 - seat) * smoothstep(26.0, 13.0, eye);
	float even = CALM * (1.0 - seat), stains = 1.0 - 0.67 * even;
	// The stretch round the car, where the chase camera sees the tar itself. Further off the mirror picture is all there is.
	float here = even * smoothstep(32.0, 18.0, eye), ruts = 0.0, crown = 0.0;
	// Further out the ruts still say where water lies and mirrors, till the upright picture of the wood takes over.
	float tied = even * smoothstep(38.0, 17.0, eye), worn_ = 0.0, ridge = 0.0, tilts = 0.0, flecked = 0.0, settles = 0.0, streams = 0.5;
	float high = smoothstep(1.46, 1.72, Over(i, right, ahead, eye * facing)) * smoothstep(48.0, 22.0, eye);

	// What stands in the direction in which the road mirrors here, before any stone leans.
	// Ripples a hand to a stride long turn the ray a little, which tears the edges of the bright streak.
	vec2 ripple = vec2(near.g - 0.5, near.b - 0.5) * 0.016 * (1.0 - 0.8 * seat);
	// The film's own waves lie along the road, in rags as wide as a tyre and some strides long. They break the edges of what it
	// mirrors. Round ones would be dashes across the road, for it is seen so flat.
	vec4 rags = vec4(0.5);
	if (seat < 0.5) {
		float strides = floor(ROAD_LENGTH / 19.0 + 0.5) / ROAD_LENGTH;
		rags = textureGrad(skins, vec3(aside / 2.6 + 0.2 * middle.b, along * strides, MACRO), vec2(stepX.x / 2.6, stepX.y * strides), vec2(stepY.x / 2.6, stepY.y * strides));
	}
	float shiver = 0.4 * (1.0 - 0.7 * even) * (rags.b - 0.5) * smoothstep(3.0, 14.0, eye) * smoothstep(60.0, 20.0, eye);
	// Where the tar dips to one side it mirrors another piece of the wood, so no edge in the mirror runs straight to the eye.
	// Read from a blurred picture: the dips are wide, or the mirror would break into flakes.
	vec4 basins = textureLod(skins, vec3(aside / 13.0 + along * 20.0 / ROAD_LENGTH, along * laps, MACRO), 5.0);
	float dips = (1.0 - seat) * (1.0 - 0.9 * even) * 0.27 * (basins.r + basins.a - 1.0);
	vec3 around = reflect(-i.View, normalize(i.Normal + vec3(ripple.x, 0.0, ripple.y))), wood;
	float tips;
	// Each stone leans its own way, so close by the outline of the near wood is no line: it is read on both sides, and the mean counts.
	float leaning = 0.09 * even * smoothstep(26.0, 11.0, eye), sways = 0.04 * (near.r - 0.5) + 0.22 * shiver + dips;
	float grainy = leaning * (Hash(floor(at * 110.0)) - 0.5);
	float tops = Tops(i, around, right, ahead, eye, sways - leaning + grainy, wood, tips);
	if (leaning > 0.0) {
		vec3 beside;
		float tipsBeside, topsBeside = Tops(i, around, right, ahead, eye, sways + leaning + grainy, beside, tipsBeside);
		tops = mix(tops, topsBeside, 0.5);
		tips = mix(tips, tipsBeside, 0.5);
		wood = mix(wood, beside, 0.5);
	}
	if (seat > 0.5) {
		// A bend hides the far gap behind the near wood from one pixel to the next, and seen so flat that would be a ruled upright line
		// through the whole sheen. Waves turn the ray some degrees to either side, so four directions count, and the edge wanders.
		float wanders = 0.10 * (middle.g - 0.5) + 0.07 * (near.r - 0.5);
		for (int one = 0; one < 4; one++) {
			vec3 beside;
			float tipsBeside, topsBeside = Tops(i, around, right, ahead, eye, sways + wanders + (float(one) - 1.5) * 0.045, beside, tipsBeside);
			float share = 1.0 / float(one + 1);
			// By their inverse, so that where the gap is open to one side the sheen stays bright.
			tops = 1.0 / mix(1.0 / tops, 1.0 / topsBeside, share);
			tips = mix(tips, tipsBeside, share);
			wood = mix(wood, beside, share);
		}
	}
	// Gaps between the trees, drawn out towards the eye: the same all the way down a column of the picture.
	float turn = atan(around.z, around.x + 1e-5) * 0.95493 + 0.06 * dips;
	float streak = textureLod(skins, vec3(turn, dot(lighting.Eye.xz, vec2(0.0021, 0.0013)), MACRO), 3.0).r - 0.5;
	float sky = smoothstep(0.72, 1.12, Steep(around, i.Normal) / tops + 0.9 * streak);

	// The asphalt ends in a crumbled edge, and gravel and mud are pushed onto it.
	float crumble = (near.r - 0.5) * 0.55 + (middle.g - 0.5) * 0.5;
	float edge = off + crumble, ends = off > 5.0 ? TarEdge(along, sign(aside)) : HALF_WIDTH;
	float drift = smoothstep(ends - 0.95, ends + 0.02, off + (middle.r - 0.5) * 1.6 + (near.b - 0.5) * 0.7);

	if (off < HALF_WIDTH + 0.8) {
		// Even in the road's own measure, a whole number of tiles round the loop.
		float tiles = floor(ROAD_LENGTH / 2.4 + 0.5) / ROAD_LENGTH;
		vec2 on = vec2(aside / 2.4, along * tiles);
		float lane = floor(off / LANE);
		float inLane = off - (lane + 0.5) * LANE;
		if (tied > 0.0) {
			// The tracks that tyres have worn into each lane. They wander by a hand's breadth, and are deep here and shallow there, or
			// they would look ruled. The crown between them keeps its rough stones.
			float deep = 0.50 + 0.50 * smoothstep(0.40, 0.60, 0.65 * broad.g + 0.35 * middle.a);
			// No two of them are worn alike.
			deep *= 0.55 + 0.60 * Hash(vec2(lane + (aside < 0.0 ? 5.0 : 1.0), inLane < 0.0 ? 3.0 : 8.0));
			float from = abs(inLane + 0.45 * (broad.a - 0.5) + smoothstep(34.0, 14.0, eye) * (0.26 * (middle.g - 0.5) + 0.10 * (near.b - 0.5)));
			worn_ = deep * exp(-pow((from - 0.77) / (0.25 + 0.12 * middle.r), 2.0)) * step(off, 2.0 * LANE);
			ridge = smoothstep(0.50, 0.15, from) * step(off, 2.0 * LANE);
			ruts = here * worn_;
			crown = here * ridge;
			// The two sides of a rut lean against each other, so an upright picture in the water is shifted where it crosses one.
			tilts = (from - 0.77) * worn_ * sign(inLane * aside);
		}
		// Single stones glitter like noise in a film. A coarser picture of them is read, coarsest where tyres have pressed them flat.
		float coarse = 1.0 + here * (0.7 + 1.0 * ruts);
		vec2 onX = stepX * coarse / 2.4, onY = stepY * coarse / 2.4;
		Mat a = Read(ASPHALT, on, onX, onY);
		const mat2 TURN = mat2(0.8, 0.6, -0.6, 0.8);
		vec2 world = at / 2.7;
		Mat b = Read(ASPHALT, TURN * world, TURN * atX * coarse / 2.7, TURN * atY * coarse / 2.7);
		// Turned back from the world to the road.
		b.Lean = b.Lean * TURN;
		b.Lean = vec2(dot(b.Lean, right), dot(b.Lean, ahead));
		m = Blend(a, b, smoothstep(0.42, 0.58, middle.b + (b.Height - a.Height) * 0.2));

		float track = exp(-pow((abs(inLane) - 0.77) / 0.3, 2.0)) * step(off, 2.0 * LANE);
		// Years of tyres press the stones flat and close.
		m.Lean *= 1.0 - 0.45 * track;
		m.Colour *= 1.0 - 0.16 * track + stains * (0.35 * (broad.g - 0.5) + 0.3 * (middle.a - 0.5));

		// Repairs: one place in some 21 m of each lane may have been cut out and laid anew, some of them right across.
		float side = aside < 0.0 ? 0.0 : 1.0;
		float seam = 0.0, fresh = 0.0, age = 0.5, patched = 0.0, spares = 0.0;
		for (int kind = 0; kind < 2; kind++) {
			float every = ROAD_LENGTH / floor(ROAD_LENGTH / (kind == 0 ? 21.0 : 163.0) + 0.5);
			float spot = floor(along / every);
			vec2 key = kind == 0 ? vec2(spot, lane + side * 7.0) : vec2(spot, 91.0);
			if (Hash(key) > (kind == 0 ? 0.34 : 0.7)) continue;
			vec2 size = kind == 0 ? vec2(mix(0.55, 1.42, Hash(key + 3.1)), mix(0.9, 5.5, pow(Hash(key + 5.3), 2.0))) : vec2(9.0, 0.45);
			vec2 middle_ = vec2(kind == 0 ? (Hash(key + 7.7) - 0.5) * (LANE - 2.0 * size.x) : 0.0,
				size.y + 0.5 + Hash(key + 9.1) * (every - 2.0 * size.y - 1.0));
			vec2 from = vec2(kind == 0 ? inLane : aside, mod(along, every)) - middle_;
			from.x += (near.g - 0.5) * 0.09;
			from.y += (near.b - 0.5) * 0.12;
			vec2 inside = size - abs(from);
			float within = min(inside.x / wide.x, inside.y / wide.y);
			fresh = max(fresh, clamp(within + 0.5, 0.0, 1.0));
			patched = max(patched, smoothstep(-0.5, 2.5, inside.y) * smoothstep(-0.15, 0.15, inside.x));
			if (inside.y > -0.5 && inside.x > -0.15) spares = Hash(key + 17.9);
			if (within > -0.5) age = Hash(key + 13.7);
			float rim = min(abs(inside.x) + max(-inside.y, 0.0) * 9.0, abs(inside.y) + max(-inside.x, 0.0) * 9.0);
			float tar = mix(0.03 + 0.04 * near.a, 0.015 + 0.022 * near.a, THIN_SEAMS);
			seam = max(seam, clamp((tar - rim) / max(pixel, 0.012) + 0.5, 0.0, 1.0) * min(tar / wide.x, 1.0));
		}
		if (fresh > 0.0) {
			Mat laid = Read(REPAIR, on * 1.3, onX * 1.3, onY * 1.3);
			laid.Colour *= mix(0.55 + 0.5 * middle.r, 0.62 + 0.75 * age, PALE);
			laid.Colour = mix(m.Colour, laid.Colour * (1.0 - 0.20 * here), mix(stains, 0.75, here));
			m = Blend(m, laid, fresh * 0.92);
		}

		// Years of light and wear bleach the stones, and dust and rubber bring them nearer to each other: soaked, the road is a
		// middle grey with a fine grain, never black.
		m.Colour = m.Colour * 3.0 + vec3(0.018, 0.018, 0.019);
		// Each lane was laid in lengths, and every length has bleached in its own way. Across that lie patches as wide as a lane.
		float lengths = floor(ROAD_LENGTH / 43.0 + 0.5) / ROAD_LENGTH;
		float laidAt = along * lengths + 0.37 * lane + 0.61 * side + (near.b - 0.5) * 0.02, joins = max(wide.y * lengths, 0.002);
		float piece = floor(laidAt), next = smoothstep(1.0 - joins, 1.0, fract(laidAt));
		vec2 strip = vec2(lane + 4.0 * side, 21.0);
		float tone = mix(Hash(vec2(piece, 0.0) + strip), Hash(vec2(piece + 1.0, 0.0) + strip), next);
		m.Colour *= mix(1.0, 1.42 + stains * (0.80 * (tone - 0.5) + 0.9 * (broad.r - 0.5) + 0.5 * (middle.r - 0.5)), PALE);
		// What tells old tar from new is its change over a foot to some strides, drawn out along the road, not its grain.
		m.Colour *= 1.0 + 0.40 * here * (0.38 * (near.r - 0.5) + 0.25 * (middle.r - 0.5) + 0.55 * (rags.r - 0.5) + 0.35 * (rags.a - 0.5)) + 0.16 * crown - 0.42 * ruts;

		// It lies there for years: water, paint, cracks and dirt go over it as over the road round it, and its edges crumble.
		if (abs(aside - PALE_PATCH.x) < 2.5 && abs(along - PALE_PATCH.y) < 5.0) {
			vec4 worn = textureGrad(skins, vec3(at / 0.9 + 0.2, MACRO), atX / 0.9, atY / 0.9);
			vec2 crumbled = vec2(aside, along) + 0.11 * (worn.rg - 0.5) + 0.06 * (near.gb - 0.5);
			float joint, joint2, cut = Sawn(crumbled, PALE_PATCH, wide, joint), later = Sawn(crumbled, DARK_PATCH, wide, joint2);
			Mat laid = Read(REPAIR, on * 1.7, onX * 1.7, onY * 1.7);
			laid.Colour = mix(vec3(0.62, 0.616, 0.592) * (0.70 + 0.35 * middle.a + 0.25 * near.g) * (1.0 - 0.16 * track), vec3(0.130, 0.131, 0.135), later) * (0.80 + 0.4 * laid.Height);
			m = Blend(m, laid, 0.88 * cut);
			// The tar in the cut has come out in places.
			seam = max(seam * (1.0 - cut), max(joint, 0.6 * joint2) * smoothstep(0.36, 0.56, worn.b));
			pale = cut * (1.0 - later);
		}

		float strewn = LITTERED * close * mix(1.0, 0.5, even);
		if (strewn > 0.0) {
			// Each engine drips on the middle of its lane: a dull band, and single drops in it.
			float number, dripped = exp(-pow((inLane + 0.18 * (middle.r - 0.5)) / 0.30, 2.0)) * smoothstep(0.38, 0.62, 0.5 * broad.g + 0.5 * middle.b);
			float drop = Spot(vec2(aside, along) + 0.05 * (near.rg - 0.5), 0.46, vec2(0.015, 0.11), 0.42, 1.0, max(pixel, 0.02), number) * smoothstep(0.75, 0.15, abs(inLane));
			m.Colour *= 1.0 - strewn * max(0.24 * dripped, 0.50 * drop * (0.4 + 0.6 * number));
			// Water runs off to the verge and leaves dark tongues behind it.
			float tongues = floor(ROAD_LENGTH / 3.3 + 0.5) / ROAD_LENGTH;
			vec4 runs = textureGrad(skins, vec3(aside / 11.0 + 0.07 * middle.g, along * tongues, MACRO), vec2(stepX.x / 11.0, stepX.y * tongues), vec2(stepY.x / 11.0, stepY.y * tongues));
			m.Colour *= 1.0 - strewn * 0.20 * smoothstep(0.52, 0.72, runs.b + 0.10 * (middle.g - 0.5)) * smoothstep(1.5, 5.5, off);
		}

		// The joints between the lanes as they were laid, closed with tar.
		float joint = aside - 0.42 + (near.r - 0.5) * 0.12;
		float joint2 = off - LANE - 0.33 + (near.b - 0.5) * 0.12;
		seam = max(seam, max(Line(joint, 0.045, wide.x), Line(joint2, 0.035, wide.x)) * smoothstep(0.42, 0.55, middle.g) * (1.0 - fresh));

		// Cracks: fine nets where the edge and the ruts give way, long ones anywhere, and old ones filled with tar.
		float breakTiles = floor(ROAD_LENGTH / 8.0 + 0.5) / ROAD_LENGTH;
		vec2 place = vec2(aside / 8.0 + 0.31 * floor(along * breakTiles), along * breakTiles);
		place.x = aside / 8.0;
		vec4 broken = textureGrad(skins, vec3(place, BREAKS), stepX / 8.0, stepY / 8.0);
		vec2 brokenLean = textureGrad(reliefs, vec3(place, BREAKS), stepX / 8.0, stepY / 8.0).xy * 2.0 - 1.0;
		float tired = smoothstep(0.55, 0.76, middle.r * 0.5 + near.a * 0.25 + broad.b * 0.25 + 0.10 * track + (0.22 + 0.10 * here) * smoothstep(5.7 - 0.9 * here, 7.0, off));
		// Stones have broken out of its lips, so a crack is wide here and shut there, and it is not equally deep all the way.
		float lips = here * (0.50 * (m.Height - 0.5) + 1.1 * (near.g - 0.5) + 0.7 * (rags.g - 0.5));
		float net = smoothstep(1.0 - tired * (0.45 + 0.05 * here), 1.05 - tired * (0.2 + 0.05 * here), broken.r + here * 0.05 + min(0.42 * lips, 0.04)) * step(0.01, tired);
		float run = smoothstep(0.2, 0.7, broken.g + 0.9 * lips * smoothstep(0.02, 0.2, broken.g)) * smoothstep(0.44, 0.52, broad.r);
		float crack = max(net * 0.85, run) * (1.0 - fresh);
		// Some are sealed for a stretch with a hand's breadth of tar, and end or go on beside it.
		float sealed = here * smoothstep(0.52, 0.56, 0.6 * middle.a + 0.4 * near.r) * (1.0 - fresh);
		float strip_ = sealed * smoothstep(0.04, 0.22, broken.g * smoothstep(0.44, 0.52, broad.r) + 0.15 * lips * smoothstep(0.0, 0.1, broken.g));
		crack *= (1.0 - strip_) * mix(1.0, 0.70 + 0.42 * smoothstep(0.40, 0.60, 0.6 * near.b + 0.4 * middle.g), here);
		// Grit has washed into some, and water stands in the others.
		float grits = here * smoothstep(0.46, 0.56, 0.6 * middle.b + 0.4 * near.a);
		seam = max(seam, smoothstep(mix(0.2, 0.55, THIN_SEAMS), mix(0.5, 0.85, THIN_SEAMS), broken.b) * smoothstep(0.55, 0.62, broad.b) * (1.0 - fresh));
		// Old tar has gone grey and has come off in places.
		seam *= mix(1.0, smoothstep(0.34, 0.56, 0.5 * near.g + 0.5 * middle.b), THIN_SEAMS);
		crack *= mix(1.0, mix(0.55, 1.0, here), even);
		seam = max(seam * mix(1.0, mix(0.5, 0.95, here), even), 0.8 * strip_);
		m.Colour *= 1.0 - mix(0.8, 0.5 + 0.2 * here, THIN_SEAMS) * crack * (1.0 - 0.28 * grits);
		m.Colour = mix(m.Colour, vec3(0.100, 0.093, 0.083), 0.30 * grits * crack);
		// The tar beside it is damp and crumbled, so the line has no clean edge.
		m.Colour *= 1.0 - 0.09 * here * smoothstep(0.0, 0.5, max(broken.r * tired, broken.g * smoothstep(0.44, 0.52, broad.r)));
		m.Height -= 0.5 * crack;
		m.Open *= 1.0 - 0.5 * crack;
		m.Lean += brokenLean * crack * 0.8;
		m.Colour = mix(m.Colour, mix(vec3(0.022, 0.022, 0.024), 0.42 * m.Colour, THIN_SEAMS), seam);
		m.Lean *= 1.0 - 0.8 * seam;
		m.Height = mix(m.Height, 0.62, seam);

		// Paint, worn off the tops of the stones by the tyres and split by every crack under it.
		float paint = Markings(along, aside, wide);
		float marked = paint;
		if (paint > 0.0) {
			// How worn a line is swells and ebbs over many strides without a step, for each line in its own way: two that lie side by side never
			// go at the same place. Three waves of whole numbers round the loop do that, and what lies across the line only frays it.
			float own = (off < 1.0 ? 1.3 : off < 5.0 ? 2.9 : 4.1) + (aside < 0.0 ? 0.0 : 4.7), dashes = off > 1.0 && off < 5.0 ? 1.0 : 0.0;
			float turn = 6.28318531 * along / ROAD_LENGTH, scraped = floor(ROAD_LENGTH / 5.0 + 0.5) / ROAD_LENGTH;
			float ebbs = 0.5 + 0.24 * sin(turn * floor(ROAD_LENGTH / 37.0) + 2.3 * own) + 0.16 * sin(turn * floor(ROAD_LENGTH / 19.0) + 5.1 * own) + 0.10 * sin(turn * floor(ROAD_LENGTH / 11.0) + 7.9 * own);
			// Nearly bare stretches: one in every 21 m or so of the double line, 5 to 10 m long and always in only one of the two. The edge line
			// lies where the tar crumbles and the mud stands: most of it is gone, and what is left are pieces of any length and strength.
			float middles = off < 1.0 ? 1.0 : 0.0, edges = off > 5.0 ? 1.0 : 0.0, spell = ROAD_LENGTH / floor(ROAD_LENGTH / 21.0), nth = floor(along / spell);
			float half_ = mix(2.5, 5.0, Hash(vec2(nth, 21.0))), into = half_ - abs(along - (nth + mix(0.30, 0.70, Hash(vec2(nth, 22.0)))) * spell);
			float scoured = middles * smoothstep(-1.2, 1.2, into), chosen = (Hash(vec2(nth, 23.0)) > 0.5) == (aside > 0.0) ? 1.0 : 0.0;
			if (edges > 0.5) ebbs = 0.55 * Swell(along, 8.0, own) + 0.30 * Swell(along, 3.0, own + 1.0) + 0.15 * Swell(along, 21.0, own + 2.0) + 0.35 * smoothstep(7.0, 6.7, ends) + 0.30 * (0.6 * middle.g + 0.4 * near.b - 0.5);
			vec4 flakes = textureGrad(skins, vec3(at / 0.27 + 0.2, MACRO), atX / 0.27, atY / 0.27);
			vec4 scrapes = textureGrad(skins, vec3(aside / 0.5, along * scraped, MACRO), vec2(stepX.x / 0.5, stepX.y * scraped), vec2(stepY.x / 0.5, stepY.y * scraped));
			// Flakes and scrapes far off are finer than a pixel and would only glitter.
			float fine = 1.0 - smoothstep(14.0, 34.0, eye);
			flakes = mix(vec4(0.5), flakes, fine);
			scrapes = mix(vec4(0.5), scrapes, fine);
			float bare = smoothstep(mix(0.30, 0.38, edges), mix(0.85, 0.70, edges), ebbs + 0.10 * (scrapes.g - 0.5));
			// A repair takes the paint of one of the two middle lines with it, and it was painted again only thinly.
			bare = max(bare, 0.75 * patched * (1.0 - scoured) * (off > 1.0 ? 0.7 : (spares > 0.5) == (aside > 0.0) ? 1.0 : 0.25));
			// It goes in flakes, first at its edges and its ends and off the tops of the stones. A dash is worn less, or it would be a stub. Where
			// flakes are too small to be seen, only the share that is left counts.
			float dashed = mod(along, ROAD_LENGTH / floor(ROAD_LENGTH / 9.0 + 0.5));
			float beside = max(smoothstep(mix(0.4, 0.25, dashes), 1.1, min(min(abs(off - 0.15), abs(off - LANE)), abs(off - 2.0 * LANE)) / 0.065), dashes * smoothstep(0.4, 0.0, min(abs(dashed - 1.0), abs(dashed - 4.0))));
			bare *= 1.0 - 0.6 * scoured * (1.0 - chosen);
			float loss = mix(mix(mix(0.38, mix(0.62, 0.46, dashes), bare), mix(0.47, 0.84, bare), edges), 0.80, scoured * chosen) + mix(0.08, 0.20, dashes) * beside - 0.07 * seat;
			float holds = 0.5 + 0.45 * (flakes.g - 0.5) + 0.40 * (scrapes.r - 0.5) + 0.30 * (near.r - 0.5) - 0.9 * (m.Height - 0.45) * smoothstep(0.03, 0.004, pixel), soft = mix(0.15, 0.22, smoothstep(0.006, 0.05, pixel));
			// The driver sees it flat, under the sheen, where thin paint is no marking any more, so it is worn less for them. Between the stones a dim rest of it stays everywhere.
			paint *= max(smoothstep(-soft, soft, holds - loss), mix(0.41, 0.28, scoured * chosen) * mix(1.0, mix(0.8, 0.22, bare), edges) * smoothstep(0.75, 0.30, m.Height + 0.6 * (scrapes.r - 0.5))) * (1.0 - 0.8 * crack) * (1.0 - seam * 0.6);
			// Rubber and grime lie on what is left, in streaks along the road.
			vec3 white = mix(vec3(0.60, 0.595, 0.57), vec3(0.80, 0.80, 0.775), near.b) * (0.78 + 0.3 * m.Open) * vec3(0.84, 0.84, 0.825);
			white *= 1.0 - 0.58 * (1.0 - 0.6 * seat) * smoothstep(0.36, 0.66, 0.5 * drawn.g + 0.3 * flakes.a + 0.2 * middle.r);
			m.Colour = mix(m.Colour, white, paint);
			m.Rough = mix(m.Rough, 0.34, paint);
			m.Lean *= 1.0 - 0.45 * paint;
			lines = paint;
		}

		// Grit and silt that wheels and rain drag out of the verge: on one side at a time, for a stretch.
		float spills = floor(ROAD_LENGTH / 230.0 + 0.5) / ROAD_LENGTH;
		float spill = smoothstep(0.62, 0.84, textureLod(skins, vec3(0.13 + 0.41 * side + along * 9.0 / ROAD_LENGTH, along * spills, MACRO), 4.5).r);
		float reach = off - HALF_WIDTH + spill * mix(4.9, 3.7, THIN_MUD) + (drawn.r - 0.5) * 2.2 + (middle.r - 0.5) * 5.0;
		float silt = 0.0, toward = smoothstep(6.2, 2.6, off);
		if (spill > 0.0 && reach > -3.0) {
			// Rain and tyres draw it out along the lanes: thick by the verge, a stain at its far end, and swept off the two
			// tracks. Drawn out alone it looks painted on with a brush, so clods and crumbs of all sizes break it up.
			float smears = floor(ROAD_LENGTH / 14.0 + 0.5) / ROAD_LENGTH;
			vec2 smear = vec2(aside / 3.4 + 0.21 * spill, along * smears);
			smear.x += (middle.a - 0.5) * 0.10;
			vec4 clump = textureGrad(skins, vec3(smear, MACRO), vec2(stepX.x / 3.4, stepX.y * smears), vec2(stepY.x / 3.4, stepY.y * smears));
			float crumbs = textureGrad(skins, vec3(at / 1.7 + 0.4, MACRO), atX / 1.7, atY / 1.7).g;
			float lies = 0.20 + reach * 0.42 + (clump.g - 0.5) * 1.3 + (drawn.a - 0.5) * 1.2 + (near.a - 0.5) * 1.9 + (crumbs - 0.5) * 1.5 + (m.Height - 0.5) * -0.6 - 1.15 * track;
			// At its edge it goes grain by grain: what is left of it lies between the stones.
			lies -= 1.4 * (m.Height - 0.45) * smoothstep(1.2, 0.2, lies) * smoothstep(0.05, 0.008, pixel);
			// It thins out over a foot or so, from mud to stained tar.
			silt = smoothstep(mix(-0.55, 0.15, THIN_MUD), mix(0.75, 0.95, THIN_MUD), lies) * smoothstep(0.0, 0.25, spill);
			// Brown water has run out of it and dried to next to nothing.
			float wash = THIN_MUD * 0.42 * smoothstep(-0.9, 0.3, lies) * smoothstep(0.0, 0.25, spill);
			float rim = THIN_MUD * smoothstep(-0.15, 0.2, lies) * smoothstep(0.75, 0.3, lies);
			Mat grit = ReadWide(GRAVEL, at, atX, atY, 1.35, near.b);
			// Three browns: soaked earth where it is deep, clay, and a paler wash where it ran out.
			vec3 earth = mix(vec3(0.225, 0.164, 0.112), vec3(0.142, 0.096, 0.062), smoothstep(0.40, 0.60, clump.b * 0.5 + middle.g * 0.5));
			earth = mix(earth, vec3(0.066, 0.046, 0.032), smoothstep(0.35, 1.6, lies + (near.r - 0.5) * 1.6)) * mix(vec3(1.0), vec3(1.02, 1.04, 1.06), THIN_MUD);
			grit.Colour = mix(grit.Colour, earth * (0.7 + 0.6 * grit.Height), 0.86);
			grit.Lean = vec2(dot(grit.Lean, right), dot(grit.Lean, ahead)) * 0.7;
			// Towards the middle of the road the rain keeps it soaked. Its clods have a side to the light, which comes down the road.
			earth *= mix(1.0, 0.62, toward) * (1.0 + 1.6 * clamp(dot(grit.Lean, vec2(0.0, 1.0)), -0.35, 0.35) * silt);
			// The stain keeps the tar's own grain, and only what lies thick has a face of its own.
			m.Colour = mix(m.Colour, earth * (0.65 + 0.7 * m.Height), max(0.75 * silt, wash) * mix(1.0, 0.5, even)) * (1.0 - 0.30 * rim * stains);
			m = Blend(m, grit, 0.92 * silt * silt * mix(1.0, 0.5, even));
			silted = mix(silt, silt * silt, THIN_MUD);
			// How much of the bright film it takes away. Seen so flat, the mud's own clods would stand in that film as islands cut out of
			// paper. So the film thins over a foot or more in long rags along the road, first between the stones and nowhere wholly.
			float thins = 0.10 + reach * 0.42 + (clump.g - 0.5) * 0.9 + (drawn.a - 0.5) * 1.5 + (rags.r - 0.5) * 1.6 + (rags.a - 0.5) * 0.8 - 1.0 * track;
			thins += 1.1 * (m.Height - 0.5) * smoothstep(0.06, 0.008, pixel);
			dulls = mix(silted, smoothstep(-0.9, 1.9, thins) * smoothstep(0.0, 0.5, spill) * smoothstep(-3.0, -1.6, reach) * (0.55 + 0.9 * (near.a - 0.2)), even);
			seam *= 1.0 - silt;
			lines *= 1.0 - silt;
		}

		// Water: it stands in the ruts, along the edge and in the road's own hollows. `level` is its height over the
		// middle of the stones, in the measure of their relief. `Puddle.luau` reckons the same.
		// Read from a blurred picture, so that a pool is one calm shape and not a hundred scraps.
		float basin = basins.b, country = textureLod(skins, vec3(at / 61.0, MACRO), 5.0).r;
		float hollow = country * 0.30 + basin * 0.52 + near.g * 0.10 + 0.30 * track + 0.07 * smoothstep(4.6, 6.9, off) - 0.08 * fresh * middle.a;
		// A lane stands up between its wheel tracks, and the two inner ones are drained best: tar and lines stay in sight there.
		hollow -= 0.075 * (1.0 - smoothstep(0.12, 0.42, abs(inLane))) + 0.015 * (1.0 - smoothstep(3.0, 4.0, off));
		float level = (hollow - POOLS_FROM_VALUE) * 11.0;
		// Few wide sheets on top of that. Their edge is torn by the road's own hollows, and stones and lines stand out of it.
		// The pattern is that of the pools, drawn out twice as long.
		float spans = floor(ROAD_LENGTH / 94.0 + 0.5) / ROAD_LENGTH;
		vec4 wideWater = textureLod(skins, vec3(aside / 17.0 + along * 10.0 / ROAD_LENGTH + 0.31, along * spans, MACRO), 5.0);
		float spread = 0.62 * wideWater.r + 0.20 * wideWater.b + 0.18 * country;
		level += SHEETS * SHEET_DEEP_VALUE * smoothstep(SHEET_FROM_VALUE, SHEET_FULL_VALUE, spread);
		// The large hollows alone, without the small noise that tears their shores.
		float stands = level - 1.1 * (near.g - 0.5);
		// Far off such an edge would be a row of flecks, and each sheet is one shape there.
		float ragged = 1.0 - 0.85 * smoothstep(9.0, 34.0, eye), low = SEAT_SHEEN * seat;
		// From behind the car the shore is torn along the road, for round bites of one size would stand in it like the teeth of a saw.
		vec2 bites = vec2(near.g, middle.r);
		if (seat < 0.5) {
			bites = vec2(rags.g, drawn.a);
			level += 1.1 * (bites.x - near.g);
		}
		float torn = spread + ragged * (1.0 - 0.7 * low) * (0.16 * (bites.x - 0.5) + 0.10 * (bites.y - 0.5)) + 0.02 * track - 0.05 * lines
			+ low * 0.26 * (basins.g - 0.5);
			uneven = basins.ga - 0.5;
		// A pool thins out over the stones, but not so softly that nothing of its edge is left once the shutter has smeared it.
		float shore = clamp(wide.x * 1.2 + wide.y * 0.35, 0.22, 0.8);
		// Seen flat, a pool is a thin bar across the road, and a hard edge makes a rag of it. There it melts into the film.
		shore = mix(shore, 2.6, seat);
		// The white lines are thick, and stand out of shallow water.
		// From behind the car it has one definite line, and stones break it only where they can be seen one by one.
		shore = mix(clamp(0.12 + wide.x * 0.6 + wide.y * 0.2, 0.14, 0.5), shore, seat);
		water = smoothstep(-shore, shore, level - (m.Height - 0.5) * mix(mix(0.5, 0.12, smoothstep(0.004, 0.02, pixel)), 0.7, seat) - 1.6 * lines);
		// Of all these hollows only the deepest stand full to the eye behind the car. The road's gloss swells slowly to them, without
		// a line, for there is a film all round.
		// Its shore is level: the highest stones stand out of it first, and only where they are too small to be seen it is soft.
		// A rut alone would draw it as a strip with a ruler, so low spots of a stride or two count for more than the rut they lie in.
		float fills = stands - STANDS_FROM - 2.0 * (track - 0.4) + 1.8 * (middle.g - 0.5) + 1.3 * (near.r - 0.5), stones = (m.Height - 0.5) * mix(1.5, 0.3, smoothstep(0.004, 0.03, pixel));
		float brim = clamp(0.10 + 0.6 * wide.x + 0.2 * wide.y, 0.12, 0.6);
		// Paint sinks into a pool over a foot or two. Its shore cut a line off like scissors.
		brim += 0.6 * marked;
		water = mix(water, smoothstep(-brim, brim, fills - stones - 0.6 * lines), even);
		if (water > 0.0 && even > 0.0) {
			// A pool is small where the road to either side of here is out of it, read from the broad hollows alone. A step of 0.9 m
			// from the middle of a rut ends on dry crowns, so the next rut is asked too. It has to be deeper, for narrow pools lie side by side.
			float sides = -9.0, calmly = fills - 1.3 * (near.r - 0.5);
			for (int hand = -3; hand < 4; hand += 2) {
				bool further = abs(hand) > 1;
				float step_ = (further ? 0.55 : 0.9) * float(hand), there = abs(aside + step_), inThere = mod(there, LANE) - 0.5 * LANE;
				float trackThere = exp(-pow((abs(inThere) - 0.77) / 0.3, 2.0));
				float basinThere = textureLod(skins, vec3((aside + step_) / 13.0 + along * 20.0 / ROAD_LENGTH, along * laps, MACRO), 5.0).b;
				sides = max(sides, calmly + 5.7 * (basinThere - basin) + 1.3 * (trackThere - track) - 9.0 * step(ends, there) - (further ? 1.6 : 0.0));
			}
			small = even * (1.0 - smoothstep(-0.9, -0.2, sides));
		}
		// Tar drinks from a pool: a rim a hand to a foot wide is soaked nearly black and still shines, wider here and gone there, and
		// runs out between the stones.
		float drinks = level + 0.7 * (near.b - 0.5) + 0.5 * (rags.a - 0.5) - 0.5 * (m.Height - 0.5) * smoothstep(0.03, 0.006, pixel);
		rim = (1.0 - seat) * (1.0 - 0.7 * smoothstep(22.0, 45.0, eye)) * mix(smoothstep(-0.95, 0.0, drinks), 0.75 * smoothstep(-1.9, 0.0, fills + 1.2 * (near.b - 0.5) + 0.8 * (rags.a - 0.5) - 0.7 * stones), even) * (1.0 - 0.8 * lines) * (1.0 - water);
		// Round it lies a wide band of tar that is soaked and shines a little.
		float damp = smoothstep(-2.4, 0.2, level) * (1.0 - 0.8 * lines);
		// Far off only the film is left: single pools would be a field of dashes there, and hide the lines. From behind the car
		// a pool stays whole till it is a few pixels high, for half a pool over half a film is a white cloud. From the seat those
		// that mirror the wood are kept faint, as dark shapes with an edge look like holes there.
		if (SCREEN_MIRROR_VALUE > 0.5) water *= seat > 0.5 ? (1.0 - smoothstep(6.0, 34.0, eye)) * mix(0.55, 1.0, sky) : 1.0 - smoothstep(38.0, 75.0, eye);
		// Between the pools the stones carry a film that drains off their tops.
		Track tyres = Wake(along, aside, stepX, stepY);
		float wake = tyres.Wiped;
		edged = tyres.Edge * (1.0 - wake);
		foam = tyres.Foam * smoothstep(-3.0, 0.5, level) * (0.25 + 0.75 * smoothstep(0.62, 0.34, m.Height));
		water *= 1.0 - 0.85 * wake;
		film = clamp(0.42 + 0.58 * track + mix(1.1, 0.3, smoothstep(10.0, 45.0, eye)) * (drawn.g - 0.5) + 0.12 * damp, 0.1, 1.0);
		film = mix(film, 0.66 + 0.14 * track + 0.20 * damp + 0.25 * (drawn.g - 0.5), even) * (1.0 - 0.75 * wake);
		// The film lies between the stones. Near the eye their dry tops stand out of it as grain.
		float grain = 1.0 - smoothstep(0.005, 0.06, pixel);
		// Tyres polish their two tracks, and the crown between them drains and dulls. Beside that every hand's breadth of the
		// road has worn in its own way for a hundred metres and more.
		float worn = floor(ROAD_LENGTH / 310.0 + 0.5) / ROAD_LENGTH;
		float grooves = textureGrad(skins, vec3(aside / 7.0 + 0.3, along * worn, MACRO), vec2(stepX.x / 7.0, stepX.y * worn), vec2(stepY.x / 7.0, stepY.y * worn)).r;
		// Water lies in the wheel tracks and the long worn grooves, and the camber lets it run off the crowns between them. That breaks
		// the glare from outside, most of all its edges, so they run along the road.
		breaks = smoothstep(0.24, 0.76, 0.5 + mix(0.34 * (track - 0.36), 0.80 * (worn_ - 0.30), tied) + mix(1.10, 0.40, tied) * (grooves - 0.5) + 0.12 * (rags.b - 0.5) + 0.05 * smoothstep(0.5, 6.0, off) - 0.10 * (m.Height - 0.5) * smoothstep(0.05, 0.01, pixel));
		// What the bright sheen far off shows of them: no two tracks are as wide, as deep or as far apart, and each dies out and comes
		// again along the way. With one strength all along they would be drawn lines. Seen so flat, a step aside of a hand's
		// breadth is a loop, so all of that goes slowly.
		float one_ = Hash(vec2(lane + (aside < 0.0 ? 5.0 : 1.0), inLane < 0.0 ? 13.0 : 18.0)), round_ = 6.28318531 * along / ROAD_LENGTH;
		float longer = sin(round_ * floor(ROAD_LENGTH / 131.0) + 6.3 * one_), shorter = sin(round_ * floor(ROAD_LENGTH / 57.0) + 40.0 * one_);
		float narrow = (abs(inLane + 0.34 * (one_ - 0.5) + 0.10 * longer) - 0.77) / (0.15 + 0.26 * fract(7.0 * one_) + 0.07 * shorter);
		float comes = smoothstep(-0.55, 0.85, longer * (0.6 + 0.5 * one_) + 0.55 * shorter);
		float short_ = floor(ROAD_LENGTH / 190.0 + 0.5) / ROAD_LENGTH;
		float runnels = textureGrad(skins, vec3(aside / 5.3 + 0.7, along * short_, MACRO), vec2(stepX.x / 5.3, stepX.y * short_), vec2(stepY.x / 5.3, stepY.y * short_)).b;
		streams = smoothstep(0.24, 0.76, 0.5 + 0.75 * comes * (exp(-narrow * narrow) * step(off, 2.0 * LANE) - 0.36) + 0.75 * (runnels - 0.5) + 0.05 * smoothstep(0.5, 6.0, off));
		film = clamp(film + 0.25 * (even - tied) * (grooves - drawn.g) + tied * (0.22 * worn_ - 0.16 * ridge - 0.12 * (drawn.g - 0.5)), 0.05, 1.0);
		gloss = clamp(0.13 + 0.16 * track + (1.0 - 0.6 * tied) * (0.6 * (grooves - 0.5) + 0.4 * (drawn.g - 0.5)) + 0.1 * damp, 0.02, 0.45);
		// Seen flat, as from the driver's seat, the tracks close up to a zebra. And in a bend all that
		// is drawn out along the road curls. There only patches without a direction are left, wide and soft. Between them the tar
		// hardly shines: a sheen over all of it outshines the stones, and the road looks like milk.
		soaked = smoothstep(0.455, 0.50, 0.40 * middle.r + 0.30 * broad.a + 0.30 * near.g + 0.04 * track);
		// The driver sees it so flat that a patch must be ten times as long as it is wide to look round, and the shutter tears
		// any clear edge. So there it is drawn out along the road and swells and ebbs without one.
		soaked = mix(soaked, smoothstep(0.34, 0.66, 0.55 * basins.r + 0.25 * basins.g + 0.20 * broad.a), seat);
			// The sheets take the place of all those patches. Far off they run together to one film.
			float pond = smoothstep(SHEET_FROM_VALUE - mix(0.03, 0.07, max(seat, 1.0 - ragged)), SHEET_FULL_VALUE + 0.05 * low, torn - 0.035 * close);
			soaked = mix(soaked, mix(pond, 0.45 + 0.45 * pond, smoothstep(28.0, 85.0, eye)), SHEETS);
		soaked = mix(soaked, 0.55, even);
		gloss = mix(mix(0.015, 0.045, soaked), mix(gloss, 0.05 + 0.4 * gloss + 0.12 * soaked, SHEETS), high);
		gloss *= (1.0 + 0.8 * ruts - 0.4 * crown) * (1.0 - 0.15 * lines) * (1.0 - 0.6 * crack) * (1.0 - 0.7 * dulls) * (1.0 - 0.5 * fresh) * (1.0 - 0.5 * wake);
		sheet = film * (1.0 + 0.7 * ruts - 0.4 * crown) * mix(1.0, 1.35 * smoothstep(0.8, 0.3, m.Height), 0.65 * grain * (1.0 - 0.75 * dulls) * (1.0 - 0.8 * ruts)) * (1.0 - 0.1 * lines) * (1.0 - mix(0.6, -0.5, here * (1.0 - grits)) * crack) * (1.0 - 0.35 * dulls);

		// At speed the shutter smears half a metre of road into one, and all that is shorter is gone. What still tells tar from
		// water then lies along the road: worn lanes that are darker, and hairs a finger wide that streak like grain.
		float lanes = 0.45 * track + 1.9 * (grooves - 0.5) + 1.1 * (drawn.g - 0.5) + 0.5 * (near.r - 0.5);
		m.Colour *= mix(1.0, mix(mix(0.80, 0.93, PALE), 1.04, smoothstep(-0.10, 0.28, lanes)), (1.0 - paint) * (1.0 - silted) * stains);
		float combs = floor(ROAD_LENGTH / 7.0 + 0.5) / ROAD_LENGTH;
		float hairs = textureGrad(skins, vec3(aside / 0.55, along * combs, MACRO), vec2(stepX.x / 0.55, stepX.y * combs), vec2(stepY.x / 0.55, stepY.y * combs)).g;
		// A shutter draws each stone out into a fine line. The smaller sizes of the picture have lost those stones, so near a fast car
		// the lines are drawn, or the smeared tar would be left with its clouds only.
		m.Colour *= 1.0 + (mix(0.35, 0.16, PALE) + STREAKS * Fast() * close * (1.0 - 0.5 * here)) * (hairs - 0.5) * (1.0 - paint) * (1.0 - 0.8 * silted) * (1.0 - 0.6 * water);
		// Where a tyre has just pressed the water out, the tar is dull and dark for a moment.
		m.Colour *= 1.0 - 0.5 * wake;
		m.Colour *= 1.0 - (0.30 * SHEETS * soaked + 0.26 * even) * (1.0 - paint);
		// Stone that drinks water is darker. Paint does not drink, so it stays bright under the film.
		m.Colour *= mix(mix(0.80, 0.58, max(film * 0.7, water)), mix(0.94, 0.78, water), paint);
		// A shore drinks and is the darkest of all, and the floor of a pool lies under brown water.
		m.Colour *= 1.0 - CLEAR_POOLS * close * (1.0 - paint) * (1.0 - 0.7 * silted) * mix(0.20 + 0.12 * damp, 0.40, water);
		m.Colour *= 1.0 - mix(0.50, 0.30, even) * rim * (1.0 - paint);
		// Single stones are gone where one looks along the road: a pixel there is a finger wide and a hand's length and more deep, and the
		// bonnet hides all that is nearer to the driver than ten metres. What is still seen of them are flecks as slim as that. They
		// end before a pixel is wider than one, or they would flicker.
		float stony = smoothstep(28.0, 13.0, eye);
		if (stony > 0.0) {
			float flecks = floor(ROAD_LENGTH / mix(12.0, 48.0, seat) + 0.5) / ROAD_LENGTH;
			vec2 lean = textureGrad(reliefs, vec3(aside / 5.0, along * flecks, ASPHALT), vec2(stepX.x / 5.0, stepX.y * flecks), vec2(stepY.x / 5.0, stepY.y * flecks)).xy * 2.0 - 1.0;
			flecked = stony * (lean.x + lean.y);
			// Close to the camera behind the car the stones themselves are seen, till the shutter draws them out.
			m.Colour *= 1.0 + even * mix(smoothstep(10.0, 18.0, eye), 1.0, Fast()) * (1.0 - paint) * (1.0 - water) * clamp(0.8 * flecked, -0.35, 0.5);
		}
		if (strewn > 0.0) {
			// Tyres blow needles off their tracks, and rain leaves them in thin drifts between.
			float lies = smoothstep(0.50, 0.68, 0.45 * near.b + 0.35 * drawn.a + 0.20 * middle.g + 0.10 * smoothstep(5.0, 7.0, off)) * (1.0 - track) * (1.0 - wake);
			float comb = textureGrad(skins, vec3(at / 0.9, MACRO), atX / 0.9, atY / 0.9).b;
			float share = strewn * lies * smoothstep(0.42, 0.62, comb) * 0.62 * (1.0 - 0.7 * water);
			m.Colour = mix(m.Colour, vec3(0.060, 0.038, 0.021), share);
			// Birch leaves, a few at a time and more of them by the verge.
			float number, leaves = 0.10 + 0.55 * smoothstep(0.46, 0.66, 0.5 * middle.b + 0.5 * broad.b) + 0.35 * smoothstep(4.6, 7.0, off);
			float leaf = strewn * Spot(at, 0.34, vec2(0.018, 0.032), 0.30 * leaves, 2.0, max(pixel, 0.008), number) * (1.0 - 0.7 * track) * (1.0 - wake);
			m.Colour = mix(m.Colour, mix(vec3(0.090, 0.050, 0.022), vec3(0.26, 0.18, 0.05), step(0.6, fract(number * 7.3))), 0.85 * leaf);
			covered = max(leaf, share);
			sheet *= 1.0 - 0.7 * covered;
			gloss *= 1.0 - 0.6 * covered;
		}
		// Air in the water makes it white.
		m.Colour = mix(m.Colour, vec3(0.40, 0.415, 0.42), 0.75 * foam);
		// The film's light is drawn below, so the engine's mirror is not asked for it.
		m.Rough = SCREEN_MIRROR_VALUE > 0.5 ? MIRROR_ENDS : mix(max(m.Rough * 0.9, 0.46), 0.24, seam);
		m.Lean *= mix(1.0, 0.45, film);
		// What the smaller sizes lose of the relief comes back as a duller shine.
		float lost = smoothstep(0.002, 0.02, pixel);
		m.Rough = sqrt(m.Rough * m.Rough + 0.045 * lost * (1.0 - 0.65 * film));
	}

	if (off > HALF_WIDTH - 1.7) {
		Mat gravel = ReadWide(GRAVEL, at, atX, atY, 1.35, near.b);
		float muddy = smoothstep(0.44, 0.60, middle.r * 0.55 + near.b * 0.45 + 0.05);
		// Beside the tar the rain washes the mud out and leaves pale stones.
		float washed = BROKEN * smoothstep(1.0, 0.2, off - ends + 0.6 * (near.a - 0.5));
		gravel = Over(gravel, ReadWide(MUD, at, atX, atY, 2.3, near.g), muddy * (1.0 - 0.7 * washed));
		gravel.Colour *= 1.0 + 0.8 * washed;
		float sodden = smoothstep(0.59, 0.81, middle.b * 0.6 + near.r * 0.4 + 0.05 * exp(-pow((off - RIM - 1.8) / 0.7, 2.0)));
		float shoal = clamp(pixel * 4.0, 0.12, 0.4);
		float pool = smoothstep(-shoal, shoal, sodden * 0.75 - gravel.Height) * (1.0 - 0.8 * smoothstep(24.0, 70.0, eye));
		gravel.Colour *= mix(0.8, 0.55, pool);
		gravel.Rough = mix(gravel.Rough * 0.8, 0.05, pool);
		gravel.Lean *= 1.0 - pool;

		if (off > HALF_WIDTH + 0.2) {
			Mat ground = Floor(at, atX, atY, off, wetFloor);
			float green = smoothstep(HALF_WIDTH + 0.55, RIM + 0.25, off + (middle.a - 0.5) * 1.5 + (near.r - 0.5) * 1.1);
			// The ditch is mud and what fell into it.
			float ditch = exp(-pow((off - RIM - 1.8) / 0.75, 2.0));
			gravel = Over(gravel, ground, green * (1.0 - 0.8 * ditch * smoothstep(0.50, 0.68, middle.g * 0.7 + near.g * 0.3)));
			pool *= 1.0 - green * (1.0 - ditch);
		}
		gravel.Lean = vec2(dot(gravel.Lean, right), dot(gravel.Lean, ahead));
		if (off < HALF_WIDTH + 0.8) {
			gravelled = gravel.Height;
			// The asphalt breaks off sharply; loose stones lie on it by ones and twos.
			float broke = clamp((edge - ends) / max(pixel, 0.03) + 0.5, 0.0, 1.0);
			float strewn = smoothstep(0.62, 0.74, gravel.Height * 0.62 + drift * 0.42) * drift;
			float share = max(broke, strewn);
			m = Blend(m, gravel, share);
			sheet = mix(sheet, Shines(gravel), share);
			gloss *= 1.0 - share;
			paved = 1.0 - share;
			water = mix(water * (1.0 - strewn * 0.6), pool, broke);
		} else {
			m = gravel;
			gravelled = gravel.Height;
			water = pool;
			sheet = Shines(gravel);
			gloss = 0.0;
			paved = 0.0;
		}
	}

	if (aside > 1.4 && aside < 9.6 && along > FAN.x - 3.0 && along < FAN.y + 3.0) {
		// From -1 at its near end to 1 at its far one. Water ran down the road, so it reaches in furthest past its middle.
		float way = (2.0 * along - FAN.x - FAN.y) / (FAN.y - FAN.x), full = 1.0 - way * way;
		way -= 0.25 * full;
		// Long streaks as water and tyres draw them, and grains, into which it thins out at every edge.
		float strides = floor(ROAD_LENGTH / 7.0 + 0.5) / ROAD_LENGTH;
		vec4 runs = textureGrad(skins, vec3(aside / 1.5 + 0.3 * middle.g, along * strides, MACRO), vec2(stepX.x / 1.5, stepX.y * strides), vec2(stepY.x / 1.5, stepY.y * strides));
		vec4 crumbs = textureGrad(skins, vec3(at / 0.7 + 0.4, MACRO), atX / 0.7, atY / 0.7);
		float streaks = 0.65 * runs.g + 0.35 * runs.a - 0.5, grains = crumbs.g - 0.5 + 0.6 * (m.Height - 0.5) * smoothstep(0.04, 0.008, pixel);
		float front = mix(HALF_WIDTH + 0.5, FAN.z, pow(max(1.0 - way * way, 0.0), 0.7));
		float lies = min(0.22 + (aside - front) * 0.42, 1.10) - 1.3 * smoothstep(0.45, 0.0, full) + 1.5 * streaks + 0.7 * (near.a - 0.5) + 0.5 * (drawn.a - 0.5);
		// The road goes on under it. Its white line and the end of the tar come through again and again, where rain has run along
		// them, and on the gravel beyond only what lies between the stones is left. Without that sand and verge are one brown smear.
		float bared = smoothstep(0.38, 0.50, 0.5 * drawn.b + 0.3 * middle.g + 0.2 * runs.b + 0.04);
		lies -= bared * (2.0 * exp(-pow((aside - 2.0 * LANE) / 0.24, 2.0)) + 1.4 * exp(-pow((aside - ends) / 0.16, 2.0)));
		float beyond = smoothstep(ends - 0.05, ends + 0.25, aside);
		lies -= beyond * (0.35 + 0.9 * (gravelled - 0.4));
		// Two tyres have dragged through it down to the wet tar and left it heaped beside them, and one car has slid across. All of
		// that is smeared along the way they went, and here and there the sand has closed in again.
		float from = abs(abs(aside - 4.45 + 0.55 * way - 0.6 * way * way + 0.30 * (near.g - 0.5) + 0.25 * (middle.r - 0.5)) - 0.76);
		float slid = abs(aside - 3.3 - 0.36 * (along - 93.0)) + 0.9 * streaks;
		float cut = max(smoothstep(0.42, 0.02, from + 0.9 * (runs.b - 0.5)), 0.85 * smoothstep(0.75, 0.05, slid) * smoothstep(91.5, 94.5, along) * smoothstep(102.0, 98.0, along));
		cut *= (1.0 - smoothstep(HALF_WIDTH - 0.6, HALF_WIDTH + 0.3, aside)) * smoothstep(0.18, 0.42, 0.5 * middle.a + 0.5 * runs.r + 0.08);
		float there = smoothstep(-0.4, 0.4, lies);
		// What the tyres pushed aside lies in a low bank on both sides of each track, and catches the light on its far side.
		float bank = exp(-pow((from - 0.40) / 0.13, 2.0)) * smoothstep(0.20, 0.45, 0.5 * middle.a + 0.5 * runs.r + 0.08);
		lies += 0.45 * bank - 2.0 * cut;
		float ends_ = smoothstep(9.0, 7.4, aside + 1.2 * (near.r - 0.5)), wash = smoothstep(-0.75, 0.35, lies + 0.5 * grains) * ends_, sand = smoothstep(-0.25, 1.0, lies + 1.5 * grains) * ends_;
		// Brown water runs over its lower end and stands in its low places, a film through which it is still seen.
		float runs_ = clamp(smoothstep(0.1, -0.9, way) + 0.8 * smoothstep(0.50, 0.62, 0.5 * middle.b + 0.3 * near.g + 0.2 * runs.r), 0.0, 1.0) * smoothstep(1.0, 0.2, lies);
		// What the tyres dragged clean is soaked and full of grit, darker and duller than the road round it.
		m.Colour *= 1.0 - 0.45 * cut * there;
		gloss *= 1.0 - 0.6 * cut * there;
		// Thin it is a brown stain between the stones, thick it is pale, and dark again where water still stands in it.
		m.Colour = mix(m.Colour, vec3(0.105, 0.086, 0.063) * (0.6 + 0.8 * m.Height), 0.55 * wash * mix(1.0, 0.45, seat));
		float soaks = smoothstep(0.46, 0.66, 0.5 * middle.b + 0.3 * near.g + 0.2 * runs.r);
		vec3 dry = mix(vec3(0.160, 0.131, 0.104), vec3(0.300, 0.252, 0.203), smoothstep(0.2, 1.2, lies + 0.5 * grains));
		m.Colour = mix(m.Colour, dry * (1.0 - 0.42 * soaks) * (0.70 + 0.60 * crumbs.b) * mix(1.0, 1.35, seat), 0.92 * sand);
		// It lies in low dunes that wheels and rain drew out along the road. The wood stands close on the outer side, so the light comes from
		// the road's: their inner sides are pale, the outer ones dark, and a dark line lies under its lip.
		vec4 further = textureGrad(skins, vec3((aside + 0.09) / 1.5 + 0.3 * middle.g, along * strides, MACRO), vec2(stepX.x / 1.5, stepX.y * strides), vec2(stepY.x / 1.5, stepY.y * strides));
		float dune = clamp(1.3 * (further.g - runs.g) + 0.8 * (further.a - runs.a), -0.20, 0.20);
		m.Colour *= 1.0 + sand * (dune + 0.30 * bank) + 0.5 * wash * (crumbs.a - 0.5);
		m.Colour *= 1.0 - 0.24 * exp(-pow((lies + 1.5 * grains - 0.10) / 0.16, 2.0)) * ends_ * (1.0 - seat);
		// The middle of the road is where the water runs, so there it is soaked and dark.
		m.Colour *= 1.0 - 0.42 * sand * smoothstep(6.0, 3.0, aside + 0.8 * (middle.g - 0.5));
		m.Lean *= 1.0 - 0.5 * sand;
		// It drinks what rain falls on it and hardly shines.
		water *= 1.0 - max(sand, 0.6 * wash);
		float drains = sand * (1.0 - 0.65 * runs_);
		sheet *= 1.0 - 0.8 * drains;
		gloss *= 1.0 - 0.9 * drains;
		lines *= 1.0 - sand;
		foam *= 1.0 - sand;
		rim *= 1.0 - sand;
		silted = max(silted, wash);
		dulls = max(dulls, wash);
		paved *= 1.0 - max(0.85 * drains, 0.45 * cut * there);
	}
	float outside = max(FAN.x - along, along - FAN.y);
	if (outside > -7.0 && outside < 24.0 && aside > 0.0 && off < HALF_WIDTH + 0.5) {
		// Past both ends of the sand its finest mud still lies in the film for some lengths of a car, thinner and thinner and in streaks along
		// the road. The bright sheen comes up out of it slowly, and does not begin at a line.
		settles = smoothstep(-7.0, -1.0, outside) * smoothstep(24.0, 0.0, outside + 9.0 * (drawn.a - 0.5) + 6.0 * (rags.r - 0.5)) * smoothstep(FAN.z - 2.5, FAN.z + 2.0, aside + 1.5 * (middle.r - 0.5));
		m.Colour = mix(m.Colour, vec3(0.105, 0.086, 0.063) * (0.6 + 0.8 * m.Height), 0.40 * settles * (1.0 - lines));
	}

	// Standing water is even and clear. It leans with the road, for the wood does so too: a level pool on a slope would mirror
	// other trees than the film round it. Its surface shivers where rain falls into it.
	vec3 level = i.Normal;
	if (water > 0.0 && eye < 26.0) {
		vec2 rings = Rings(at, i.Time) * smoothstep(26.0, 9.0, eye) * smoothstep(0.03, 0.006, pixel);
		level = normalize(i.Normal - vec3(rings.x, 0.0, rings.y));
	}
	vec3 normal = normalize(i.Normal + vec3(right.x, 0.0, right.y) * m.Lean.x + vec3(ahead.x, 0.0, ahead.y) * m.Lean.y);
	// For traced light. Water alone gives back a fiftieth of the sky from above. The film's road shines more than that, so a puddle is
	// partly metal and gives back an eighth. The tar is still seen through it: what the metal takes of its light, a
	// lighter colour returns. The white lines stay what they are under it.
	float mirror = water * (1.0 - 0.9 * lines);
	o.Metalness = 0.7 * mirror;
	o.Albedo = mix(m.Colour * mix(1.0, 0.75, water), vec3(0.050, 0.052, 0.053), 0.75 * mirror) / (1.0 - o.Metalness);
	o.Normal = normalize(mix(normal, mix(i.Normal, level, 0.8), water));
	o.Roughness = mix(m.Rough, 0.045, water);
	o.Occlusion = mix(m.Open, 1.0, water);
	o.Specular = 0.65;

	if (SCREEN_MIRROR_VALUE > 0.5) {
		// The engine's mirror of the screen gives the pale sky for all that the screen does not hold, also where the wood
		// stands. So the road draws its own: one sheet from thin film to pool, bright below the gap in the wood, dark below
		// the trees. A film's waves blur the day from top to bottom, a pool shows it nearly sharp.
		vec3 way = normalize(mix(around, reflect(-i.View, o.Normal), 0.8 * water));
		float steep = Steep(way, i.Normal);
		// How high the ray goes, in heights of the wood there. A film smears its picture up and down: seen from the car the gap
		// is one long streak.
		// So is that of a pool further off, but at the driver's feet a pool shows the tops one by one.
		float still = water * smoothstep(9.0, 4.0, eye);
		// Calm water shows each spruce before the sky, a film only where the wood ends.
		// Its small waves shake a trunk to and fro all the way down, and the tops are ragged with twigs.
		// A small pool shows no trees one by one, or it would be full of wavy scraps: one soft tone of the sky, and the wood as one dark side.
		float whole = water * (1.0 - small), clear_ = whole * (1.0 - seat) * (1.0 - 0.6 * even), shaken = turn + clear_ * (1.0 - 0.85 * even) * (0.010 * (near.a - 0.5) + 0.016 * (rags.g - 0.5));
		// Trees stand in clumps with gaps between them, so their bands are of all widths, and here and there is none.
		vec2 clumps = vec2(0.5);
		if (seat < 0.5) {
			clumps = textureLod(skins, vec3(turn * 0.8, 0.83, MACRO), 3.0).rb;
			shaken += 0.10 * tied * tilts * (1.0 - water);
			shaken += CALM * (0.34 * (clumps.x - 0.5) + 0.010 * (1.0 - water) * (middle.a - 0.5));
		}
		float grown = mix(1.0, smoothstep(0.46, 0.70, clumps.y), CALM * (1.0 - seat));
		float calm = max(water, soaked), firs = mix(0.42, Spruces(shaken), grown * (1.0 - small * water));
		float twigs = clear_ > 0.0 ? textureLod(skins, vec3(shaken * 5.0, 0.15, MACRO), 1.0).g - 0.5 : 0.0;
		// Seen so flat, a sheet is long in the picture, and a tree that keeps its column all the way down is a bar. So the shapes are
		// wider there, wander, and end where the road's own patches do.
		float low = SEAT_SHEEN * seat;
		if (low > 0.0) {
			float crowns = Spruces(0.45 * turn + 0.20 * uneven.y);
			firs = mix(firs, 0.42 + 0.55 * (crowns - 0.42) + 1.2 * uneven.x, low);
		}
		float clears = steep / (tops * mix(1.0, tips, whole) * mix(1.0, 0.70 + 0.70 * firs, FIRS * calm)) + mix(0.9, 0.55, water) * (1.0 - small * water) * streak + 0.15 * shiver + 0.5 * twigs;
		clears = mix(clears, steep / tops, close * (1.0 - water));
		// Where the gap in the wood is wide, the crowns beside it still lean into the sheet.
		float leans = low * calm * smoothstep(0.28, 0.74, firs);
		sky = smoothstep(mix(mix(mix(0.70, 0.40, close), 0.76, still), 0.84, clear_), mix(mix(mix(1.10, 1.9, close), 1.0, still), 0.96, clear_), clears) * (1.0 - 0.6 * leans);
		// The gap glows above the tops, and rain cloud overhead is duller: under open sky the tar stays in sight. Between the
		// trunks a little of the day comes through. Where one looks down on the road close by, the gap does not glow.
		float glow = mix(1.9, 1.1, smoothstep(0.17, 0.42, facing));
		// Behind the car all this light is dimmed below, so the wood is taken twice in a pool: as pale as the haze before it is.
		// Between the stems the haze behind them comes through, in upright strips that the ripples shake.
		if (clear_ > 0.0) {
			float stems = textureLod(skins, vec3(shaken * 1.7, 0.62, MACRO), 1.5).g + 0.6 * twigs;
			wood = mix(wood, (0.14 + 0.55 * smoothstep(0.36, 0.60, stems) * smoothstep(1.3, 0.35, clears)) * HAZE + 0.7 * wood, clear_) * (1.0 + 1.1 * clear_);
		}
		vec3 day = mix(wood * (1.0 + 1.6 * streak), CLOUD * mix(mix(1.1, glow, smoothstep(0.9, 1.5, clears)), 0.6, smoothstep(1.8, 5.0, clears)), sky);
		vec4 car = vec4(0.0);
		vec3 lamps = vec3(0.0);
		float shows = 0.0;
		float loose = 0.0;
		if (wakeHead.w > 0.0 && paved > 0.0 && eye < 30.0) {
			float strand = 0.5;
			// Water that a fast car has just run through is no still pool, however deep it stands.
			loose = THIN_TAIL * Fast();
			float mirrors = water * (1.0 - 0.85 * loose);
			vec2 torn = vec2(0.0);
			// What of the tail can be seen lies within some 3 m of it, so only there the film's own shapes are asked for.
			float past = mod(wakeHead.x - along + 0.5 * ROAD_LENGTH, ROAD_LENGTH) - 0.5 * ROAD_LENGTH;
			if (abs(past) < 7.0 && abs(wakeHead.y - aside) < 4.0) {
				float smears = floor(ROAD_LENGTH / 11.0 + 0.5) / ROAD_LENGTH;
				strand = textureGrad(skins, vec3(aside / 0.8, along * smears, MACRO), vec2(stepX.x / 0.8, stepX.y * smears), vec2(stepY.x / 0.8, stepY.y * smears)).g;
				// The noise in that picture has a grid. Read as wide as long it broke the car into squares, so it is drawn out along the road
				// and lies askew. Ruts shift what is mirrored, and the grain of the tar frays it.
				float draws = floor(ROAD_LENGTH / 4.6 + 0.5) / ROAD_LENGTH;
				torn = 0.8 * (textureGrad(skins, vec3(aside / 0.7 + 0.3 * strand, along * draws + 0.9 * aside, MACRO), vec2(stepX.x / 0.7, stepX.y * draws + 0.9 * stepX.x), vec2(stepY.x / 0.7, stepY.y * draws + 0.9 * stepY.x)).rg - 0.5);
				torn += vec2(0.7 * tilts, 0.22 * (m.Height - 0.5));
				// Metres long, for at speed all that is shorter runs together into one clean stripe.
				float shoal = floor(ROAD_LENGTH / 3.2 + 0.5) / ROAD_LENGTH;
				vec4 shoals = textureGrad(skins, vec3(aside / 1.3 + 0.4, along * shoal, MACRO), vec2(stepX.x / 1.3, stepX.y * shoal), vec2(stepY.x / 1.3, stepY.y * shoal));
				// Further from the car less and less of the film is whole enough to show it.
				float thins = 0.05 * clamp(past - 2.4, 0.0, 2.0);
				shows = smoothstep(0.40 + thins, 0.64 + thins, 0.6 * shoals.g + 0.4 * shoals.a);
			}
			car = Mirrored(way, right, ahead, along, aside, steep, streak, (torn * vec2(0.14, 0.20) + vec2(0.25 * (strand - 0.5), 0.0)) * (1.0 - 0.45 * mirrors), strand, mirrors, loose, lamps);
			car.a *= paved;
			// A car so near gives far more light back than the wood behind the haze, and it is what one looks at.
			day = mix(day, car.rgb * TAIL_SHINES, car.a);
		}
		// Water gives back a fiftieth of what stands straight above it, so a pool at one's feet shows its floor and only a far one
		// the sky. More than that makes white tongues beside the chase camera. The car's tail would be lost in it, and gets more.
		// The car's picture lies whole in a pool and on soaked tar, and is gone where the tar has drained.
		float wetted = smoothstep(0.10, 0.55, film + 0.35 * soaked);
		o.Emissive = day * GivesBack(vec3(mix(0.035, mix(0.02, mix(0.11, 0.05, loose), car.a), water)), mix(0.16, 0.05, water), facing) * mix(max(sheet, CAR_SHEET * wetted * car.a), 1.0 - 0.9 * lines, water);
		// The soaked rim still shows some of the day that lies in the pool, without a shape, so a bright pool has no cut edge.
		o.Emissive += day * GivesBack(vec3(0.02), 0.10, facing) * (0.42 * rim * rim * paved * (1.0 - car.a));
		// Wet stones turn every way, so a little of the whole sky comes back from them wherever one stands.
		o.Emissive += OVERHEAD * sheet * (1.0 - water) * (1.0 - 0.8 * car.a);
		// And far down the road a broad sheen, less of it where the wood ahead stands high. It lies over a pool that mirrors
		// the wood as well, which would be a dark hole in it otherwise.
		// Seen flat, the gap in the wood ahead draws one wide streak through it, from the horizon to the eye. How high the wood
		// stands is reckoned from the eye there, so the streak keeps its place all the way down.
		// Tar that is soaked shows it whole and the rest hardly, so it stands in patches with clear edges. The patches have no
		// direction, or they would curl along a bend. Where the mirror above shows the sky already, it adds little. At the chase
		// camera's feet it is weaker, for the car's pale spray hangs before it there.
		float over = WOOD_HIGH / (WOOD_HIGH / tops + eye) - mix(0.30, 0.16, even) * streak - 0.05 * shiver - 0.05 * (1.0 - even) * (middle.g - 0.5);
		over += FIRS * soaked * 0.34 * (firs - 0.42);
		float gap = smoothstep(mix(0.46, 0.55, seat), mix(0.20, 0.10, seat), over) * (1.0 - mix(0.6, 0.35, seat) * dulls) * mix(mix(0.16, 0.42, seat) * mix(1.0, mix(0.75, 1.0, SEAT_SHEEN * seat), SHEETS), mix(1.0, mix(0.85, 0.66, SEAT_SHEEN), seat), soaked) * mix(1.0, mix(0.62, 0.42, smoothstep(13.0, 6.0, eye)), high);
		gap *= 1.0 - 0.6 * leans;
		float barred = 0.0;
		if (even > 0.0) {
			// One smooth mirror picture of sky and wood, drawn out towards the eye in upright columns with the stems and tops standing in
			// them. The tar's humps break it only where one looks steeply enough to see them, and first at its edges.
			float stems = grown * (textureLod(skins, vec3(shaken * 1.7, 0.62, MACRO), 1.5).g - 0.5), broken = smoothstep(34.0, 9.0, eye);
			breaks = mix(breaks, 0.62, water);
			// Standing water mirrors sharply where one looks down on it: trunks stay dark in it and the sky between them bright. A film
			// on the tar only smears both.
			float wet = tied * smoothstep(0.24, 0.52, max(worn_, water) + 0.22 * (near.g - 0.5) + 0.12 * (0.5 - m.Height));
			float seen = over + (0.16 + 0.26 * wet) * (firs - 0.42) - (0.30 + 0.50 * wet) * stems * (1.0 - small * water) + 0.24 * broken * (0.5 - breaks);
			gap = mix(gap, 0.82 * smoothstep(0.58 - 0.12 * wet, 0.04 + 0.12 * wet, seen) * mix(1.0, mix(0.68, 1.0, breaks), broken) * (1.0 - 0.5 * dulls), even);
			// Where the wood stands open the picture would be one milky white up to the car. Crowns and stems still stand in it there, and the
			// tar breaks it: whole in the wheel tracks, thin on the crown between them.
			float shapes = smoothstep(0.40, 0.72, firs) * 0.5 + clamp(1.6 * stems, -0.25, 0.4);
			gap *= 1.0 - even * smoothstep(38.0, 20.0, eye) * clamp(shapes + 0.5 * (0.6 - breaks), -0.1, 0.6);
			// Bright water has a reason to be where it is: a rut, a pool or the low edge of the road. The tar between them stays dark.
			gap *= mix(1.0, 0.44 + 0.46 * max(worn_, 0.7 * water) + 0.26 * wet + 0.20 * smoothstep(5.6, 6.9, off) - 0.10 * ridge, tied);
			// So near, the ray clears the wood, and the tracks would be one even pale. Single tall trunks still stand in them, in the
			// same upright columns as further out.
			// Each is a few degrees wide, and hardly shaken on its way down: with a crooked edge it would be a dark blot with a bright line
			// round it.
			barred = wet * smoothstep(0.45, 0.67, textureLod(skins, vec3((turn + 0.0012 * (near.a - 0.5)) * 5.0, 0.62, MACRO), 0.0).g);
			gap *= 1.0 + 0.22 * wet - 0.48 * barred;
			gap *= 1.0 + 0.15 * ruts - 0.20 * crown - 0.35 * here * (1.0 - ruts) * smoothstep(0.45, 0.75, m.Height);
		}
		if (seat > 0.5) {
			// Stems of the wood ahead stand in the sheen as soft upright shades.
			gap *= 1.0 - 0.12 * smoothstep(0.42, 0.68, textureLod(skins, vec3(turn * 1.7, 0.62, MACRO), 1.0).g);
		}
		// The damp rim round a pool drinks the light, so the level water stands out from it without a line.
		gap *= 1.0 - 0.4 * rim * even;
		// Towards its broken edge the road drains into the gravel, so the wet part thins out there and is not cut off by the crumbs.
		gap *= 1.0 - 0.75 * even * smoothstep(ends - 2.2, ends - 0.05, off + 0.7 * (near.a - 0.5) + 0.9 * (rags.a - 0.5));
		// The pale patch is a little rougher, so the sheen is a little duller on it.
		gap *= (1.0 - 0.30 * pale) * (1.0 - 0.60 * settles);
		float broadly = gloss * exp(-2.5 * max(tops - steep, 0.0)) + 0.65 * gap * (1.0 - 0.9 * sky) * (1.0 - 0.15 * lines) * paved;
		broadly *= 1.0 - 0.45 * barred;
		// Seen from behind the car the tar near by is dark round its pools, or they would have no edge. A pool has no sheen on it.
		broadly *= mix(mix(0.25, 1.0, smoothstep(16.0, 40.0, eye) + (1.0 - smoothstep(16.0, 40.0, eye)) * even) * (1.0 - water * mix(1.0, 0.5 - 0.4 * small, even)), 1.0 - water * max(sky, smoothstep(14.0, 7.0, eye)), seat);
		o.Emissive += SHEEN * ((1.0 - 0.9 * car.a) * broadly * pow(1.0 - facing, 5.0));
		o.Emissive *= 1.0 - 0.6 * max(covered, foam);
		o.Emissive += CLOUD * (0.055 * edged * paved * (1.0 - 0.8 * car.a));
		float flat_ = smoothstep(0.42, 0.10, facing), pooled = max(water, soaked) * paved;
		// Haze hangs before the far wood and the low sky, and the higher sky is duller, so a sheet is no even white. Wind and rain
		// draw thin ripples through it that lie along the road, and each of them mirrors something darker.
		float waves = 0.55 * (rags.g - 0.5) + 0.45 * (rags.r - 0.5) + 0.35 * (near.a - 0.5);
		o.Emissive *= mix(1.0, mix(mix(0.29, mix(0.43, 0.85, even), flat_), mix(0.40, mix(0.56, 0.85, even), flat_), water), (1.0 - seat) * (1.0 - car.a));
		float most = max(o.Emissive.r, max(o.Emissive.g, o.Emissive.b));
		float brightest = mix(mix(WATER_BRIGHTEST.y, mix(WATER_BRIGHTEST.x, 0.45, even), flat_), mix(0.75, 0.46, SEAT_SHEEN), seat), knee = mix(0.55, 0.7, seat) * brightest, rest = brightest - knee;
		if (most > knee) o.Emissive *= (knee + rest * (1.0 - exp((knee - most) / rest))) / most;
		if (seat < 0.5) {
			// Far off the sheen would run together to one blank white. The same ruts and grooves go on in it to the bend.
			o.Emissive *= 1.0 - 0.36 * even * smoothstep(14.0, 38.0, eye) * paved * (1.0 - streams) * (1.0 - car.a);
		} else {
			// However bright the sky, worn ruts and grooves still lie in its picture along the road, and close by the stones.
			float glares = smoothstep(0.55, 0.95, max(o.Emissive.r, max(o.Emissive.g, o.Emissive.b)) / brightest);
			// Stones that rush by flicker most in a bright sheen.
			float relief = clamp(1.3 * (1.0 - mix(0.55, 1.0, glares) * Fast()) * paved * flecked, -0.45, 0.60);
			// Where it is bright the uneven tracks break it, or it would be a white sheet. Elsewhere all the wear of the lane shows.
			o.Emissive *= (1.0 - mix(0.40 * (1.0 - breaks), 0.50 * (1.0 - streams), glares) * paved * (1.0 - 0.2 * water)) * (1.0 + relief * (1.0 - 0.6 * water) * (1.0 - 0.7 * lines));
		}
		// Only wet tar shows them, a thin wash of mud on it hardly, and nothing thicker.
		float mirror = paved * (1.0 - covered) * (1.0 - foam) * (1.0 - 0.4 * silted) * (1.0 - car.a);
		if (eye < 110.0 && mirror > 0.01) {
			vec2 stands = 0.95 * mirror * smoothstep(0.0, 0.3, film) * Stands(i.WorldPosition, normalize(mix(around, reflect(-i.View, i.Normal), 0.6)), ahead, along, eye, 0.55 * near.g + 0.45 * near.r);
			o.Emissive = mix(mix(o.Emissive, vec3(0.195, 0.200, 0.200), stands.x), vec3(0.130, 0.040, 0.034), stands.y);
		}
		o.Emissive *= 1.0 + (1.0 - seat) * pooled * (1.0 - car.a) * (1.0 - 0.85 * even) * clamp(1.5 * waves - 0.06, -0.38, 0.12) * (1.0 - water);
		// The floor of a pool is even brown silt: no stone's grain shows through, and beside the tar it is dark.
		m.Colour = mix(m.Colour, 0.40 * m.Colour + vec3(0.0170, 0.0166, 0.0152), 0.8 * water * (1.0 - seat) * (1.0 - 0.6 * even) * paved * (1.0 - 0.9 * lines));
		// The car stands before most of the sky that lights the road close to it, so its picture is darker than the tar round it.
		o.Albedo = m.Colour * mix(1.0, 0.7, water) * (1.0 - 0.72 * car.a);
		// Lines, sand, stones, shoals in the film and the tracks that tyres have pressed dry break the streaks. A bright film or pale water under
		// them takes on their red and gets darker by it: red light on top of white would only be pink.
		lamps *= paved * mix(0.45, 1.0, wetted) * mix(0.5, 1.0, breaks) * (1.0 - 0.6 * lines) * mix(0.12, 1.0, shows) * (0.55 + 0.9 * m.Height);
		// Where all of that comes together it would be a bright stroke, so the strongest part is held down.
		lamps /= sqrt(sqrt(1.0 + pow(lamps.r / STREAK_MOST, 4.0)));
		vec3 reddens = mix(vec3(1.0), vec3(0.66, 0.34, 0.31), 1.0 - exp(-55.0 * lamps.r));
		o.Emissive = o.Emissive * reddens + lamps;
		o.Albedo *= reddens;
		o.Metalness = 0.0;
		o.Roughness = max(m.Rough, MIRROR_ENDS);
	}
}
]==]

local LAND = [==[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	if (!skinsBound() || !reliefsBound()) {
		o.Albedo = vec3(0.04, 0.035, 0.02);
		return;
	}
	vec2 at = i.WorldPosition.xz;
	float wet;
	Mat m = Floor(at, dFdx(at), dFdy(at), abs(i.Attributes[0].y), wet);
	o.Albedo = m.Colour;
	o.Normal = normalize(i.Normal + vec3(m.Lean.x, 0.0, m.Lean.y));
	o.Roughness = m.Rough;
	o.Occlusion = m.Open;
	o.Specular = 0.5;
}
]==]

-- A colour's share as light, which is what a shader reckons in.
local function Linear(share: number): number
	return if share <= 0.04045 then share / 12.92 else ((share + 0.055) / 1.055) ^ 2.4
end

local function Shader(name: string, parent: Instance, source: string): ShaderScript
	local values: { [string]: number } = {
		HALF_WIDTH_VALUE = Path.HalfWidth,
		SHOULDER_VALUE = Path.Shoulder,
		LANE_VALUE = Path.LaneWidth,
		ROAD_LENGTH_VALUE = Path.Length,
		START_ALONG_VALUE = Path.StartAlong,
		HAZE_START_VALUE = Day.HazeStart,
		HAZE_DISTANCE_VALUE = Day.HazeDistance,
		SHEETS_VALUE = Puddle.Sheets,
		SHEET_FROM_VALUE = Puddle.SheetFrom,
		SHEET_FULL_VALUE = Puddle.SheetFull,
		SHEET_DEEP_VALUE = Puddle.SheetDeep,
		POOLS_FROM_VALUE = Puddle.PoolsFrom,
		BROKEN_VALUE = Ground.Broken,
		SCREEN_MIRROR_VALUE = if Day.Traced then 0 else 1,
	}
	local text = string.gsub(COMMON, "LAYER_COUNT", tostring(#Paint.Layers)) .. source
	text = string.gsub(text, "HAZE_VALUE", string.format("%.5f, %.5f, %.5f", Linear(Day.Haze.R), Linear(Day.Haze.G), Linear(Day.Haze.B)))
	text = string.gsub(text, "NODES_VALUE", table.concat(Ground.Nodes, ".0, ") .. ".0")
	if string.find(text, "STANDINGS_VALUE", 1, true) then
		local stands, firsts = Posts.Shown()
		local places: { string } = {}
		for index, stand in stands do
			local at = Posts.At(stand)
			places[index] = string.format("vec4(%.2f, %.2f, %.2f, %d.0)", at.X, at.Y, at.Z, if stand.Kind == "Sign" then 2 else 1)
		end
		text = string.gsub(text, "STANDINGS_VALUE", table.concat(places, ", "))
		text = string.gsub(text, "FIRSTS_VALUE", table.concat(firsts, ", "))
		text = string.gsub(text, "STANDINGS_COUNT", tostring(#stands))
		text = string.gsub(text, "FIRSTS_COUNT", tostring(#firsts))
		text = string.gsub(text, "FALLEN_BITS", tostring(Posts.Bits))
	end
	for key, value in values do
		text = string.gsub(text, key, string.format("%.5f", value))
	end
	local made = Instance.new("ShaderScript")
	made.Name = name
	made.Source = text
	made.Parent = parent
	return made
end

-- The materials, with their shaders, under `parent`. `Wake` is the road's again, for the parts with the car's track.
function Look.Materials(parent: Instance): { Road: Material, Wake: Material, Land: Material }
	local function Make(name: string, shader: ShaderScript): Material
		local material = Instance.new("Material")
		material.Name = name
		material.Shader = shader.Name
		material.Parent = parent
		return material
	end
	local road = Shader("RallyRoad", parent, ROAD)
	return {
		Road = Make("RallyRoad", road),
		Wake = Make("RallyWake", road),
		Land = Make("RallyLand", Shader("RallyLand", parent, LAND)),
	}
end

return Look
