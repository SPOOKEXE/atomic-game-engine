--!strict
-- The water on the windscreen as the eye behind it sees it. A pass over the lit picture: each pixel's ray meets the
-- glass, and where a drop sits the picture outside is read again from where the drop bends it to.
--
-- Nothing is remembered from frame to frame. The wiper's swing is a known function of time, so the moment the blade
-- last went over a place can be worked out, and with it which drops have had the time to land there and grow.

local Shape = require(script.Parent.Parent.RallyBody.Shape)
local Glass = require(script.Parent.Glass)

local function Vec(name: string, ...: number): string
	local parts = { ... }
	local text = {}
	for _, part in parts do
		table.insert(text, string.format("%.6f", part))
	end
	return `const vec{#parts} {name} = vec{#parts}({table.concat(text, ", ")});\n`
end

local function Number(name: string, value: number): string
	return string.format("const float %s = %.6f;\n", name, value)
end

-- The car's directions in the plane of the glass, for what the glass mirrors.
local carUp = Glass.Frame:VectorToObjectSpace(Vector3.yAxis)
local carRight = Glass.Frame:VectorToObjectSpace(Vector3.xAxis)
local carBack = Glass.Frame:VectorToObjectSpace(Vector3.zAxis)
local origin = Glass.Frame:PointToObjectSpace(Vector3.zero)

-- The clear part of the windscreen in the two numbers of its surface, and the slanted edges of the side windows:
-- the way into the opening from the front of the door's window and from the back of the one behind it.
local low, high = Shape.WindscreenOpening[1], Shape.WindscreenOpening[2]
local function Edge(from: Shape.Corner, to: Shape.Corner): (number, number)
	local back, rise = to.X - from.X, to.Y - from.Y
	local length = math.sqrt(back * back + rise * rise)
	return rise / length, -back / length
end
local door, quarter = Shape.DoorWindow, Shape.QuarterWindow
local doorX, doorY = Edge(door[1], door[2])
local quarterX, quarterY = Edge(quarter[3], quarter[4])

local numbers = Number("HALF_BASE", Glass.HalfBase)
	.. Number("HALF_TOP", Glass.HalfTop)
	.. Number("TALL", Glass.Height)
	.. Vec("BOW", Glass.Along, Glass.AlongLess, Glass.Into, Glass.IntoMore)
	.. Number("BULGE", Glass.Bulge)
	.. Vec("CLEAR", math.abs(low.X), math.abs(high.X), (low.Y + high.Y) / 2, (high.Y - low.Y) / 2)
	.. Vec("DOOR", door[1].X, door[1].Y, doorX, doorY)
	.. Vec("QUARTER", quarter[4].X, quarter[4].Y, quarterX, quarterY)
	.. Vec("PIVOT", Glass.Pivot.X, Glass.Pivot.Y)
	.. Number("INNER", Glass.BladeInner)
	.. Number("OUTER", Glass.BladeOuter)
	.. Number("PARK", Glass.Park)
	.. Number("SWEEP", Glass.Sweep)
	.. Number("PERIOD", Glass.Period)
	.. Vec("CAR_UP", carUp.X, carUp.Y, carUp.Z)
	.. Vec("CAR_RIGHT", carRight.X, carRight.Y, carRight.Z)
	.. Vec("CAR_BACK", carBack.X, carBack.Y, carBack.Z)
	.. Vec("CAR_ORIGIN", origin.X, origin.Y, origin.Z)

return [[
#pragma parameter vec3 eye = 0, 0.3, 1.2
#pragma parameter float clock = 0
#pragma parameter vec3 turn = 0, 0, 0
#pragma parameter float blow = 0
#pragma parameter float lean = 0
#pragma parameter float crept = 0
#pragma parameter float rain = 1
#pragma parameter float mist = 0.12
]] .. numbers .. [[

// Seconds over which the wiper smears, and the longest smear as a share of a piece's width. The shutter's whole time would
// leave but a faint shade of a blade this thin. Under
// one width the middle of a piece stays black: seen through, arm and blade read as a doubled ghost.
const float OPEN = 0.0110, THIN = 0.7;
// How much larger the drops are, and the room each has, than the real ones of a drizzle.
const float LARGE = 1.15;
// The glass is an arm's length away and the lens looks at the wood. Pixels over which the wiper's edges are out of focus
// even when it rests, and the same for a drop's.
const float BLUNT = 2.6;
// For a drop's edge: in the middle of the picture and at its rim, how much softer some patches of the glass are, and how unlike two
// neighbours: all equally sharp, they look printed on.
const vec2 FOCUS = vec2(1.3, 3.0);
const float UNEVEN = 1.3, UNLIKE = 0.6;
// The same for the small picture inside a drop. Four reads make it, and sharper than this they show as four.
const float INNER_SOFT = 6.0;
// The longest a drop may look from end to end, in pixels of a picture 1080 high, and the radius from which on one is a round
// lens and no ragged splash. A larger ragged one looks like dirt or paper.
const float LONGEST = 36.0, LENS = 6.0;
// How ragged such a lens still is, against 1 for a small splash: clean circles look like one stamp set again and again.
const float RAGGED = 0.85;
// How near the arm lies to the glass, 1 for a real one. At a real height the eye beside it sees it as a second line.
const float HUGS = 0.45;
// How much of the cloud's light the wiper's wet black holds, and how much of it a drop's bright foot keeps.
const float WET_BLACK = 1.0, GLINT = 0.72;
// What the blade leaves behind it: how far the film bends the view, metres on the glass, and how milky it is.
const float DRAG = 0.0018, MILK = 0.052;
// Most of the rain on a glass is specks of a pixel or three, too small to be a lens: how thick they lie where the blade never
// comes, and behind it when it is due again. And how much of the light above a speck holds.
const vec2 SPECKS = vec2(0.55, 0.10);
const float THIN_LIGHT = 0.30;
// Such water is only drawn from so many pixels on, and is whole at so many: a speck of one pixel looks like noise.
const vec2 SEEN_FROM = vec2(0.45, 1.2);
// Before a light sky such water hardly shows: how much of it is left there, and how light the view is where it begins to fade and
// where no more of it goes.
const float BEFORE_SKY = 0.22;
const vec2 LIGHT_VIEW = vec2(0.16, 0.42);
// Before a nearly black wood it would stand out as hard white dots: how much of it is left there, and between which lights.
const float BEFORE_BLACK = 0.15;
const vec2 DARK_VIEW = vec2(0.015, 0.075);
// The air blows drops outwards from this place under the glass. Each runs a little way and hangs. How many there are.
const vec2 BLOWN_FROM = vec2(0.0, -0.22);
const float BLOWN = 0.55;
// The blade leaves the glass bare. Seconds after it in which the first drop has landed again, and the last: the blade is back after 1.3
// at the latest, so that many never land and a plain fan stays behind it.
const vec2 LANDS = vec2(0.34, 1.90);
// Where the blade turns back it leaves the water it pushed as one thin line: how far before its last place, metres, how wide,
// and how much of the view it takes: pale before the wood and dull before the wet road.
const float LEFT = 0.007, LINE = 0.0030, LEFT_COVER = 0.95;
// How far apart the beads lie that a running drop leaves behind, metres: nearer ones run together when out of focus.
const float BEADS = 0.009;
// The light from above that a drop holds before the wood, and how much of it is this and not what is seen there just now.
const vec3 OVERHEAD = vec3(0.12, 0.13, 0.135);
const float STEADY = 0.50;
// Some drops catch the sky far better than others: how much of the grey the dullest holds, and how much more the brightest.
const vec2 CATCHES = vec2(0.75, 1.5);
// The rim of the arc holds a thin ridge of water, torn into short swollen pieces: unbroken it reads as a wire. Metres that it wanders, how wide it is, and how much of the view it takes.
const float RIM_WANDERS = 0.011, RIM = 0.0025, RIM_COVER = 0.66;
// How many chains of drops a stroke of the blade throws over the end of its arc at most.
const int PUSHED = 3;
// Water gathers in patches and leaves bare glass between them: from which height of the pattern on there is some and where it lies thickest,
// and how much of it lies in between.
const vec2 GATHERS = vec2(0.42, 0.68);
const float BETWEEN = 0.10;
// Low on the glass hardly any lies: over the black vents before the glass it reads as noise. Up to and from which height, metres, and how much.
const vec2 FOOT = vec2(0.04, 0.17);
const float AT_FOOT = 0.10;
// The small drops keep closer company still: between which heights of a finer pattern bare glass goes over into a cluster, and how many of
// them stand on the bare glass and in a cluster.
const vec2 CLUSTERS = vec2(0.36, 0.58), CROWDS = vec2(0.30, 2.40);
// The dark edge where a drop turns the light away, and the one bright point of the sky on its skin.
const float RING = 0.55, SPARK = 0.75;
// Before the light sky a drop shows that sky again, upside down: clear in its middle and foot, dark in a soft rim where it turns the
// light away, most in its crown. How dark the rim is, how dark the middle, and how dark a drop too small to show the two.
const float SKY_RIM = 0.94, SKY_MIDDLE = 0.08, SKY_SMALL = 0.62;
// How much of the dark rim a small drop has, the least and the most, and from how many pixels to how many it gets all of it.
const vec2 FAINT = vec2(0.74, 1.00), WHOLE = vec2(3.0, 7.0);
// How much of what stands behind a drop shows in its crown before the wood, and the rest is the road: with less a drop is a grey
// pebble there. Before the sky it shows the road alone, and stands dark.
const float SEE_THROUGH = 0.70;
// Beyond the wiper's arc the drops hang together in strings that the air has drawn out from this place under the glass: one swollen head
// and an uneven neck behind it, or three or four beads in a row. How many of the places for one hold a string.
const vec2 STRUNG_FROM = vec2(0.0, -0.10);
const float STRUNG = 0.60;
// How far a string's tail bends to one side, in widths of its lane, and how long its waves are, the shortest and the longest against the
// middle ones: with one bend for all, two side by side look like copies.
const float BOWS = 0.42;
const vec2 WAVES = vec2(0.65, 1.20);
// They are seen where the view behind is lighter than this, and whole from the second on: before the dark wood a bent string turns
// olive like flawed glass, and there the small drops stand alone.
const vec2 WOODS = vec2(0.07, 0.19);
// They are made from the single drops: how many of those are left there.
const float SINGLE = 0.72;
// Half as wide as a string's head is, the least and the most, metres as the eye sees them, and pixels of half width under which
// none is drawn: a thin one reads as a scratch.
const vec2 HEAD = vec2(0.0027, 0.0062), LEAST = vec2(1.0, 1.7);
// A string has no light of its own. It turns the view across its width, that many of its half widths at its edge, and before the wood
// and the mist it stays between so many times as dark and as light as what stands behind it: paler ones read as chalk, darker ones as sticks.
const float TURNS = 4.0, DARKEST = 0.66, LIGHTEST = 1.12;
// How dark its upper side is before the wood, and before the sky.
const float WOOD_RIM = 0.50, STRING_RIM = 0.90;
// A run is clear: how much of the view it keeps, and how much of the sky's light its one bright edge holds.
const float RUN_CLEAR = 0.72, RUN_EDGE = 0.16;
const vec3 SKY = vec3(0.62, 0.66, 0.68);

float Hash(vec3 at) {
	uvec3 q = uvec3(ivec3(floor(at + 0.5)) + 32768);
	uint h = q.x * 0x8da6b343u ^ q.y * 0xd8163841u ^ q.z * 0xcb1ab31fu;
	h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12; h *= 0x297a2d39u; h ^= h >> 15;
	return float(h >> 8) / 16777216.0;
}

float Smooth(vec2 at, float seed) {
	vec2 cell = floor(at), part = at - cell;
	part = part * part * (3.0 - 2.0 * part);
	return mix(mix(Hash(vec3(cell, seed)), Hash(vec3(cell + vec2(1, 0), seed)), part.x),
		mix(Hash(vec3(cell + vec2(0, 1), seed)), Hash(vec3(cell + vec2(1, 1), seed)), part.x), part.y);
}

vec3 Turned(vec3 v) {
	float w = sqrt(max(1.0 - dot(turn, turn), 0.0));
	vec3 twice = 2.0 * cross(turn, v);
	return v + w * twice + cross(turn, twice);
}

// Pixels over which water on this part of the glass is out of focus.
float soft = 2.2;
// How much of a run lies here, and how much of its bright edge.
vec2 run_ = vec2(0.0);
// The string at this place: how much of it covers the pixel, how far across it that is from -1 to 1, half its width in pixels.
vec3 string_ = vec3(0.0);
vec2 along_ = vec2(0.0, 1.0);

// How much water has gathered at a place on the windscreen, from BETWEEN to 1.
float Gathered(vec2 p) {
	return mix(BETWEEN, 1.0, smoothstep(GATHERS.x, GATHERS.y, 0.62 * Smooth(p * 7.0, 8.0) + 0.38 * Smooth(p * 23.0, 15.0))) * mix(AT_FOOT, 1.0, smoothstep(FOOT.x, FOOT.y, p.y));
}

// 0 while the windscreen is drawn, 1 for the windows at the sides.
float pane = 0.0;

// How closely the small drops stand at a place.
float Crowded(vec2 p) {
	return mix(CROWDS.x, CROWDS.y, smoothstep(CLUSTERS.x, CLUSTERS.y, 0.6 * Smooth(p * 31.0, 19.0) + 0.4 * Smooth(p * 73.0, 21.0)));
}
// How this pixel's ray slants over the glass: the way along it, and how much shorter things look that way.
vec2 slant = vec2(0.0, 1.0);
float lying = 1.0;

void Slant(vec3 way) {
	lying = clamp(abs(way.z) / length(way), 0.4, 1.0);
	slant = length(way.xy) > 1e-4 ? normalize(way.xy) : vec2(0.0, 1.0);
}

vec2 AsSeen(vec2 v) {
	return v - slant * dot(v, slant) * (1.0 - lying);
}

// The windscreen is bowed. For a place on the flat sheet through its middle: how far up the bowed glass it is, from
// 0 to 1, and how far into the cabin the glass stands there. See `Glass.Along`.
vec2 Bowed(vec2 p) {
	float up = clamp(p.y / TALL, 0.0, 1.0);
	float across = p.x / mix(HALF_BASE, HALF_TOP, up), square = min(across * across, 1.3);
	up = (p.y - square * (BOW.x - BOW.y * up)) / TALL;
	return vec2(up, square * (BOW.z + BOW.w * up) - BULGE * up * (1.0 - up));
}

// How far inside the opening a place on the windscreen is, negative outside.
float Inside(vec2 p) {
	float up = Bowed(p).x;
	float half_ = mix(CLEAR.x * HALF_BASE, CLEAR.y * HALF_TOP, clamp(up, 0.0, 1.0));
	vec2 q = abs(vec2(p.x, (up - CLEAR.z) * TALL)) - vec2(half_, CLEAR.w * TALL) + 0.05;
	return 0.05 - length(max(q, vec2(0.0))) - min(max(q.x, q.y), 0.0);
}

// The same for the door's window and the one behind it, `at` as metres back and up in the car.
float InsideSide(vec2 at) {
	float level = min(at.y - 0.95, 1.287 - at.y);
	float door = min(dot(at - DOOR.xy, DOOR.zw), 0.468 - at.x);
	float behind = min(dot(at - QUARTER.xy, QUARTER.zw), at.x - 0.6);
	return min(level, max(door, behind));
}

// Seconds since the blade went over a place, and which stroke that was. Where it never goes: a long time, stroke 0.
vec2 Wiped(vec2 p) {
	if (pane > 0.5) return vec2(100.0, 0.0);
	vec2 q = p - PIVOT;
	float r = length(q);
	float angle = atan(q.y, q.x) - PARK;
	if (r < INNER || r > OUTER || angle < 0.0 || angle > SWEEP) return vec2(100.0, 0.0);
	float there = acos(clamp(1.0 - 2.0 * angle / SWEEP, -1.0, 1.0)) / 6.2831853;
	float cycle = clock / PERIOD;
	float out_ = cycle - there, back = cycle - (1.0 - there);
	float sinceOut = fract(out_), sinceBack = fract(back);
	return sinceOut < sinceBack ? vec2(sinceOut * PERIOD, 2.0 * floor(out_) + 5.0)
		: vec2(sinceBack * PERIOD, 2.0 * floor(back) + 6.0);
}

// Which way the air drives the water: up and outwards at speed, down when the car is slow.
vec2 Drive(vec2 p) {
	if (pane > 0.5) return normalize(vec2(blow, -1.0 + 0.8 * blow));
	return normalize(vec2(p.x * 1.1 * blow + lean, mix(-1.0, 0.75, blow)));
}

struct Drop {
	vec2 Local; // from its middle, 1 at the rim
	float Cover;
	float Size; // metres
	float Shine; // 0 for a clear one, 1 for one that catches the sky
};

void Keep(inout Drop best, vec2 away, float size, float stretch, vec2 way, float shine, float pixel) {
	if (size < 0.0004) return;
	float fine = pixel * lighting.Target.y / 1080.0, round_ = smoothstep(0.6 * LENS, 1.4 * LENS, size / fine);
	stretch = mix(stretch, min(stretch, 1.3), round_);
	float blurs = soft * (1.0 - 0.5 * UNLIKE + UNLIKE * fract(37.0 * shine));
	size = min(size, (0.5 * LONGEST - 0.9 * blurs) * fine / stretch);
	// A drop stands out of the glass, so on a glass seen this flat it still looks round.
	away = AsSeen(away);
	way = normalize(AsSeen(way));
	// Far off, as nearly every place is from the drop of its cell: what follows is dear.
	float most = (1.45 * size + 1.5 * blurs * pixel) * stretch;
	if (dot(away, away) > most * most) return;
	vec2 turned = vec2(dot(away, vec2(way.y, -way.x)), dot(away, way));
	turned.y /= stretch;
	// No drop is a clean circle.
	float turn_ = atan(turned.y, turned.x);
	float edge = size * (1.0 + mix(1.0, RAGGED, round_) * (0.20 * sin(turn_ * 2.0 + size * 9000.0) + 0.13 * sin(turn_ * 3.0 + size * 23000.0) + 0.07 * sin(turn_ * 5.0 + size * 41000.0)));
	float reach = length(turned);
	// It thins out to its edge, so no outline is drawn round it.
	float cover = 1.0 - smoothstep(min(edge - blurs * pixel, 0.62 * edge), edge + 0.9 * blurs * pixel, reach);
	// A drop smaller than a pixel dims with the share it covers.
	cover *= min(size / (0.7 * pixel), 1.0);
	// Where two meet, the larger one shows and their covers add up: the neck between them fills, and they have run together.
	float most_ = min(cover + best.Cover, 1.0);
	if (cover * size > best.Cover * best.Size) best = Drop(away / max(size * stretch, 1e-5), cover, size, shine);
	best.Cover = most_;
}

// How much of a pixel is covered by water too thin to be a lens: specks.
float thin = 0.0;

// Specks. One hash gives all that a speck needs. `thick` is how many of the cells hold one.
void Specks(vec2 p, vec2 wiped, float cell, float large, float thick, float seed, float pixel) {
	vec2 q = mat2(0.921, 0.390, -0.390, 0.921) * p / cell;
	// Each row is shifted by its own share, or they would stand in columns.
	q.x += 5.0 * Hash(vec3(floor(q.y), 5.0, seed));
	vec2 at = floor(q);
	float own = Hash(vec3(at, seed)), stroke = wiped.y, life = wiped.x;
	if (life > 50.0) {
		float age = clock / 9.0 + own * 7.0;
		stroke = floor(age);
	}
	float h = Hash(vec3(at, seed + 1.0 + 3.0 * stroke));
	// They land one by one after the blade.
	if (h > thick * smoothstep(LANDS.x, LANDS.y, life)) return;
	vec2 land = vec2(fract(h * 977.0), fract(h * 7919.0)) - 0.5;
	float big = fract(h * 131.0), size = large * (0.24 + 0.76 * big * big * big * big) / pixel;
	// Seen as round as the larger drops, or they would lie there as short level dashes.
	vec2 away = AsSeen((q - at - 0.5 - 0.62 * land) * mat2(0.921, 0.390, -0.390, 0.921));
	float turned = atan(away.y, away.x), off = length(away) * cell / pixel;
	size *= 1.0 + 0.30 * sin(2.0 * turned + 40.0 * big) + 0.18 * sin(3.0 * turned + 90.0 * big);
	thin = max(thin, (1.0 - smoothstep(size - 0.4 * soft, size + 0.6 * soft, off)) * smoothstep(0.5 * SEEN_FROM.x, SEEN_FROM.y, size) * (0.30 + 0.70 * fract(h * 3571.0)) * (1.0 - smoothstep(0.38, 0.5, max(abs(q.x - at.x - 0.5), abs(q.y - at.y - 0.5)))));
}

// Drops on the run before the air. They leave no tail: before the wood one reads as a white scratch.
void Blown(inout Drop best, vec2 p, float lanes, float cell, float large, float share, float seed, float pixel) {
	vec2 q = p - BLOWN_FROM;
	float r = length(q), turned = atan(q.x, q.y), own = floor(turned / lanes), rows = r / cell + 5.0 * Hash(vec3(own, 1.0, seed));
	float row = floor(rows), start = r - (rows - row) * cell;
	vec3 name = vec3(own, row, seed);
	float a = Hash(name + vec3(0, 0, 100)), b = Hash(name + vec3(0, 0, 200));
	float lane = (own + 0.5 + 0.4 * (a - 0.5)) * lanes, foot = start + (0.10 + 0.25 * b) * cell;
	vec2 way = vec2(sin(lane), cos(lane)), wiped = Wiped(BLOWN_FROM + way * foot);
	float life = wiped.x - mix(LANDS.x, LANDS.y, a), stroke = wiped.y;
	if (wiped.x > 50.0) {
		float span = mix(2.2, 6.0, b), age = clock / span + a;
		stroke = floor(age);
		life = min(fract(age) * span, (1.0 - fract(age)) * span * 3.0);
	}
	float chance = Hash(name + vec3(0, 0, 300.0 + 7.0 * stroke));
	if (life <= 0.0 || chance > share * Gathered(BLOWN_FROM + way * foot) * (wiped.x > 50.0 ? 1.3 : 0.30) * (0.25 + 0.75 * blow)) return;
	float c = fract(chance * 977.0), ran = (0.12 + 0.50 * c) * cell * (1.0 - exp(-2.2 * life)) * blow, head = foot + ran;
	float size = min(large * (0.35 + 0.65 * c * c), 0.28 * lanes * r) * smoothstep(0.0, 0.15, life);
	// It strays from its lane the more the further it ran.
	float strays = 0.42 * lanes * (Smooth(vec2(head * 42.0, own + 9.0 * row), seed + 2.0) - 0.5) * min(ran / 0.012, 1.0);
	vec2 to = vec2(sin(lane + strays), cos(lane + strays));
	Keep(best, p - BLOWN_FROM - to * head, size, 1.25 + 0.5 * a, to, 0.35 + 0.65 * b, pixel);
}

// What the blade throws over the end of its arc: after each stroke a few short chains of drops, each at a place of its own. They
// slide on outwards, draw apart and are gone within a second. Longer or paler they would read as handwriting.
void Pushed(inout Drop best, vec2 p, float r, float pixel) {
	if (r < OUTER - 0.01 || r > OUTER + 0.13) return;
	float strokes = floor(2.0 * clock / PERIOD);
	for (int k = 0; k < 2 * PUSHED; ++k) {
		float stroke = strokes - float(k / PUSHED);
		vec3 name = vec3(stroke, float(k % PUSHED), 101.0);
		float a = Hash(name), b = Hash(name + vec3(0, 0, 1)), c = Hash(name + vec3(0, 0, 2));
		if (c > 0.6) continue;
		// When the blade came by there, on its way out or back.
		float angle = SWEEP * (0.06 + 0.88 * a), there = acos(clamp(1.0 - 2.0 * angle / SWEEP, -1.0, 1.0)) / 6.2831853;
		float age = clock - PERIOD * (mod(stroke, 2.0) < 0.5 ? 0.5 * stroke + there : 0.5 * (stroke + 1.0) - there);
		if (age < 0.0 || age > 1.0) continue;
		vec2 out_ = vec2(cos(angle + PARK), sin(angle + PARK)), aside = vec2(-out_.y, out_.x) * (mod(stroke, 2.0) < 0.5 ? 1.0 : -1.0);
		vec2 from = PIVOT + out_ * (OUTER + 0.004 + 0.045 * b + 0.030 * (1.0 - exp(-2.5 * age)));
		if (dot(p - from, p - from) > 0.0016) continue;
		vec2 way = normalize(aside * (b - 0.2) + out_ * (0.35 + c));
		for (int bead = 0; bead < 5; ++bead) {
			float own = Hash(vec3(stroke, float(k % PUSHED) * 8.0 + float(bead), 103.0)), gone = 0.35 + 0.6 * own;
			float size = (0.0007 + 0.0014 * own * own) * smoothstep(0.0, 0.06, age) * (1.0 - smoothstep(0.6 * gone, gone, age));
			float at = (float(bead) - 2.0 + 0.7 * (own - 0.5)) * 0.0050 * (1.0 + 0.8 * age);
			vec2 middle = from + way * at + vec2(-way.y, way.x) * 0.0032 * sin(float(bead) * 1.9 + 6.0 * a);
			Keep(best, p - middle, size, 1.2 + 1.3 * fract(own * 7.0) * (1.0 - age), way, 0.12, pixel);
		}
	}
}

// How thick the drops lie: most under the roof and along the frame, where the wiper never comes.
float Thick(vec2 p) {
	if (pane > 0.5) return 1.0;
	float up = clamp(p.y / TALL, 0.0, 1.0);
	float out_ = max(abs(p.x) / mix(HALF_BASE, HALF_TOP, up), up);
	return mix(1.0, 1.4, smoothstep(0.35, 0.95, up)) * (1.0 + 1.3 * smoothstep(0.65, 0.98, out_) * smoothstep(0.3, 0.8, up));
}

// Glass the blade goes over holds fewer drops, so that the driver sees the road through it.
float Held(vec2 wiped) { return wiped.x > 50.0 ? (pane > 0.5 ? 1.25 : 1.25 * mix(1.0, SINGLE, blow)) : 0.55; }

// Drops that sit where they landed. `share` of the cells hold one, and it never leaves its own cell, so that a pixel asks
// one cell only: this is drawn for every pixel of the view.
void Sitting(inout Drop best, vec2 p, float cell, float small, float large, float share, float seed, float pixel) {
	// Turned a little, so rows of cells never line up with the frame of the glass.
	float c = cos(seed * 1.7), s = sin(seed * 1.7);
	mat2 spin = mat2(c, s, -s, c);
	vec2 at = floor(spin * p / cell);
	vec2 way = Drive(((at + 0.5) * cell) * spin), drag = 0.16 * blow * (spin * way);
	// It lands somewhere in the cell, and the air may drag it on by `drag`. The room it has on that whole way bounds its size:
	// the few large ones sit near the middle, the many small ones anywhere.
	float big = pow(Hash(vec3(at, seed + 12.0)), 4.0);
	vec2 land = (0.94 - 0.5 * big) * (vec2(Hash(vec3(at, seed)), Hash(vec3(at, seed + 1.0))) - 0.5);
	land = clamp(land - 0.5 * drag, -0.46 - min(drag, 0.0), 0.46 - max(drag, 0.0));
	vec2 wide_ = max(abs(land), abs(land + drag));
	float room = (0.5 - max(wide_.x, wide_.y)) * cell * lying;
	vec2 middle = ((at + 0.5 + land) * cell) * spin;
	float own = Hash(vec3(at, seed + 6.0));
	// Most stay round. One in fifteen is drawn out by the air.
	float stretch = 1.0 + blow * (0.12 * own + 1.1 * smoothstep(0.93, 1.0, own));
	vec2 wiped = Wiped(middle);
	float life, stroke;
	if (wiped.x > 50.0) {
		// Never wiped: a drop lands, sits for some seconds and is blown off.
		float span = mix(1.8, 6.5, Hash(vec3(at, seed + 2.0)));
		float age = clock / span + Hash(vec3(at, seed + 3.0));
		stroke = floor(age);
		life = fract(age) * span;
		life = min(life, (1.0 - fract(age)) * span * 2.0);
	} else {
		stroke = wiped.y;
		// Drops land all the time, so just behind the blade there are none yet.
		life = wiped.x - mix(LANDS.x, LANDS.y, Hash(vec3(at, seed + 4.0 + stroke * 7.0)));
	}
	float chance = Hash(vec3(at, seed + 5.0 + stroke * 7.0));
	if (life <= 0.0 || chance > 0.9) return;
	// They gather: thick clusters beside nearly bare glass, large patches and small ones.
	float held = min(share * Thick(middle) * Held(wiped) * (pane > 0.5 ? 1.6 : 2.9 * Gathered(middle) * Crowded(middle)), 0.94);
	if (chance > held) return;
	// Air at speed drags a drop on by small jerks; it hangs between them.
	float jerks = life * (0.8 + 1.6 * chance / held) + Hash(vec3(at, seed + 7.0));
	jerks = floor(jerks) + smoothstep(0.0, 0.12, fract(jerks));
	middle += way * cell * min(0.035 * jerks, 0.16) * blow;
	// Many pinheads, few peas.
	float size = mix(small, large, big) * smoothstep(0.0, 0.18, life) * (wiped.x > 50.0 ? 1.0 : mix(0.45, 1.0, smoothstep(0.0, 0.8, life)));
	float shine = Hash(vec3(at, seed + 9.0 + stroke * 7.0));
	size = min(size, 0.92 * room / stretch);
	Keep(best, p - middle, size, stretch, way, shine * shine, pixel);
	// Every other one has caught a neighbour and clings to it. That one lies towards the middle of the cell, where there is
	// room for it.
	float mate = Hash(vec3(at, seed + 15.0 + stroke * 7.0));
	if (mate > 0.68) return;
	// A large one has none: the two would make a ragged patch.
	float alone = smoothstep(LENS, 1.7 * LENS, size / pixel);
	if (alone >= 1.0) return;
	vec2 to = -land * spin;
	float turned = atan(to.y, to.x) + 3.2 * (mate - 0.25), less = size * (0.4 + 0.9 * mate) * (1.0 - alone);
	Keep(best, p - middle - vec2(cos(turned), sin(turned)) * (0.8 * size + 0.55 * less), less, 1.0 + 0.5 * mate, way, shine * shine, pixel);
}

// The drops one watches, middling and large. At speed the air drives them up and outwards along narrow lanes: each lane
// hangs, lets go and hangs again, and no two do so together. `crept` is how many seconds of full wind there have been, so
// they slow down with the car. A drop grows while it sits, swallows a neighbour below it, is drawn out while it slides and
// leaves a short run behind it. One pixel asks one cell only.
void Creeping(inout Drop best, vec2 p, float lanes, float cell, float small, float large, float share, float pace, float seed, float pixel) {
	vec2 q = p + vec2(0.0, 1.1);
	float r = length(q);
	float turned = atan(q.x, q.y) + 0.9 * lanes * Smooth(vec2(r * 14.0, 1.0), seed);
	float own = floor(turned / lanes);
	float beat = 0.35 + 0.8 * Hash(vec3(own, 1.0, seed)), step_ = crept / beat + 9.0 * Hash(vec3(own, 2.0, seed));
	float slip = smoothstep(0.35, 1.0, fract(step_));
	float went = (floor(step_) + slip) * beat * pace * (0.4 + 1.2 * Hash(vec3(own, 3.0, seed)));
	float row = floor((r - went) / cell);
	vec3 name = vec3(own, row, seed);
	vec2 land = 0.56 * (vec2(Hash(name + vec3(0, 0, 100)), Hash(name + vec3(0, 0, 200))) - 0.5);
	float up = went + (row + 0.5 + land.y) * cell;
	float aside = (own + 0.5 + land.x) * lanes - 0.9 * lanes * Smooth(vec2(up * 14.0, 1.0), seed);
	vec2 way = vec2(sin(aside), cos(aside)), middle = way * up - vec2(0.0, 1.1);
	vec2 wiped = Wiped(middle);
	float life, stroke;
	if (wiped.x > 50.0) {
		float span = mix(2.5, 7.0, Hash(name + vec3(0, 0, 300))), age = clock / span + Hash(name + vec3(0, 0, 400));
		stroke = floor(age);
		life = min(fract(age) * span, (1.0 - fract(age)) * span * 3.0);
	} else {
		stroke = wiped.y;
		life = wiped.x - mix(LANDS.x, LANDS.y, Hash(name + vec3(0, 0, 500.0 + stroke * 7.0)));
	}
	float chance = Hash(name + vec3(0, 0, 600.0 + stroke * 7.0));
	if (life <= 0.0 || chance > min(share * Thick(middle) * Held(wiped) * 2.0 * Gathered(middle), 0.92)) return;
	float big = Hash(name + vec3(0, 0, 700)), mate = Hash(name + vec3(0, 0, 800));
	big *= big * big;
	float slides = 4.0 * slip * (1.0 - slip) * blow, meets = mate < 0.6 ? smoothstep(0.25, 0.9, life - 0.5 * mate) : 0.0;
	float room = min((0.5 - abs(land.x)) * lanes * up, (0.5 - abs(land.y)) * cell) * lying;
	float size = min(mix(small, large, big) * mix(0.6, 1.0, smoothstep(0.0, 0.8, life)) * (1.0 + 0.16 * meets), 0.8 * room);
	float shine = Hash(name + vec3(0, 0, 900)), stretch = 1.0 + 0.25 * mate + 0.9 * slides;
	shine *= shine;
	Keep(best, p - middle, size / sqrt(stretch), stretch, way, shine, pixel);
	if (mate < 0.6 && meets < 0.98) {
		vec2 from = -way + vec2(way.y, -way.x) * 2.2 * (mate - 0.3);
		float less = size * (0.45 + 0.6 * mate) * (1.0 - smoothstep(0.7 * LENS, LENS, size / pixel));
		Keep(best, p - middle - normalize(from) * (size + less) * mix(1.25, 0.45, meets), less, 1.0 + 0.5 * meets, normalize(from), shine, pixel);
	}
	if (slides > 0.05) Keep(best, p - middle + way * size * 3.2, size * 0.3 * slides, 6.0, way, 0.35, pixel);
}

// Where in its lane a run lies, some way up the glass: a wander that no other run repeats.
float Bend(float r, float own, float seed) {
	return 0.6 * (Smooth(vec2(r * 19.0, own), seed + 2.0) - 0.5) + 0.2 * (Smooth(vec2(r * 63.0, own), seed + 11.0) - 0.5);
}

// Drops too heavy to stay run down the unwiped glass while the car is slow. They hang and let go by turns, and each draws a wet
// thread that breaks up into ever smaller beads. `shown` is how much of it there is.
void Running(inout Drop best, vec2 p, float shown, float lanes, float large, float seed, float pixel) {
	if (shown < 0.05) return;
	// Lanes spread like a fan from far under the glass.
	vec2 q = p + vec2(0.0, 1.1);
	float r = length(q), turned = atan(q.x, q.y), own = floor(turned / lanes);
	float span = mix(1.3, 4.5, Hash(vec3(own, 3.0, seed))), age = clock / span + Hash(vec3(own, 4.0, seed)), turn_ = floor(age);
	if (Hash(vec3(own, turn_, seed + 5.0)) > 0.85 * shown) return;
	float went = fract(age);
	went += (0.8 * sin(went * 31.0 + own) / 31.0 + 0.5 * sin(went * 13.0 + own * 3.0) / 13.0);
	float lane = (own + 0.5) * lanes, bends = own * 5.0 + turn_ * 3.0;
	float trail = mix(0.04, 0.17, Hash(vec3(own, turn_, seed + 1.0)));
	float start = 1.1 + TALL, head = start - went * 0.36 + 0.02, behind = r - head;
	if (behind < -0.016 || behind > trail || r - start > 0.03) return;
	float size = large * (0.6 + 0.4 * Hash(vec3(own, turn_, seed + 8.0)));
	// The head, then the bead it left nearest to this place.
	for (int part = 0; part < 2; ++part) {
		float cell = floor((r - start) / BEADS + 0.5), left_ = Hash(vec3(own, cell, seed + 7.0));
		float spot = part == 0 ? head : start + (cell + 0.4 * (left_ - 0.5)) * BEADS;
		float gone = spot - head;
		if (part == 1 && (gone < 0.004 || left_ < 0.3)) continue;
		float at = lane + Bend(spot, bends, seed) * lanes;
		vec2 middle = vec2(sin(at), cos(at)) * spot - vec2(0.0, 1.1);
		// The blade takes it, but a new one may cross just behind the blade.
		if (Wiped(middle).x < 0.5) continue;
		float bead = min(size * 0.55 * (1.0 - gone / trail) * left_, 0.0036 * lying);
		Keep(best, p - middle, part == 0 ? size * 0.85 : bead, part == 0 ? 1.6 : 1.0, vec2(sin(at), cos(at)), part == 0 ? 0.5 : 0.2 + left_ * 0.5, pixel);
	}
	// The thread it leaves is clear, and only one edge of it holds the light of the sky.
	if (behind > 0.0 && Wiped(p).x > 0.5) {
		float side = (turned - lane) / lanes - Bend(r, bends, seed);
		side *= lanes * r;
		// Whole just behind the head, then torn into pieces of many lengths, some swollen, some gone: of one width it reads as a scratch.
		float torn = max(smoothstep(0.46, 0.60, Smooth(vec2(r * 80.0, bends), seed + 9.0)), 1.0 - smoothstep(0.004, 0.014, behind));
		float swells = Smooth(vec2(r * 130.0, bends), seed + 10.0), wide = size * (0.04 + 0.62 * swells * swells) * (1.0 - 0.5 * behind / trail);
		float cover = (1.0 - smoothstep(wide - 0.5 * soft * pixel, wide + 0.5 * soft * pixel, abs(side))) * min(wide / (0.5 * soft * pixel), 1.0);
		cover *= smoothstep(0.9, 1.9, wide / pixel) * torn * (1.0 - smoothstep(0.25 * trail, trail, behind));
		if (cover > run_.x) run_ = vec2(cover, smoothstep(0.0, 0.8, side / wide));
	}
}

// Where on the screen a place on the glass is, and how deep in the view.
vec3 SeenAt(vec2 p) {
	vec3 away = vec3(p, Bowed(p).y) - eye;
	float w = sqrt(max(1.0 - dot(turn, turn), 0.0));
	vec3 back = -turn, twice = 2.0 * cross(back, away);
	vec3 seen = away + w * twice + cross(back, twice);
	vec2 at = seen.xy / max(-seen.z, 1e-3) * lighting.View.y * lighting.Target.zw;
	return vec3(0.5 + at.x, 0.5 - at.y, max(-seen.z, 1e-3));
}

bool Outside(vec2 uv) { return any(greaterThan(abs(uv - 0.5), vec2(0.49))); }

// Strings of water. One pixel asks one place only. Each lies along a lane that leaves STRUNG_FROM, so all of them spread like a fan to the
// eye as well, lives for some seconds and creeps outwards by jerks.
void Strings(vec2 p, float lanes, float cell, float wide, float share, float seed, float pixel) {
	vec2 q = p - STRUNG_FROM;
	float r = length(q), turned = atan(q.x, q.y), own = floor(turned / lanes);
	float beat = 0.5 + 1.1 * Hash(vec3(own, 1.0, seed)), step_ = crept / beat + 9.0 * Hash(vec3(own, 2.0, seed));
	float went = (floor(step_) + smoothstep(0.55, 1.0, fract(step_))) * beat * 0.018;
	float rows = (r - went) / cell + 7.0 * Hash(vec3(own, 3.0, seed)), row = floor(rows);
	vec3 name = vec3(own, row, seed);
	float a = Hash(name + vec3(0, 0, 100)), b = Hash(name + vec3(0, 0, 200)), span = mix(2.4, 7.0, a), age = clock / span + b;
	name.z += 7.0 * floor(age) + 300.0;
	float life = min(fract(age) * span, (1.0 - fract(age)) * span * 2.0);
	float c = Hash(name), d = Hash(name + vec3(0, 0, 1)), e = Hash(name + vec3(0, 0, 2)), f = Hash(name + vec3(0, 0, 3));
	float g = Hash(name + vec3(0, 0, 4)), h = Hash(name + vec3(0, 0, 5)), waves = mix(WAVES.x, WAVES.y, g);
	float reach = mix(0.22, 0.80, d * mix(0.35, 1.0, h)), foot = 0.05 + (0.90 - reach) * e, u = (rows - row - foot) / reach;
	if (u < 0.0 || u > 1.0 || life <= 0.0) return;
	float mid = (own + 0.5 + 0.34 * (b - 0.5)) * lanes, from = r + (0.5 - u) * reach * cell;
	vec2 way = vec2(sin(mid), cos(mid)), middle = STRUNG_FROM + way * from;
	if (c > share * blow * mix(0.16, 1.0, Gathered(middle)) * Thick(middle) * smoothstep(FOOT.x, 2.0 * FOOT.y, middle.y)) return;
	// The blade takes what hangs into its arc.
	if (Wiped(p).x < 50.0) return;
	// It wanders, least at its head.
	float strays = lanes * r * (mix(0.10, 0.20, h) * (Smooth(vec2(u * 1.7 * waves + 31.0 * g, c * 900.0), seed) - 0.5) + mix(0.04, 0.08, g) * (Smooth(vec2(u * 7.0 * waves + 17.0 * h, c * 700.0), seed) - 0.5));
	strays += BOWS * lanes * r * (h - 0.5) * (1.0 - u) * (1.0 - u);
	vec2 across = vec2(way.y, -way.x);
	float side = ((turned - mid) * r - strays) * length(AsSeen(across)), stands = length(AsSeen(way));
	float tall = reach * cell * stands, full = min(wide * mix(HEAD.x, HEAD.y, f * f * f), min(0.24 * tall, 0.30 * lanes * r * length(AsSeen(across))));
	float big = full * smoothstep(0.0, 0.25, life), half_;
	side += big * mix(0.06, 0.15, h) * sin(u * tall / full * 0.9 * waves + 40.0 * g) * smoothstep(1.0, 0.6, u);
	if (f < 0.12 || fract(f * 7.0) < 0.72) {
		// One piece: the head pulls a neck behind it that swells and thins.
		float under = (1.0 - u) * tall - big, neck = mix(0.50, 0.92, u) * (0.40 + 1.20 * Smooth(vec2(u * tall / 0.0052, c * 500.0), seed + 1.0));
		half_ = max(under > 0.0 ? big * neck * sqrt(clamp(u * tall / (0.7 * full), 0.0, 1.0)) : 0.0, sqrt(max(big * big - under * under, 0.0)));
	} else {
		// Three or four beads that have just let go of each other, none like the next.
		float many = d < 0.6 ? 3.0 : 4.0, at = u * many, bead = floor(at), own_ = Hash(vec3(bead, c * 4096.0, seed + 2.0)), size = big * (0.35 + 1.05 * own_ * own_);
		side += size * 1.1 * (Hash(vec3(bead, c * 4096.0, seed + 5.0)) - 0.5);
		float off = (at - bead - 0.5 - 0.44 * (Hash(vec3(bead, c * 4096.0, seed + 3.0)) - 0.5)) * tall / many, long_ = min(size * (1.0 + 1.3 * Hash(vec3(bead, c * 4096.0, seed + 4.0))), 0.27 * tall / many);
		half_ = size * sqrt(max(1.0 - off * off / (long_ * long_), 0.0));
	}
	half_ *= 1.0 + mix(0.08, 0.22, g) * sin(u * tall / full * mix(1.1, 1.9, h) + 30.0 * g + (side > 0.0 ? 0.8 + 2.4 * h : 0.0));
	float blurs = 0.5 * soft * pixel, cover = (1.0 - smoothstep(half_ - blurs, half_ + blurs, abs(side))) * smoothstep(LEAST.x, LEAST.y, half_ / pixel);
	if (cover > string_.x) {
		string_ = vec3(cover, clamp(side / max(half_, 1e-5), -1.0, 1.0), half_ / pixel);
		along_ = way;
	}
}

// What a string shows, over what stands `behind` it.
vec3 Strung(vec3 behind, vec2 p, float pixel) {
	vec2 across = vec2(along_.y, -along_.x);
	float s = string_.y, half_ = string_.z * pixel, up = across.y < 0.0 ? -s : s;
	vec3 seen = vec3(0.0);
	for (int k = 0; k < 4; ++k) {
		vec3 at = SeenAt(p - across * half_ * (s * TURNS + (k % 2 == 0 ? -0.6 : 0.6)) + along_ * half_ * (float(k) - 1.5));
		seen += 0.25 * (Depth(at.xy) > at.z + 0.12 ? Colour(at.xy).rgb : behind);
	}
	vec3 grey = vec3(0.2126, 0.7152, 0.0722);
	float view = dot(behind, grey), sky = smoothstep(LIGHT_VIEW.x, LIGHT_VIEW.y, view), shade = smoothstep(-0.10, 0.90, up), edge = smoothstep(0.35, 0.90, abs(s)) * smoothstep(1.5, 4.0, string_.z);
	seen = mix(seen, behind, 0.25) * (1.0 - WOOD_RIM * max(shade * shade, 0.5 * edge));
	seen *= max(1.0, DARKEST * view / max(dot(seen, grey), 1e-5));
	seen = mix(seen, behind * (1.0 - max(max(SKY_MIDDLE, STRING_RIM * mix(0.76, 0.94, smoothstep(1.5, 5.0, string_.z)) * shade), 0.55 * edge)), sky);
	return seen * min(1.0, LIGHTEST * view / max(dot(seen, grey), 1e-5));
}

// What a drop shows: the view behind it upside down, so the cloud lies as a bright edge in its foot and the dark wood and
// road in its crown. Most of it is nearly clear and only bends the view. One too small to show that is a clear
// dot with a little of the light from `above` it. White, many of them read as scratches. `sky` is 1 where the light sky stands behind.
vec3 Bead(vec3 seen, vec3 behind, vec3 above, Drop drop, float pixels, float sky) {
	vec3 light = max(mix(above, SKY, 0.27), behind * 1.15);
	vec2 d = drop.Local;
	float foot = smoothstep(0.35, -0.85, d.y + 0.15 * d.x);
	vec3 body = mix(mix(behind, seen, 0.88), light * 1.05, foot * GLINT * (0.22 + 0.33 * drop.Shine));
	body *= 1.0 - 0.22 * smoothstep(-0.2, 0.8, d.y);
	vec3 dot_ = mix(behind * 0.9, light * 0.8, 0.10 + GLINT * 0.30 * drop.Shine);
	// A large one has the rims of a lens: the dark of the wood over it, the cloud under it.
	float rim = smoothstep(0.45, 0.95, length(d)) * smoothstep(LENS, 1.6 * LENS, pixels);
	body = mix(body, body * 0.55, rim * smoothstep(0.0, 0.7, d.y));
	body = mix(body, light * 1.1, 0.7 * rim * smoothstep(0.0, -0.7, d.y));
	// Its edge is dark, least where the cloud reaches round its foot, and on its skin sits one small bright point.
	body *= 1.0 - RING * smoothstep(0.50, 0.95, length(d)) * mix(1.0, 0.35, foot) * smoothstep(2.0, 4.5, pixels);
	vec2 spark = d - vec2(0.30 * drop.Shine - 0.35, 0.36);
	float wide = max(0.13, 0.8 / max(pixels, 1.0));
	body += SKY * SPARK * (0.3 + 0.7 * drop.Shine) * exp(-dot(spark, spark) / (wide * wide)) * smoothstep(4.0, 8.0, pixels);
	body = mix(dot_, body, smoothstep(0.9, 2.6, pixels));
	if (sky <= 0.0) return body;
	float ring = smoothstep(0.15, 0.75, length(d)) * mix(0.32, 1.0, smoothstep(-0.7, 0.6, d.y));
	float dark = mix(SKY_SMALL * mix(0.7, 1.0, smoothstep(-0.6, 0.4, d.y)), mix(SKY_MIDDLE, SKY_RIM * mix(mix(FAINT.x, FAINT.y, drop.Shine), 1.0, smoothstep(WHOLE.x, WHOLE.y, pixels)), ring), smoothstep(1.8, 4.0, pixels));
	return mix(body, behind * (1.0 - dark), sky);
}

// How much of its time a pixel sees a band from `low` to `high`, metres aside of it, that travels `swing` meanwhile.
float Passing(float low, float high, float swing) {
	return clamp(high / swing + 0.5, 0.0, 1.0) - clamp(low / swing + 0.5, 0.0, 1.0);
}

const float BESIDE = 0.044; // metres the arm's hinge stands aside of the blade's line
// The arm and its blade outside the glass: their light, already dimmed by alpha, and in alpha how much they cover. The
// cockpit's own wiper is a thin mesh in the small scene, where a swinging edge breaks into steps, so the seat has this one.
// Each piece is a long box over the same line. A ray crosses that line once, and the box's height above the glass shifts
// what the ray sees of it aside, so its outline and its smear are both exact.
vec4 Wiper(vec3 ray, float pixel) {
	float phase = 6.2831853 * clock / PERIOD, angle = PARK + SWEEP * (0.5 - 0.5 * cos(phase));
	vec2 along = vec2(cos(angle), sin(angle)), across = vec2(-along.y, along.x);
	// The plane of the rubber's lip, from the shaft to the tip on the bowed glass.
	float lift = Bowed(PIVOT + along * OUTER).y / OUTER;
	vec2 from = eye.xy - PIVOT;
	float reach = (lift * dot(from, along) - 0.005 - eye.z) / min(ray.z - lift * dot(ray.xy, along), -1e-3);
	vec2 q = from + ray.xy * reach;
	float x = dot(q, along), side = dot(q, across);
	if (x < 0.0 || x > OUTER + 0.05 || abs(side) > 0.12) return vec4(0.0);
	float leans = dot(ray.xy, across) / min(ray.z, -1e-3), slides = dot(ray.xy, along) / min(ray.z, -1e-3);
	float pace = SWEEP * 0.5 * sin(phase) * 6.2831853 / PERIOD * OPEN * x;
	// The smear stays about as wide as a piece, so that its middle is hardly seen through.
	// Its wet edge is two pixels wide.
	float still = BLUNT * pixel * sqrt(1.0 + leans * leans), edge = 2.0 * pixel * sqrt(1.0 + leans * leans), end = BLUNT * pixel * sqrt(1.0 + slides * slides);
	// How much of the sky the upper edge of the pieces and the side that shows hold: most when they lie, none when they
	// stand upright.
	float rises = dot(across, normalize(CAR_UP.xy)), level = rises * rises, sky = sign(leans) * rises > 0.0 ? level : 0.0;
	float wet = 0.6 + 0.8 * Smooth(vec2(x * 70.0, 3.0), 61.0);

	// The arm stands beside the blade: a cast root that leaves the shaft aslant, a hinge with two cheeks, and a pressed arm that
	// comes back to the joint which holds the blade by its middle. Daylight shows between the two.
	float middle = 0.5 * (INNER + OUTER), at = x - 0.026 * slides;
	float beside = BESIDE * (at < 0.105 ? max(at, 0.0) / 0.105 : smoothstep(middle + 0.030, 0.105, at) * 0.35 + 0.65 * clamp((middle - at) / (middle - 0.105), 0.0, 1.0));
	float hinge = smoothstep(0.021, 0.018, abs(at - 0.110)), root = smoothstep(0.125, 0.095, at), joint = smoothstep(0.020, 0.016, abs(at - middle));
	float wide = max(mix(mix(0.0088, 0.0056, at / middle), mix(0.0135, 0.0098, clamp(at / 0.105, 0.0, 1.0)), root) + 0.0026 * hinge, 0.0082 * joint);
	vec2 shift = HUGS * vec2(mix(0.035, 0.027, at / middle), mix(mix(0.030, 0.0225, at / middle), 0.013, joint)) * leans - beside;
	float low = min(shift.x, shift.y) - wide, high = max(shift.x, shift.y) + wide;
	float swing = max(min(abs(pace), THIN * (high - low)), still);
	float ends = clamp((middle + 0.018 - at) / end + 0.5, 0.0, 1.0), arm = Passing(side - high, side - low, swing) * ends;
	float rim = (rises > 0.0 ? Passing(side - high, side - high + edge, swing) : Passing(side - low - edge, side - low, swing)) * ends;
	vec3 light = SKY * ((0.016 + 0.012 * sky + WET_BLACK * (0.010 + 0.03 * sky)) * arm + 0.16 * level * wet * rim);

	// The blade: the rubber's lip, its side, and over it the carrier, bent, with a claw at each quarter.
	// How high above the lip the ray meets that side says how far along the blade it does so.
	float met = x - (abs(leans) > 0.02 ? clamp(side / leans, 0.0, 0.016) : 0.0) * slides;
	float share = clamp((met - INNER) / (OUTER - INNER), 0.0, 1.0), claw = min(min(abs(share - 0.08), abs(share - 0.29)), min(abs(share - 0.71), abs(share - 0.92)));
	float bend = 0.0080 + 0.004 * sin(3.1415927 * share) + 0.0022 * smoothstep(0.012, 0.008, claw);
	float half_ = 0.0028;
	ends = clamp((met - INNER) / end + 0.5, 0.0, 1.0) * clamp((OUTER - met) / end + 0.5, 0.0, 1.0);
	low = min(bend * leans, 0.0) - half_;
	high = max(bend * leans, 0.0) + half_;
	swing = max(min(abs(pace), THIN * (high - low)), still);
	float lip = Passing(side - half_, side + half_, swing) * ends, whole = Passing(side - high, side - low, swing) * ends;
	float rubber = Passing(side - max(0.006 * leans, 0.0) - half_, side - min(0.006 * leans, 0.0) + half_, swing) * ends;
	rim = (rises > 0.0 ? Passing(side - high, side - high + edge, swing) : Passing(side - low - edge, side - low, swing)) * ends;
	// Black rubber and black steel. Only the wet upper edge mirrors the cloud, most towards the tip.
	vec3 blade = SKY * (0.012 * (1.0 + WET_BLACK) * lip + 0.015 * (1.0 + WET_BLACK) * (rubber - lip) + (0.022 + 0.022 * sky + WET_BLACK * (0.012 + 0.07 * sky)) * (whole - rubber) + 0.36 * level * wet * mix(0.4, 1.0, share) * rim);
	return vec4(blade + light * (1.0 - whole), whole + arm * (1.0 - whole));
}

// The water on a side window, seen from inside. Nothing wipes it; the wind takes it to the back.
vec4 Side(PassInput i, vec3 ray) {
	vec3 from = eye - CAR_ORIGIN;
	from = vec3(dot(from, CAR_RIGHT), dot(from, CAR_UP), dot(from, CAR_BACK));
	vec3 way = vec3(dot(ray, CAR_RIGHT), dot(ray, CAR_UP), dot(ray, CAR_BACK));
	float hand = way.x < 0.0 ? -1.0 : 1.0;
	float reach = (0.757 - 0.25 * (from.y - 0.93) - hand * from.x) / (hand * way.x + 0.25 * way.y);
	if (reach < 0.05 || reach > 6.0 || i.Depth < reach - 0.03) return vec4(0.0);
	vec2 p = (from + way * reach).zy;
	float inside = InsideSide(p);
	if (inside <= 0.0) return vec4(0.0);
	pane = 1.0;
	p.x += 7.0 * hand;
	Slant(way.zyx);
	float pixel = reach / lighting.View.y;
	Drop drop = Drop(vec2(0.0), 0.0, 0.0, 0.0);
	Sitting(drop, p, 0.0125, 0.0007, 0.0024, 0.55 * rain, 13.0, pixel);
	Sitting(drop, p, 0.026, 0.0016, 0.0050, 0.45 * rain, 29.0, pixel);
	vec3 light = Colour(i.UV).rgb;
	if (drop.Cover > 0.0) {
		vec2 at = clamp(i.UV + drop.Local * vec2(-0.05, 0.07), vec2(0.002), vec2(0.998));
		vec3 seen = Depth(at) > reach ? Colour(at).rgb : light;
		light = mix(light, Bead(seen, light, seen, drop, drop.Size / pixel, 0.0), drop.Cover * 0.95);
	}
	light = mix(light, SKY * 0.55, mist * 0.4 * smoothstep(0.12, 0.0, inside) * (1.0 - 0.8 * drop.Cover));
	return vec4(light, smoothstep(0.0, 0.004, inside));
}

vec4 Pass(PassInput i) {
	vec2 flat_ = vec2(i.UV.x - 0.5, 0.5 - i.UV.y) * lighting.Target.xy / lighting.View.y;
	vec3 ray = Turned(vec3(flat_, -1.0));
	float reach = -eye.z / min(ray.z, -1e-3);
	vec2 p = eye.xy + ray.xy * reach;
	// A ray that meets the flat sheet far from the opening would be led astray.
	bool near_ = ray.z < -1e-3 && abs(p.x) < 1.0 && abs(p.y - 0.5 * TALL) < 0.8 * TALL;
	// Twice on from the flat sheet to the bowed one.
	for (int turn_ = 0; turn_ < 2; ++turn_) {
		reach = (Bowed(p).y - eye.z) / min(ray.z, -1e-3);
		p = eye.xy + ray.xy * reach;
	}
	float inside = near_ ? Inside(p) : -1.0;
	if (inside <= 0.0) return Side(i, ray);
	if (i.Depth < reach - 0.03) return vec4(0.0);
	Slant(ray);
	float pixel = reach / lighting.View.y;

	vec2 wiped = Wiped(p);
	// The lens looks at the road: the nearer to the rim of the picture, the softer the water on the glass, and it does not stand off the lens
	// everywhere alike.
	soft = mix(FOCUS.x, FOCUS.y, smoothstep(0.25, 1.0, length((i.UV - vec2(0.5, 0.36)) * vec2(1.75, 1.5)))) + UNEVEN * smoothstep(0.45, 0.75, Smooth(p * 5.0, 173.0));
	float dry = wiped.x < 50.0 ? exp(-wiped.x * 1.6) : 0.0;
	Drop drop = Drop(vec2(0.0), 0.0, 0.0, 0.0);
	vec2 film = vec2(0.0);
	Sitting(drop, p, 0.0064 * LARGE, 0.0005 * LARGE, 0.0025 * LARGE, 0.42 * rain, 7.0, pixel);
	Sitting(drop, p, 0.0098 * LARGE, 0.0006 * LARGE, 0.0044 * LARGE, 0.24 * rain, 11.0, pixel);
	Creeping(drop, p, 0.0125 * LARGE, 0.021 * LARGE, 0.0008 * LARGE, 0.0052 * LARGE, 0.21 * rain, 0.055, 23.0, pixel);
	Creeping(drop, p, 0.036 * LARGE, 0.062 * LARGE, 0.0024 * LARGE, 0.0070 * LARGE, 0.30 * rain, 0.10, 37.0, pixel);
	Strings(p, 0.030, 0.078, 1.0, STRUNG, 41.0, pixel);
	Strings(p, 0.019, 0.047, 0.62, STRUNG, 43.0, pixel);
	Blown(drop, p, 0.040, 0.072, 0.0036, BLOWN * rain, 47.0, pixel);
	Blown(drop, p, 0.026, 0.040, 0.0022, BLOWN * rain, 49.0, pixel);
	Running(drop, p, 1.0 - blow, 0.034, 0.0046, 53.0, pixel);

	// What the blade leaves: a film dragged along its way, thick and thin by turns, that dries within a second, and a
	// wall of beads at its far end.
	vec2 q = p - PIVOT;
	float r = length(q), angle = atan(q.y, q.x) - PARK, smear = 0.0, veil = 0.0;
	if (wiped.x < 50.0) {
		float worn = smoothstep(0.35, 0.75, Smooth(p * 7.0 + wiped.y * 3.0, 5.0));
		// Patches hardly longer along the arc than across it: fine rings lie level above the pivot and cut the view into lines.
		vec2 lie = vec2(r * 26.0, angle * 11.0 + wiped.y * 17.0);
		float broad = Smooth(lie, 71.0), patches = 0.62 * broad + 0.38 * Smooth(lie * vec2(2.3, 2.9) + 7.0, 77.0);
		smear = smoothstep(0.35, 0.80, patches) * (0.45 + 0.55 * worn) * dry * dry;
		film += q / r * (broad - 0.5) * DRAG * dry * dry * (0.3 + 0.7 * worn);
		film += vec2(Smooth(p * 130.0, 81.0) - 0.5, Smooth(p * 130.0, 83.0) - 0.5) * 0.002 * exp(-wiped.x * 5.0);
	}
	float ridge = 0.0, before = (SWEEP - angle) * r;
	if (wiped.x < 50.0 && before < 0.03) {
		float since = fract(clock / PERIOD - 0.5) * PERIOD, at = LEFT + 0.004 * (Smooth(vec2(r * 21.0, wiped.y), 141.0) - 0.5);
		float wide = LINE * (0.3 + 1.4 * Smooth(vec2(r * 47.0, wiped.y), 143.0));
		ridge = LEFT_COVER * (1.0 - smoothstep(0.3 * wide, wide + soft * pixel, abs(before - at))) * smoothstep(0.20, 0.45, Smooth(vec2(r * 26.0, wiped.y), 147.0)) * exp(-1.1 * since);
	}
	float rimmed = 0.0, lit = 0.0;
	if (abs(r - OUTER) < 0.02 && angle > 0.0 && angle < SWEEP) {
		float along = angle * OUTER, lies = OUTER + RIM_WANDERS * (Smooth(vec2(along * 23.0, 3.0), 151.0) + 0.4 * Smooth(vec2(along * 90.0, floor(clock / 2.6)), 153.0) - 0.7);
		float swells = 0.70 * Smooth(vec2(along * 230.0, 5.0), 157.0) + 0.30 * Smooth(vec2(along * 71.0, 9.0), 163.0), full = smoothstep(0.52, 0.82, swells);
		float wide = RIM * (0.2 + 1.3 * full), whole = smoothstep(0.0, 0.25, full) * smoothstep(0.42, 0.56, Smooth(vec2(along * 19.0, floor(clock / 3.9)), 159.0));
		rimmed = RIM_COVER * whole * (1.0 - smoothstep(0.4 * wide, wide + 0.8 * soft * pixel, abs(r - lies))) * min(wide / pixel, 1.0) * rain;
		lit = clamp(0.5 - 0.5 * (r - lies) / max(wide, pixel), 0.0, 1.0);
	}
	// Specks lie in the same patches as the drops.
	float specks = (wiped.x > 50.0 ? SPECKS.x : SPECKS.y) * 1.6 * Gathered(p) * rain;
	Specks(p, wiped, 0.0037, 0.0010, min(specks, 0.62), 131.0, pixel);
	Specks(p, wiped, 0.0075, 0.0020, min(0.8 * specks, 0.55), 137.0, pixel);
	Pushed(drop, p, r, pixel);
	if (angle > -0.03 && angle < SWEEP + 0.03) {
		float wall = (r - OUTER - 0.004 + 0.003 * sin(angle * 31.0));
		float along = angle * OUTER / 0.014, cell = floor(along);
		float own = Hash(vec3(cell, floor(clock / 3.1 + Hash(vec3(cell, 8.0, 8.0))), 9.0));
		if (own < 0.62) {
			vec2 way = vec2(cos(angle + PARK), sin(angle + PARK));
			float aside = Hash(vec3(cell, 5.0, 12.0)), out_ = Hash(vec3(cell, 6.0, 12.0));
			Keep(drop, way * (wall - 0.009 * out_) + vec2(-way.y, way.x) * (along - cell - 0.3 - 0.4 * aside) * 0.014, 0.0010 + 0.0042 * own * own, 1.1 + 0.3 * blow, Drive(p), aside * out_, pixel);
		}
	}
	// Unwiped glass holds a thin skin of water, in places drawn into streaks that tear what stands behind them.
	if (wiped.x > 50.0) {
		vec2 out_ = normalize(p + vec2(0.0, 1.1));
		float lines = Smooth(vec2(atan(out_.x, out_.y) * 120.0, p.y * 19.0), 91.0) - 0.5;
		float torn = smoothstep(0.42, 0.75, Smooth(p * 8.0, 95.0));
		film += vec2(out_.y, -out_.x) * lines * (0.0015 + 0.0045 * torn) * rain;
		// Where the blade never comes, fine water dims the view. It ends in a soft edge along the wiper's arc.
		float beyond = max(max(r - OUTER, INNER - r), r * max(-angle, angle - SWEEP));
		veil = (0.006 + 0.030 * torn) * smoothstep(0.0, 0.10, beyond) * rain;
	}

	// What stands behind the glass.
	vec3 light = Colour(i.UV).rgb;
	float bent = dot(film, film);
	if (bent > 1e-9) {
		vec3 at = SeenAt(p + film);
		if (Depth(at.xy) > at.z + 0.12) light = Colour(at.xy).rgb;
	}
	// The film is milky where it is thick.
	light = mix(light, SKY * 0.7, MILK * smear + veil);
	light = mix(light, 0.55 * light + 0.10 * SKY, ridge);
	// Such a ridge is a lens as a drop is: the sky in its foot, the wood in its crown.
	light = mix(light, mix(0.50 * light, 0.75 * light + 0.16 * SKY, lit), rimmed);

	light = mix(light, RUN_CLEAR * light, run_.x);
	light = mix(light, max(light, SKY * RUN_EDGE), 0.6 * run_.x * run_.y);

	if (string_.x > 0.0) {
		// Told over a small neighbourhood: by the pixel alone a string would break up in the gaps between the leaves.
		float view = dot(light, vec3(0.2126, 0.7152, 0.0722));
		for (int k = 0; k < 6; ++k) {
			float turn_ = 1.0472 * float(k);
			view += dot(Colour(clamp(i.UV + vec2(cos(turn_), sin(turn_)) * (k % 2 == 0 ? 0.010 : 0.020) * vec2(lighting.Target.y * lighting.Target.z, 1.0), 0.001, 0.999)).rgb, vec3(0.2126, 0.7152, 0.0722));
		}
		string_.x *= smoothstep(WOODS.x, WOODS.y, view / 7.0);
		light = mix(light, Strung(light, p, pixel), string_.x);
		drop.Cover *= 1.0 - string_.x;
		thin *= 1.0 - string_.x;
	}
	if (drop.Cover > 0.0 || thin > 0.0) {
		vec2 d = drop.Local;
		float wide = max(drop.Size, 1e-5) / pixel;
		// Read once for the whole drop: read for each of its pixels, the wood behind would show in it as stripes.
		vec2 middle = p - d * drop.Size;
		float rim = clamp(dot(d, d), 0.0, 1.0);
		// A drop is a strong lens: it shows the whole view outside, small and upside down.
		vec2 target = mix(middle, vec2(0.0, 0.5 * TALL), 0.35) - d * vec2(0.34, 0.30) * (0.5 + 0.5 * rim);
		target = vec2(clamp(target.x, -HALF_TOP + 0.05, HALF_TOP - 0.05), clamp(target.y, 0.10, TALL - 0.05));
		// Its foot shows what stands higher up in the view.
		vec3 at, above = vec3(0.0), own = SeenAt(middle);
		// Read in four places far apart: a gap between two trees that passes one of them must not make all drops flash for a picture.
		for (int k = 0; k < 4; ++k) {
			at = SeenAt(vec2(clamp(middle.x * 0.9 + 0.17 * (float(k) - 1.5), 0.05 - HALF_TOP, HALF_TOP - 0.05), min(middle.y + (k % 2 == 0 ? 0.22 : 0.13), TALL - 0.05)));
			// High on the glass that place lies outside the picture, where all drops would read one and the same border pixel and flash
			// together. Such a one reads a little above itself.
			if (Outside(at.xy)) at.xy = clamp(own.xy + vec2(0.05 * (float(k) - 1.5), k % 2 == 0 ? -0.15 : -0.08), vec2(0.03, 0.03 + 0.015 * float(k)), vec2(0.97));
			above += 0.25 * (Depth(at.xy) > at.z + 0.12 ? Colour(at.xy).rgb : light);
		}
		// Some of it is a steady grey, and some drops catch far more than others.
		above = mix(above, OVERHEAD * (CATCHES.x + CATCHES.y * drop.Shine), STEADY);
		// Out of focus the picture in a small drop runs together: the sky in its foot, the road in its crown.
		at = SeenAt(vec2(middle.x * 0.8, 0.11));
		if (Outside(at.xy)) at.x = clamp(own.x, 0.03, 0.97);
		vec3 road = Depth(at.xy) > at.z + 0.12 ? Colour(at.xy).rgb : light * 0.4;
		// Thin water holds the sky's light and the road's: pale before the wood and dull before the sky.
		float view = dot(light, vec3(0.2126, 0.7152, 0.0722));
		float shows = mix(BEFORE_BLACK, 1.0, smoothstep(DARK_VIEW.x, DARK_VIEW.y, view)) * mix(1.0, BEFORE_SKY, smoothstep(LIGHT_VIEW.x, LIGHT_VIEW.y, view));
		light = mix(light, mix(mix(road, above, 0.6), SKY * 0.55, 0.22), THIN_LIGHT * thin * shows);
		vec3 plain = mix(mix(road, 0.85 * light, SEE_THROUGH * (1.0 - smoothstep(LIGHT_VIEW.x, LIGHT_VIEW.y, view))), above, smoothstep(0.30, -0.85, d.y)), seen = plain;
		float blurred = min(1.6 * INNER_SOFT / max(wide, 1.0), 1.0);
		if (blurred < 1.0 && drop.Cover > 0.0) {
			// The view is some hundred times smaller in there, so one read would be a grain and no picture.
			vec2 step_ = vec2(0.34, 0.30) * min(0.6 * INNER_SOFT / wide, 0.5) * 0.4;
			seen = vec3(0.0);
			for (int k = 0; k < 4; ++k) {
				at = SeenAt(target + step_ * vec2(k < 2 ? -1.0 : 1.0, k % 3 == 0 ? -0.7 : 0.7));
				seen += (Depth(at.xy) > at.z + 0.12 ? Colour(at.xy).rgb : plain) * 0.25;
			}
			seen = mix(seen, plain, blurred);
		}
		light = mix(light, Bead(seen, light, above, drop, wide, smoothstep(LIGHT_VIEW.x, LIGHT_VIEW.y, view)), drop.Cover * 0.97);
	}
	// The blade is behind the glass, but close to it: no drop on its way outlives it.
	vec4 wiper = Wiper(ray, pixel);
	light = light * (1.0 - wiper.a) + wiper.rgb;

	// Breath on the glass, thickest in the corners.
	float corner = smoothstep(0.17, 0.0, inside + 0.05 * Smooth(p * 14.0, 97.0)) * smoothstep(0.2, 0.65, abs(p.x));
	light = mix(light, SKY * 0.55, mist * (0.05 + 0.6 * corner) * (1.0 - 0.8 * drop.Cover));
	return vec4(light, smoothstep(0.0, 0.004, inside));
}
]]
