--!strict
-- How the cabin is lit and what its materials are.
--
-- A cabin is dark because light comes in at the windows alone. No probe or ambient term of the engine knows that, so
-- this shader does its own light, in the car's frame: each window is a bright shape, its light on a point is worked
-- out exactly from its edges, and a shiny thing mirrors the windows with the sky and the wood in them. The result is
-- the same in every rendering profile and costs no shadow map and no ray.

local Shape = require(script.Parent.Parent.RallyBody.Shape)

local Shaders = {}

-- Each of these can be taken out alone, with 0.
local MENDS = string.format(
	"const float SKYLIGHT = %.2f, RIM = %.2f, SILL = %.2f, FINER = %.2f, FRINGE = %.2f;\n"
		.. "const float DUST = %.2f, MARKS = %.2f, UNEVEN = %.2f, LABEL = %.2f, GRIME = %.2f, SCUFFS = %.2f;\n"
		.. "const float SPILL = %.2f, HANDLED = %.2f, UNDER = %.2f, SEWN = %.2f, LEGEND = %.3f;\n",
	0.48, -- how much more of the sky falls on what lies open to the glass: the dash's top, gloves, wheel and shoulder
	1, -- the wheel's rim has one soft line of light instead of pale patches
	1, -- the shade where the dash meets the glass is drawn in one line, as the baked one is as coarse as the mesh and looks scalloped
	1, -- finer grain in the dash's hide
	1, -- no light at the outline of gloves and sleeves
	1, -- dust on the dash before the glass, with two bows where a sleeve went through it
	0.70, -- smears, finger marks and scratches on the dash's roll
	0.15, -- how far the light on the dash is broken into brighter and darker places
	1, -- a worn paper label on the dash's face
	1, -- dirt and creases in gloves and sleeves
	1, -- rubs, scratches and dried drops on the helmet
	1, -- more light of the windows on what lies right beside them, spent a hand's breadth further in
	1, -- where arms, fingers and dust have been: the door's cap, the switches, corners and vents
	1, -- the little light of the door's window that gets down to the pedals
	1, -- weave, seams and dents of the bars' padding, creases of their tape and the nap of the rim
	0.055 -- how bright the legends of the switches shine
)

-- The order is that of `Cabin` in the shader.
Shaders.Materials = {
	Grain = 0, -- black grained plastic
	Tube = 1, -- painted steel
	Foam = 2,
	Cloth = 3, -- the driver's overall
	Glove = 4,
	Helmet = 5,
	Visor = 6,
	Rim = 7, -- suede round the wheel's rim
	Plate = 8, -- black anodised aluminium with bright edges
	Metal = 9,
	Button = 10, -- its free number is the hue: 0 red, 1 blue, 2 black, 3 grey
	Brass = 11,
	Lining = 12, -- the dark felt of the roof
	Paint = 13, -- the car's own colour inside the doors
	Lamp = 14, -- glows green while its free number is over 0.5
	Print = 15, -- letters out of the sheet; its free number is how light they are
	Tape = 16,
	Webbing = 17, -- red harness
	Rubber = 18,
	Shell = 19, -- the seat's woven black shell
	Seal = 20, -- the rubber round the windscreen
	Trim = 21, -- a pale worn edge
	Gap = 22, -- the inside of a slot
	Plastic = 23, -- smooth black
	Pillar = 24, -- dark painted sheet
	Key = 25, -- a soft button
	Knob = 26,
	Fuse = 27, -- its free number picks one of four colours
	Floor = 28,
	Pad = 29, -- the seat's cloth
	Cable = 30,
	Screen = 31, -- the display
	Collar = 32,
	Wiper = 33,
	Dash = 34, -- the dark cloth over the dash
	Slat = 35, -- of an air vent
	Figures = 36, -- what the display shows, on a pane before it
	Strip = 37, -- grey cloth tape, brighter where its free number is 2, or a strap where it is 1
}

-- The clear glass as the body has it, less the black band round it, and where the side windows begin at their lower
-- and upper edges.
local OUTLINE = string.format(
	"const vec3 FOOT = vec3(%.3f, %.3f, %.3f), HEAD = vec3(%.3f, %.3f, %.3f);\nconst vec2 PILLAR = vec2(%.3f, %.3f);",
	Shape.ScreenHalfFoot - 0.010,
	Shape.ScreenFoot.y + 0.005,
	Shape.ScreenFoot.z,
	Shape.ScreenHalfHead - 0.020,
	Shape.ScreenHead.y - 0.025,
	Shape.ScreenHead.z - 0.040,
	Shape.Pillar(0.94) + 0.07,
	Shape.Pillar(1.27) + 0.10
)

local CABIN_VALUES = [[
// Where the part stands in the car.
#pragma parameter vec3 carAt = 0, 0, 0
#pragma parameter float travel = 0
#pragma parameter float gear = 1
#pragma parameter float day = 1
#pragma parameter float revs = 0.2
#pragma parameter float kmh = 88
#pragma parameter float turns = 52
// How far the sky's reflection in the display has moved with the car's heading and lean, in widths of the display.
#pragma parameter float glide = 0
#pragma parameter float gap = 1
// Whether each hand holds the wheel, 1 or 0, and the light that they leave it.
#pragma parameter float holdRight = 0
#pragma parameter float holdLeft = 0
#pragma texture letters
#pragma texture hold
]]

local LIGHT = [[

// The film (EXPOSURE in RallyWeather/Film.luau) opens the lens for the wood outside. The cabin is lit for a film of 1, so all
// that shines here is divided by it. Change both together.
const float FILM = 1.5;
// A camera set for that sky shows the inside of a car nearly black. DARK is the share of the windows' light that is left for
// it, GLEAM the share of what shiny things mirror; what shines by itself keeps all.
const float DARK = 0.46, GLEAM = 0.62;
// How much of the low sky before the car the dash's hide throws at the eye where it is seen flat.
const float SHEEN = 2.2;
// How bright the dusty edges of bars and sills stand against the dark.
const float EDGE = 0.22;
const vec3 sky = vec3(1.0, 1.04, 1.08);
const float fill = 0.0030;

float Hash(vec3 p) {
	p = fract(p * 0.1031);
	p += dot(p, p.zyx + 31.32);
	return fract((p.x + p.y) * p.z);
}
float Noise(vec3 p) {
	vec3 c = floor(p), f = p - c;
	f = f * f * (3.0 - 2.0 * f);
	vec4 a = vec4(Hash(c), Hash(c + vec3(1, 0, 0)), Hash(c + vec3(0, 1, 0)), Hash(c + vec3(1, 1, 0)));
	vec4 b = vec4(Hash(c + vec3(0, 0, 1)), Hash(c + vec3(1, 0, 1)), Hash(c + vec3(0, 1, 1)), Hash(c + vec3(1, 1, 1)));
	vec4 z = mix(a, b, f.z);
	vec2 y = mix(z.xy, z.zw, f.y);
	return mix(y.x, y.y, f.x);
}
vec3 TurnBack(vec4 q, vec3 v) {
	vec3 t = 2.0 * cross(-q.xyz, v);
	return v + q.w * t + cross(-q.xyz, t);
}

// The windows, in the car's frame. The windscreen leans, so it is given by its foot and its head.
]] .. OUTLINE .. [[
// The dash hides the foot of the windscreen from everything below and before its crest.
const vec2 CREST = vec2(0.911, -0.63);

vec3 Edge(vec3 a, vec3 b) {
	float x = clamp(dot(a, b), -0.9999, 0.9999);
	return cross(a, b) * (acos(x) / sqrt(1.0 - x * x));
}
// What share of the light a white room would give comes from this four-sided window.
float Window(vec3 p, vec3 n, vec3 a, vec3 b, vec3 c, vec3 d) {
	a = normalize(a - p); b = normalize(b - p); c = normalize(c - p); d = normalize(d - p);
	vec3 f = (Edge(a, b) + Edge(b, c) + Edge(c, d) + Edge(d, a)) / 6.2831853;
	if (dot(f, a + b + c + d) < 0.0) f = -f;
	float size = length(f);
	float slope = dot(f, n) / max(size, 1e-5);
	return size * max((size * size + slope) / (size + 1.0), 0.0);
}
// How far up the windscreen the crest of the dash hides it from `p`, 0 at its foot to 1 at its head.
float Hidden(vec3 p) {
	if (p.z < CREST.y) return 0.0;
	vec2 way = CREST - p.yz;
	vec2 pane = HEAD.yz - FOOT.yz, gap = FOOT.yz - p.yz;
	float turn = way.x * pane.y - way.y * pane.x;
	turn = abs(turn) < 1e-5 ? 1e-5 : turn;
	// The line over the crest leads away from the glass: all of it is seen from above, none from below.
	if ((gap.x * pane.y - gap.y * pane.x) / turn < 0.0) return way.x < 0.0 ? 0.0 : 1.0;
	return clamp((gap.x * way.y - gap.y * way.x) / turn, 0.0, 1.0);
}
// Metres behind the windscreen's plane; the wiper is on the other side.
float Behind(vec3 p) {
	vec2 lean = normalize(HEAD.yz - FOOT.yz);
	return dot(p.yz - FOOT.yz, vec2(-lean.y, lean.x));
}
const float WINDOWS = 1.5, SIDES = 0.55;
// `seen` is what the bake found: how much of the light of the windscreen, the left and the right window gets past
// everything between, and how open the place lies to its own surroundings.
vec3 Lit(vec3 p, vec3 n, vec4 seen) {
	float from = Hidden(p);
	vec3 low = mix(FOOT, HEAD, from);
	float front = from > 0.98 ? 0.0 : Window(p, n, vec3(-low.x, low.yz), low, HEAD, vec3(-HEAD.x, HEAD.yz));
	// The sky over the road stands low and far off: it reaches what is near the glass and faces it, and thins out quickly
	// towards the seats and down to the floor.
	front *= min(0.72 * exp(-1.95 * p.z), 2.0) * (0.42 + 0.72 * max(dot(n, vec3(0.0, 0.8, -0.6)), 0.0)) * mix(0.35, 1.0, smoothstep(0.52, 0.86, p.y));
	// More of the open sky, for what looks up and stands high. It thins out more slowly towards the shoulder.
	front *= 1.0 + SKYLIGHT * smoothstep(0.74, 0.94, p.y) * (0.25 + 0.75 * smoothstep(0.05, 0.75, n.y)) * mix(1.0, 1.7, smoothstep(-0.35, 0.15, p.z));
	float left = Window(p, n, vec3(-0.74, 0.94, PILLAR.x), vec3(-0.74, 0.94, 0.42), vec3(-0.62, 1.27, 0.32), vec3(-0.62, 1.27, PILLAR.y));
	float right = Window(p, n, vec3(0.74, 0.94, PILLAR.x), vec3(0.74, 0.94, 0.42), vec3(0.62, 1.27, 0.32), vec3(0.62, 1.27, PILLAR.y));
	float rear = Window(p, n, vec3(-0.5, 1.0, 1.75), vec3(0.5, 1.0, 1.75), vec3(0.45, 1.26, 1.3), vec3(-0.45, 1.26, 1.3));
	// What the bonnet and the dash throw back up lies on the lining behind the head of the glass.
	float back = 0.06 * max(-n.y, 0.0) * exp(-length(p.yz - HEAD.yz) / 0.22) * smoothstep(0.9, 0.4, abs(p.x));
	// Light from the doors is strong beside the glass and soon spent across the seats.
	left *= 0.62 + 1.70 * exp(-max(p.x + 0.66, 0.0) / 0.21);
	right *= 0.62 + 1.70 * exp(-max(0.66 - p.x, 0.0) / 0.21);
	float sides = left * seen.y * day + right * seen.z * (1.4 - 0.4 * day) * 0.8;
	// Where the wood closes over the road it stands close at the sides and behind too.
	float around = sqrt(gap);
	return sky * WINDOWS * ((front * seen.x + back * seen.w) * gap + (sides * SIDES + rear * 0.12 * seen.w * seen.w) * around * mix(0.22, 1.0, smoothstep(0.45, 0.90, p.y))) + fill * seen.w * seen.w * around * sky;
}

// How high the trees stand on one side of the road, -1 left or 1 right. They pass by. Only their large shape: round
// shells squeeze it, and single tops would tear the bright sweep.
float Trees(vec3 way, float side) {
	vec3 at = vec3(atan(way.x, -way.z) * 1.9 - side * travel * 0.045 * (0.3 + abs(way.x)), side * 7.0, 0.0);
	return 0.05 + 0.26 * Noise(at);
}
// What is outside in this direction: sky over a line of trees, and the wet road.
float Outside(vec3 way, float blur) {
	float right = smoothstep(-0.10, 0.10, way.x);
	float trees = right > 0.999 ? Trees(way, 1.0) : (right < 0.001 ? Trees(way, -1.0) : mix(Trees(way, -1.0), Trees(way, 1.0), right));
	float tops = 0.10 + 0.42 * abs(way.x) + trees;
	float edge = 0.17 + blur * 0.5;
	float above = smoothstep(tops - edge, tops + edge, way.y);
	float road = smoothstep(0.02 + edge, -0.02 - edge, way.y) * (0.16 + 0.34 * smoothstep(0.55, 0.0, abs(way.x)));
	return mix(0.045 + road, 1.0, above);
}
// The same in colour for what mirrors like glass: a streak of sky over the road, torn by the twigs at its sides, a dimmer sky
// behind far spruces, and the dark wood.
vec3 Wood(vec3 way) {
	float side = way.x < 0.0 ? -1.0 : 1.0, ahead = atan(way.x, -way.z);
	float about = ahead - side * travel * 0.012 * (0.15 + abs(way.x));
	float wide = fwidth(about), soft = max(length(fwidth(way)) * 1.2, 0.022);
	float twigs = Noise(vec3(about * 26.0, way.y * 15.0, side)) - 0.5, torn = Noise(vec3(about * 70.0, way.y * 44.0, side)) - 0.5;
	// Two rows of spruces: far pale ones and near black ones. What gets finer than the picture goes back to its mean.
	float tops[2];
	for (int row = 0; row < 2; row++) {
		float cells = row == 0 ? 9.0 : 4.6, at = about * cells + float(row) * 0.37, own = Hash(vec3(floor(at), side, float(row)));
		float spire = (0.25 + 0.75 * own) * (1.0 - 1.7 * abs(fract(at) - 0.5));
		tops[row] = 0.16 + 0.26 * Noise(vec3(about * 1.7, side * 7.0, float(row))) + 0.42 * mix(0.30, spire, smoothstep(0.60, 0.25, wide * cells));
		tops[row] += (0.10 * twigs + 0.12 * torn) * smoothstep(0.030, 0.008, wide);
		tops[row] *= (0.25 + 0.95 * abs(way.x)) * mix(1.45, 0.70, clamp(gap * 0.5, 0.0, 1.0));
	}
	float across = (ahead - 0.10 + 0.16 * twigs + 0.10 * torn) / (0.20 + 0.20 * min(gap, 1.5));
	float bright = 0.10 + 0.14 * Noise(vec3(about * 5.0, way.y * 3.0, 2.0)) + 0.76 * exp(-across * across * across * across);
	vec3 cloud = vec3(0.92, 0.98, 1.0) * bright * (0.75 + 0.25 * smoothstep(0.1, 0.8, way.y));
	float mottle = 0.5 + twigs;
	vec3 seen = mix(vec3(0.010, 0.014, 0.011), vec3(0.032, 0.040, 0.026), mottle * smoothstep(0.30, 0.0, way.y));
	vec3 ground = mix(vec3(0.045, 0.048, 0.030), vec3(0.085, 0.089, 0.092), smoothstep(-0.12, -0.26, way.y)) * (0.7 + 0.6 * mottle);
	// What rushes by near the road is drawn into strokes, light grass and dark ditch by turns.
	ground *= 0.30 + 1.35 * smoothstep(0.30, 0.72, 0.6 * Noise(vec3(about * 5.0, way.y * 30.0, side + 3.0)) + 0.4 * Noise(vec3(about * 17.0, way.y * 75.0, side + 9.0)));
	seen = mix(ground, seen, smoothstep(-0.05 - soft, 0.02 + soft, way.y));
	cloud = mix(cloud * 0.30, cloud, smoothstep(tops[0] * 1.5 - soft * 2.0, tops[0] * 1.5 + soft * 2.0, way.y));
	return mix(seen, cloud, smoothstep(tops[1] - soft, tops[1] + soft, way.y));
}
float Inside(float gap, float soft) {
	return clamp(gap / soft + 0.5, 0.0, 1.0);
}
const vec3 HUB = vec3(-0.36, 0.83, -0.36), HUB_UP = vec3(0.0, 0.9135, -0.4067), HUB_BACK = vec3(0.0, 0.4067, 0.9135);
// How much light reaches a place so near the wheel's rim, on a thing that is closed round it.
float ByRim(vec3 p) {
	vec3 at = p - HUB;
	float over = dot(at, HUB_BACK);
	float off = length(vec2(length(vec2(at.x, dot(at, HUB_UP))) - 0.165, over)) - 0.016;
	return mix(0.10, 1.0, smoothstep(0.002, 0.017, off));
}
// The dark things between a clear mirror and the windows, 1 where one stands: the wheel's rim with a hand on each side, the bar
// from the roof down along the windscreen's pillar, and the one across the door.
float Between(vec3 p, vec3 way) {
	float dark = 0.0, meets = dot(way, HUB_BACK);
	float t = dot(HUB - p, HUB_BACK) / (abs(meets) < 1e-3 ? 1e-3 : meets);
	if (t > 0.0) {
		vec3 at = p + way * t - HUB;
		vec2 lies = vec2(at.x, dot(at, HUB_UP));
		float ring = abs(length(lies) - 0.165) - 0.016, hands = length((vec2(abs(lies.x), lies.y) - vec2(0.170, 0.030)) * vec2(1.0, 0.75)) - 0.042;
		dark = smoothstep(0.010, -0.006, min(ring, hands));
	}
	if (abs(way.x) > 0.02) {
		vec3 hit = p + way * (0.66 * sign(way.x) - p.x) / way.x;
		float bar = abs(hit.z + 0.10 - 0.9 * (1.27 - hit.y)) - 0.020, door = abs(hit.y - 1.015 - 0.10 * hit.z) - 0.016;
		dark = max(dark, smoothstep(0.012, -0.006, min(bar, door)));
	}
	return dark;
}
// How much of the light from `way` the wheel and the hands on it keep off a place before them, softer the further they are.
float Thrown(vec3 p, vec3 way) {
	float t = dot(HUB - p, HUB_BACK) / dot(way, HUB_BACK);
	if (t <= 0.0 || t > 0.42) return 0.0;
	vec3 at = p + way * t - HUB;
	vec2 lies = vec2(at.x, dot(at, HUB_UP));
	float ring = abs(length(lies) - 0.165) - 0.016, hands = length((vec2(abs(lies.x), lies.y) - vec2(0.170, 0.030)) * vec2(1.0, 0.75)) - 0.042, soft = 0.008 + 0.08 * t;
	return smoothstep(soft, -0.6 * soft, min(ring, hands)) * smoothstep(0.42, 0.16, t);
}
// What a shiny thing at `p` mirrors in direction `way`.
vec3 Mirrored(vec3 p, vec3 way, float rough, bool crisp) {
	vec3 leaning = HEAD - FOOT;
	vec3 out_ = normalize(vec3(0.0, -leaning.z, leaning.y));
	float blur = rough * rough;
	float sum = 0.0;
	float facing = dot(way, out_);
	if (facing > 0.02 || facing < -0.02) {
		float t = dot(vec3(0.0, FOOT.yz) - p, out_) / facing;
		if (t > 0.0) {
			vec3 hit = p + way * t;
			float up = (hit.y - FOOT.y) / leaning.y;
			float soft = (crisp ? 0.022 : 0.040) + blur * t * 1.6;
			float low = max(up - Hidden(p), 0.0 - soft) * 0.8;
			sum += Inside(mix(FOOT.x, HEAD.x, up) - abs(hit.x), soft) * Inside(low, soft) * Inside((1.0 - up) * 0.8, soft);
		}
	}
	if (abs(way.x) > 0.02) {
		float t = (0.69 * sign(way.x) - p.x) / way.x;
		vec3 hit = p + way * t;
		float soft = 0.012 + blur * t * 1.6;
		sum += Inside(hit.y - 0.945, soft) * Inside(1.265 - hit.y, soft) * Inside(hit.z - mix(PILLAR.x, PILLAR.y, (hit.y - 0.94) / 0.33), soft) * Inside(0.4 - hit.z, soft);
	}
	if (sum <= 0.0) return vec3(0.0);
	sum = min(sum, 1.0);
	// The sky itself is as bright over a narrow gap; what is blurred has the dark of the wood in it.
	if (crisp) return sky * sum * (0.90 + 0.10 * min(gap, 1.0)) * Wood(way) * (1.0 - 0.93 * Between(p, way));
	return sky * sum * mix(1.0, gap, smoothstep(0.75, 0.35, abs(way.x))) * Outside(way, blur);
}
// Turns the normal by the slope of a height on the surface, read from the picture's own neighbours.
vec3 Bumped(vec3 n, vec3 p, float height) {
	vec3 dx = dFdx(p), dy = dFdy(p);
	vec3 r1 = cross(dy, n), r2 = cross(n, dx);
	float det = dot(dx, r1);
	vec3 slope = (dFdx(height) * r1 + dFdy(height) * r2) * sign(det);
	return normalize(abs(det) * n - slope + n * 1e-12);
}
float Segment(vec3 p, vec3 a, vec3 b) {
	vec3 along = b - a;
	return length(p - a - along * clamp(dot(p - a, along) / dot(along, along), 0.0, 1.0));
}
]]

local VERTEX = [[
void Vertex(inout VertexInput v) {
	vec4 seen = v.Attribute[2];
	PassObjectSpace(v);
	// The four numbers of the bake go where the other channels have room; the kind keeps the whole part of its own.
	v.Attribute[1].x = seen.w;
	v.Attribute[1].w = seen.x;
	v.Attribute[3].w = seen.y;
	v.Attribute[0].w += clamp(seen.z, 0.0, 1.9) * 0.4 - 0.4;
}
// The cabin has its own light; the engine's sun and lamps add nothing here.
vec3 Light(SurfaceOutput s, LightSample l) { return vec3(0.0); }
]]

-- What the driver wears from Blender (builtin_demos/Rally/source/cockpit): gloves and sleeves, bent by the bones of Worn.luau.
local WORN = [[
#pragma parameter vec3 carAt = 0, 0, 0
#pragma parameter float gap = 1
#pragma parameter float day = 1
// Shifts the wear, so that no two gloves are soiled alike.
#pragma parameter float ownWear = 0
#pragma texture cloth
#pragma texture light
const float travel = 0.0;
const vec3 SUIT = vec3(0.054, 0.055, 0.056);
// How high the broad folds of the sleeves stand, in metres.
const float FOLDS = 0.0090;
void Vertex(inout VertexInput v) { PassObjectSpace(v); }
vec3 Light(SurfaceOutput s, LightSample l) { return vec3(0.0); }
]]

local WORN_SURFACE = [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 turn = i.Attributes[2];
	turn /= length(turn);
	// Every part stands on the car unturned and only its bones move, so the part's space is the car's.
	vec3 p = carAt + i.Attributes[3].xyz;
	vec3 n = normalize(TurnBack(turn, i.Normal));
	vec3 v = normalize(TurnBack(turn, i.View));
	// Metres along the cloth, near enough: both pictures are some 0.4 m wide.
	vec3 rest = vec3(i.MeshUV * 0.4 + ownWear * vec2(1.37, 0.83), 0.0);
	float grain = length(fwidth(rest));
	// How light the cloth is, how dirty the canvas or how coloured the sleeve, and how open to its surroundings; then its share
	// of each window's light.
	vec4 stuff = texture(cloth, i.MeshUV);
	vec3 seen = texture(light, i.MeshUV).rgb, colour = vec3(0.0);
	seen *= seen * 2.6;
	// Between the seats a hand holds no rim: its fingers lose the shade that the bake has of it.
	float lever_ = smoothstep(-0.17, -0.03, p.x) * smoothstep(0.95, 0.84, p.y) * WRAP;
	seen = max(seen, vec3((WRAP > 0.9 ? 0.55 : 0.0) * lever_));
	seen = mix(seen, vec3(dot(seen, vec3(0.34, 0.33, 0.33))), 0.4 * WRAP);
	// The rim's shadow on a finger has a soft edge and never a black bottom: hide next to it hands light on.
	seen = mix(seen, sqrt(seen * seen + 0.05), WRAP);
	float coarse = 0.3, shine = 0.0, rough = 0.6, height = 0.0, back = 0.030, round_off = 0.0;
	%s
	// Uneven yarn: thick and thin places run some millimetres along the thread, both ways. They fade before they get finer than
	// the picture.
	float near = smoothstep(0.0042, 0.0014, grain);
	float yarn = Noise(rest * vec3(130.0, 620.0, 1.0)) + Noise(rest.yxz * vec3(150.0, 560.0, 1.0) + 7.0) - 1.0;
	float blot = Noise(rest * 62.0 + 3.0) - 0.5;
	colour *= 1.0 + (0.42 * yarn * near + 0.10 * blot) * coarse;
	// Small creases lie over the large folds of the mesh, sharp in the dip and round on the back.
	float one = abs(Noise(rest * vec3(58.0, 92.0, 1.0) + 13.0) - 0.5), two = abs(Noise(rest * vec3(120.0, 74.0, 1.0) + 29.0) - 0.5);
	float dip = smoothstep(0.16, 0.0, one) * 0.65 + smoothstep(0.15, 0.0, two) * 0.35 * near;
	colour *= 1.0 - 0.09 * dip * CREASED;
	height += yarn * 0.00016 * near * coarse * 1.25 - dip * 0.00030 * CREASED + blot * 0.0008 * CREASED;
	// Work has soiled it: grey brown places without an edge, and creases that never come out again, black at the bottom.
	float soiled = smoothstep(0.40, 0.72, Noise(rest * vec3(19.0, 23.0, 1.0) + 5.0) * 0.6 + Noise(rest * vec3(61.0, 53.0, 1.0) + 17.0) * 0.4);
	float set = smoothstep(0.15, 0.0, abs(Noise(rest * vec3(24.0, 47.0, 1.0) + 41.0) - 0.5)) * smoothstep(0.35, 0.60, Noise(rest * vec3(17.0, 13.0, 1.0) + 51.0));
	colour *= mix(vec3(1.0), vec3(0.62, 0.60, 0.55), GRIME * 0.70 * soiled * CREASED) * (1.0 - 0.22 * GRIME * set * CREASED);
	height -= GRIME * 0.0006 * set * CREASED;
	%s
	n = Bumped(n, p, height);
	if (dot(n, v) < 0.02) n = normalize(n + v * (0.02 - dot(n, v)));
	// Light seldom finds the bottom of a fold.
	// Rough hide takes light from all round: it is lit as if it were turned half towards the glass, wherever it looks.
	vec3 lies = normalize(n + WRAP * vec3(0.0, 0.62, -0.55));
	// The mesh of a sleeve has long dents and one ridge over a gully: it is lit as a rounder thing, or the light ends in hard corners.
	vec3 round_n = normalize(n + round_off * vec3(0.0, 0.56, -0.83));
	if (WRAP < 0.9) lies = normalize(round_n + WRAP * vec3(0.0, 0.62, -0.55));
	vec3 came = Lit(p, lies, vec4(seen, stuff.b)) * mix(%s, 1.0, smoothstep(0.30, 0.86, stuff.b));
	// What shines at the rim of the shape goes before it gets finer than the picture, or a hand under way has a row of bright dots
	// round it.
	float turned = clamp(dot(n, v), 0.0, 1.0), broad = 1.0 - smoothstep(0.12, 0.40, fwidth(dot(normalize(i.Normal), normalize(i.View))));
	// Loose fibres catch light at the rim of the shape.
	float fuzz = pow(1.0 - turned, 3.0) * broad;
	o.Albedo = colour;
	o.Normal = i.Normal;
	o.Occlusion = 0.0;
	o.Specular = 0.0;
	o.Roughness = 1.0;
	o.Alpha = 1.0;
	// Fingers that come round inside the rim are lit by what is behind the seats, weakly, or they are lost in the dark.
	// The low sky before the car is the one strong light: what faces it stands out, what turns away is lost.
	float rim = mix(ByRim(p), 1.0, 0.45 * WRAP), faces = dot(round_n, vec3(0.0, 0.56, -0.83));
	came *= mix(mix(0.24, 1.60, smoothstep(-0.20, 1.00, faces)), 0.88 + 0.36 * faces, WRAP);
	// Hide shows the light's side all the same: bright on knuckles and thumb towards the windscreen, dark towards the seat.
	came *= mix(1.0, mix(0.30, 1.85, smoothstep(-0.60, 0.80, faces)), WRAP);
	// Between the seats a hand has left the windscreen's light, and the passenger's window finds its knuckles from the other side.
	came += lever_ * sky * sqrt(gap) * mix(stuff.b, 1.0, 0.80) * (0.150 + 0.340 * pow(max(dot(n, normalize(vec3(0.38, 0.80, 0.10))), 0.0), 2.0));
	came *= mix(1.0, 0.58, min(round_off, 1.0));
	came *= SHARE * rim * mix(mix(0.34, 1.0, smoothstep(-0.60, 0.35, n.y - 0.20 * n.z)), 1.0, 0.7 * WRAP);
	// The window of his door stands over the left arm and its light runs down the cloth to the shoulder, some of it to the right one.
	if (WRAP < 0.9) came += sky * sqrt(gap) * stuff.b * mix(0.022, 0.060, smoothstep(-0.30, -0.50, p.x)) * smoothstep(0.52, 0.74, p.y) * pow(max(dot(round_n, normalize(vec3(-0.45, 0.80, -0.40))), 0.0), 1.5);
	came += sky * back * mix(1.0, 0.55, WRAP) * sqrt(gap) * mix(max(0.35 * n.y + 0.94 * n.z, 0.0), 0.62 + 0.26 * n.y + 0.12 * n.z, WRAP) * rim * mix(stuff.b, 1.0, 0.4 * WRAP) * smoothstep(0.62, 0.80, p.y);
	// The worn hide of an edge that turns towards the glass catches the sky as a thin bright line.
	float edge_ = WRAP * broad * pow(1.0 - turned, 2.2) * smoothstep(-0.10, 0.70, faces);
	vec3 out_ = colour * came * (1.0 + 0.35 * (1.0 - FRINGE) * fuzz + 1.2 * edge_);
	// Hide has a dull gloss in which the windows lie, most where it turns away from the eye.
	if (shine > 0.002) out_ += (shine + 0.16 * shine / 0.04 * broad * pow(1.0 - turned, 5.0)) * Mirrored(p, reflect(-v, n), rough, false) * stuff.b * stuff.b * GLEAM * ByRim(p);
	o.Emissive = out_ / FILM;
}
]]

local CABIN = [[
// How much of its light a place on the wheel keeps under the hands that hold it. wheel/hold.py in the pack's source made the picture:
// the rim unrolled in the top quarter, the face of the spokes below it.
float Touched(vec3 rest, bool rim) {
	if (holdRight + holdLeft < 0.01) return 1.0;
	vec3 at = rest - HUB;
	vec2 lies = vec2(at.x, dot(at, HUB_UP));
	float over = dot(at, HUB_BACK);
	if (abs(over) > 0.045 || dot(lies, lies) > 0.036) return 1.0;
	vec2 place = rim ? vec2(atan(lies.x, lies.y), 0.25 * atan(over, length(lies) - 0.165)) / 6.2831853 + vec2(0.5, 0.125) : vec2(0.375, 0.625) + vec2(lies.x, -lies.y) * (0.375 / 0.19);
	vec2 left = mix(vec2(1.0), textureLod(hold, place, 0.0).rg, vec2(holdRight, holdLeft));
	float open = left.x * left.y;
	// Along the rim the shade of the whole hand goes on for two fingers' breadth before thumb and little finger.
	if (rim) open *= 1.0 - 0.62 * max(holdRight * smoothstep(0.093, 0.050, abs(place.x - 0.727)), holdLeft * smoothstep(0.093, 0.050, abs(place.x - 0.291)));
	// Squared and more, so that the shade reaches a finger's breadth past the hand and does not end in a line.
	return mix(rim ? 0.06 : 0.10, 1.0, open * open * open);
}
// Noise that fades to its mean before it gets finer than the picture, or cloth and leather boil with grain.
float Fine(vec3 p) {
	float seen = smoothstep(0.7, 0.2, length(fwidth(p)));
	return seen > 0.0 ? mix(0.5, Noise(p), seen) : 0.5;
}
// Hide: small cushions with creases between them, 0 in a crease to 1.
float Hide(vec3 p) {
	float a = abs(Fine(p) - 0.5), b = abs(Fine(p * 1.7 + 11.0) - 0.5);
	return smoothstep(0.0, 0.16, min(a, b * 1.3));
}
// One letter of the sheet in the box from `at`, `size` wide and high, as ink from 0 to 1. It always reads the sheet, as
// the card needs the slope of the place in the pixels beside the box too.
float halo = 0.0; // the light round the display's figures, gathered letter by letter
float Letter(vec2 uv, vec2 at, vec2 size, float cell, float weight) {
	vec2 place = (uv - at) / size;
	float ink = texture(letters, (vec2(mod(cell, 8.0), floor(cell / 8.0)) + clamp(place, 0.02, 0.98)) / 8.0).r;
	float soft = clamp(fwidth(uv.y) / size.y * 4.6, 0.02, 0.4);
	vec2 in_ = step(vec2(0.0), place) * step(place, vec2(1.0));
	halo = max(halo, smoothstep(0.02, weight, ink) * in_.x * in_.y);
	return smoothstep(weight - soft, weight + soft, ink) * in_.x * in_.y;
}
// A whole number of up to three figures, the last one ending at `right`.
float Number(vec2 uv, vec2 right, float tall, float value) {
	vec2 size = vec2(tall * 0.45, tall);
	float ink = 0.0;
	for (int place = 0; place < 3; place++) {
		// The sheet is read for a place without a figure too, but nothing shines there.
		float there = place > 0 && value < 1.0 ? 0.0 : 1.0, before = halo;
		ink = max(ink, there * Letter(uv, right - vec2(size.x * (1.0 + 0.88 * float(place)), 0.0), size, mod(floor(value), 10.0), 0.54));
		halo = mix(before, halo, there);
		value = floor(value / 10.0);
	}
	return ink;
}
// The screen: lamps for the revs, a large gear, and two small rows with the road speed first. Dim, and uneven behind
// its pane, whose reflections `kind` 36 adds.
vec3 Display(vec2 uv) {
	vec2 pixel = fwidth(uv);
	float lamp = clamp(floor((uv.x - 0.10) / 0.80 * 9.0), 0.0, 8.0);
	vec2 at = vec2(fract((uv.x - 0.10) / 0.80 * 9.0) - 0.5, (uv.y - 0.085) * 7.0);
	if (uv.x < 0.10 || uv.x > 0.90) at.x = 9.0;
	float on = revs > 1.5 ? 1.0 : (revs > 0.94 ? 0.0 : step(lamp / 9.0, (revs - 0.42) / 0.50));
	vec3 hue = lamp < 4.0 ? vec3(0.05, 0.85, 0.08) : (lamp < 7.0 ? vec3(0.95, 0.55, 0.02) : vec3(1.0, 0.05, 0.03));
	if (revs > 1.5) hue = vec3(1.0, 0.05, 0.03);
	float soft = clamp(pixel.x * 9.0, 0.06, 0.3);
	// Small lamps under the pane, palest in the middle.
	float lamp_ = length(at);
	vec3 seen = vec3(0.0095, 0.0100, 0.0112) + (hue + 0.14 * on * smoothstep(0.16, 0.0, lamp_)) * smoothstep(0.215 + soft, 0.215 - soft, lamp_) * mix(0.02, 0.80, on);
	float cell = gear < -0.5 ? 27.0 : (gear < 0.5 ? 23.0 : gear);
	float ink = Letter(uv, vec2(0.035, 0.225), vec2(0.335, 0.67), cell, 0.53);
	// KM/H and RPM out of the sheet: the road speed under its name, and small below it hundreds of turns of the engine beside theirs.
	const float UNIT[7] = float[7](20.0, 22.0, 38.0, 17.0, 27.0, 25.0, 22.0);
	float name = 0.0;
	for (int k = 0; k < 7; k++) {
		bool below = k > 3;
		name = max(name, Letter(uv, below ? vec2(0.415 + 0.092 * float(k - 4), 0.742) : vec2(0.604 + 0.086 * float(k), below ? 0.0 : 0.128), below ? vec2(0.103, 0.158) : vec2(0.095, 0.145), UNIT[k], 0.50));
	}
	halo = 0.0;
	ink = max(ink, Number(uv, vec2(0.960, 0.322), 0.360, kmh));
	ink = max(ink, 0.85 * Number(uv, vec2(0.960, 0.705), 0.235, turns));
	ink = max(ink, 0.80 * name);
	// The light spreads in the pane, round the figures and a little over all of it, and most round a lit lamp.
	seen += vec3(0.105, 0.112, 0.118) * halo * halo + vec3(0.0140, 0.0148, 0.0162) + hue * on * 0.17 * smoothstep(0.70, 0.0, length(at * vec2(0.8, 1.0)));
	// Old light behind the pane: strongest low on the left, dull in the far corner, cloudy between.
	float even = 0.62 + 0.42 * smoothstep(1.2, 0.1, length((uv - vec2(0.25, 0.75)) * vec2(1.0, 0.8))) + 0.22 * (Noise(vec3(uv * vec2(4.0, 3.0), 4.0)) - 0.5);
	return mix(seen, vec3(0.625, 0.655, 0.665), ink) * 0.60 * even;
}
// Bright sky comes through the smeared head of the glass and lies on the first hand's breadth of the roof, most over the
// road.
vec3 Haze(vec3 p) {
	float off = length(p.yz - HEAD.yz);
	float over = 0.07 + 0.93 * exp(-pow((p.x - 0.12) / 0.24, 2.0));
	return sky * 0.040 * exp(-off * off / 0.0075) * over * day * gap * smoothstep(0.66, 0.50, abs(p.x));
}
const vec3 DISPLAY = vec3(-0.352, 0.907, -0.455);
struct Cabin { vec3 Colour; float Rough; float Shine; float Metal; };

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 turn = i.Attributes[2];
	turn /= length(turn);
	// Every part stands on the car unturned and only its bones move, so the part's space is the car's.
	vec3 p = carAt + i.Attributes[3].xyz;
	vec3 n = normalize(TurnBack(turn, i.Normal));
	vec3 v = normalize(TurnBack(turn, i.View));
	vec3 rest = i.Attributes[0].xyz;
	int kind = int(i.Attributes[0].w + 0.5);
	vec4 seen = vec4(i.Attributes[1].w, i.Attributes[3].w, (i.Attributes[0].w - float(kind)) * 2.5 + 1.0, i.Attributes[1].x);
	if (kind == 34 && n.y > 0.0) {
		float to_ = rest.z + 0.061 * rest.x * rest.x, sill = SILL * smoothstep(-0.58, -0.68, to_);
		seen.xw = mix(seen.xw, vec2(mix(0.40, 1.0, smoothstep(-0.758, -0.715, to_))), sill);
	}
	// The note on the door's cap is one sheet: the bake's shade at its corners would lie over it as a stain.
	if ((kind == 15 || kind == 16) && rest.x < -0.60 && rest.y > 0.88) seen.yw = vec2(0.9);
	float open = seen.w, wear = i.Attributes[1].y, free = i.Attributes[1].z;
	vec2 uv = i.MeshUV;
	float grain = length(fwidth(rest)); // metres a pixel covers
	float bump = 0.0;
	float glow = 0.0;
	float pressed_ = -1.0; // on the door's cap: 0 in a crease of its hide to 1 on a cushion
	float laid_ = 1.0; // on the dash: how much light its seam, its screws and the lead over it leave
	float nap_ = 1.0; // how much of the window's light the rim's suede throws back here
	vec3 picture = vec3(0.0);
	Cabin c = Cabin(vec3(0.02), 0.6, 0.04, 0.0);
	float dust = Fine(rest * 23.0) * 0.6 + Fine(rest * 71.0) * 0.4;

	if (kind == 0) {
		float cells = Fine(rest * 900.0) * smoothstep(0.0012, 0.0004, grain);
		bump = cells * 0.00022 + Hide(rest * 260.0) * 0.00034 * smoothstep(0.0030, 0.0014, grain) + Fine(rest * 60.0) * 0.0003;
		// The cap's skin has a coarser hide pressed in, wide enough for the driver's eye.
		if (abs(rest.x) > 0.60 && rest.y > 0.86) {
			pressed_ = mix(0.72, Hide(rest * vec3(250.0, 170.0, 170.0)), smoothstep(0.0046, 0.0020, grain));
			bump = cells * 0.00016 + pressed_ * 0.00034;
			dust = 0.30 + 0.40 * Fine(rest * 190.0); // no clouds on it: what is large in noise reads as paint smeared about
		}
		float scuff = smoothstep(0.70, 0.80, Fine(rest * vec3(38.0, 90.0, 60.0)) * 0.65 + Fine(rest * 260.0) * 0.35) * smoothstep(0.35, 0.7, Fine(rest * 7.0 + 4.0));
		c.Colour = vec3(0.0105, 0.0111, 0.0122) * (0.85 + 0.3 * dust) + scuff * 0.016 + wear * 0.022 * smoothstep(0.4, 0.7, dust);
		c.Colour += vec3(0.0040, 0.0038, 0.0034) * smoothstep(0.3, 1.0, n.y) * dust;
		if (pressed_ >= 0.0) c.Colour *= mix(0.50, 1.20, pressed_);
		// Where the driver climbs in, a boot has gone over it at every stage and left it dull and grey.
		float stepped = smoothstep(0.17, 0.05, abs(rest.z + 0.20 + 0.05 * dust)) * step(rest.x, 0.0) * smoothstep(0.30, 0.62, Fine(rest * vec3(31.0, 40.0, 12.0) + 2.0) * 0.7 + 0.3 * dust);
		c.Colour += 0.014 * stepped * smoothstep(0.0040, 0.0020, grain);
		c.Rough = 0.46 + 0.05 * dust + 0.20 * stepped;
		c.Shine = 0.055 * (1.0 - 0.6 * stepped);
		// The cap's raised lip is where an arm lies: its grain is gone there, first dull, then through to the pale cloth under it.
		// What was heaved over it left short cuts, each its own way.
		if (abs(rest.x) > 0.60 && rest.y > 0.86) {
			float in_ = abs(rest.x) - 0.652, arm = exp(-pow((rest.z + 0.17) / 0.20, 2.0));
			float ragged = 0.45 * Fine(rest * 41.0 + 3.0) + 0.33 * Fine(rest * 118.0 + 8.0) + 0.22 * Fine(rest * 310.0);
			// Hide wears through grain by grain: no edge of it is a line.
			ragged += 0.12 * (Hide(rest * 210.0) - 0.6) + 0.14 * (Fine(rest * 620.0) - 0.5);
			float lip = smoothstep(0.034, 0.002, in_ + 0.030 * (ragged - 0.5));
			float rubbed_ = lip * (0.15 + 0.85 * arm), edge_ = smoothstep(0.013, 0.001, abs(in_ - 0.006) + 0.018 * (ragged - 0.5)) * smoothstep(-0.3, 0.3, n.y);
			float bare = edge_ * 0.70 * smoothstep(0.545, 0.690, ragged + 0.06 * arm - 0.04);
			c.Colour += HANDLED * (vec3(0.0085, 0.0083, 0.0079) * rubbed_ * 0.45 * (0.5 + 0.7 * Hide(rest * 210.0)) + vec3(0.150, 0.143, 0.128) * bare * (0.55 + 0.9 * Fine(rest * 520.0)) * (0.25 + 0.75 * arm));
			c.Rough = mix(c.Rough, 0.62, HANDLED * rubbed_);
			bump *= 1.0 - 0.8 * HANDLED * bare;
			float cuts = 0.0;
			for (int k = 0; k < 14; k++) {
				float a_ = Hash(vec3(float(k), 3.0, 61.0)), b_ = Hash(vec3(float(k), 7.0, 67.0)), c_ = Hash(vec3(float(k), 11.0, 71.0));
				vec2 from_ = vec2(0.004 + 0.050 * a_ * a_, -0.46 + 0.045 * float(k) + 0.03 * b_), way_ = (0.006 + 0.014 * c_) * vec2(cos(2.0 * b_ - 1.0), sin(2.0 * b_ - 1.0));
				vec2 at_ = vec2(in_, rest.z) - from_;
				float t_ = clamp(dot(at_, way_) / dot(way_, way_), 0.0, 1.0), wide_ = max(0.0005, grain * 0.55);
				cuts = max(cuts, smoothstep(wide_ * 1.6, wide_ * 0.4, length(at_ - way_ * t_)) * min(0.0007 / wide_, 1.0) * smoothstep(0.0, 0.35, t_) * smoothstep(1.0, 0.6, t_) * (0.4 + 0.6 * c_));
			}
			c.Colour += HANDLED * vec3(0.110, 0.106, 0.097) * cuts * smoothstep(0.30, 0.60, Fine(rest * 190.0 + 5.0)) * smoothstep(0.0, 0.3, n.y);
			float groove_ = in_ - 0.0190, wide_ = max(0.0011, 0.7 * fwidth(in_));
			c.Colour *= 1.0 - 0.85 * min(0.0011 / wide_, 1.0) * exp(-groove_ * groove_ / (wide_ * wide_));
			groove_ += 0.0024;
			c.Colour += 0.030 * min(0.0011 / wide_, 1.0) * exp(-groove_ * groove_ / (wide_ * wide_)) * (0.4 + 0.9 * ragged);
			// No sleeve gets down to the seam under the window: dust and needles stay there.
			float seam_ = smoothstep(0.046, 0.072, in_ + 0.016 * (ragged - 0.5)) * smoothstep(0.2, 0.8, n.y);
			c.Colour += HANDLED * vec3(0.034, 0.032, 0.026) * seam_ * (0.15 + 1.3 * smoothstep(0.25, 0.75, 0.5 * Fine(rest * 160.0) + 0.5 * Fine(rest * 37.0 + 12.0)));
			c.Shine *= 1.0 - 0.8 * seam_;
		}
	} else if (kind == 1) {
		c.Colour = vec3(0.0190, 0.0198, 0.0212);
		c.Rough = 0.36 + 0.08 * dust;
		// Gloves hold on to it at every start and belts swing against it: the paint is dull there, scratched along and across, and
		// chipped to the grey primer and the steel.
		float held = smoothstep(0.42, 0.66, Fine(rest * vec3(7.0, 9.0, 7.0) + 3.0) * 0.7 + 0.3 * dust);
		float across = Fine(vec3(rest.x * 32.0, (rest.y - rest.z) * 125.0, 9.0)), along = Fine(vec3(rest.x * 105.0, (rest.y - rest.z) * 15.0, (rest.y + rest.z) * 120.0));
		float hair = max(smoothstep(0.075, 0.0, abs(across - 0.5)) * smoothstep(0.50, 0.64, Fine(rest * 31.0 + 5.0)), smoothstep(0.075, 0.0, abs(along - 0.5)) * smoothstep(0.52, 0.66, Fine(rest * 27.0 + 15.0)));
		float flake = Fine(rest * 150.0 + 1.0) * 0.7 + Fine(rest * 430.0) * 0.3 + 0.16 * held;
		float chip = smoothstep(0.76, 0.79, flake), steel = smoothstep(0.80, 0.83, flake);
		c.Colour = mix(c.Colour, vec3(0.040, 0.039, 0.036), 0.7 * held) + 0.055 * hair * (0.35 + 0.65 * held);
		c.Colour = mix(mix(c.Colour, vec3(0.110, 0.108, 0.102), chip), vec3(0.26), steel);
		c.Metal = 0.6 * steel;
		c.Rough = mix(c.Rough, 0.62, 0.8 * held);
		// Thick gloss paint: the window stands along the bar as one thin bright line, dull and broken where hands have been.
		// Road dust sits on it in smears a glove has drawn along the bar.
		float smeared = smoothstep(0.40, 0.64, Fine(vec3(rest.x * 11.0 + 5.0, (rest.y - rest.z) * 7.0, (rest.y + rest.z) * 46.0)) * 0.65 + 0.35 * dust);
		c.Colour = mix(c.Colour, vec3(0.040, 0.038, 0.032), 0.40 * smeared * (0.45 + 0.55 * smoothstep(-0.2, 0.7, n.y)) * (1.0 - steel));
		c.Rough = mix(c.Rough, 0.60, 0.5 * smeared);
		c.Shine = 0.40 * (1.0 - 0.45 * held) * (1.0 - 0.6 * hair) * (1.0 - 0.40 * smeared);
		c.Colour *= 0.62 + 0.38 * max(chip, hair);
		c.Rough -= 0.10 * (1.0 - held) * (1.0 - smeared);
	} else if (kind == 2) {
		// Closed cells cut open, chalky with age: no gloss anywhere. Belts and helmets have torn crumbs out and pressed dents in.
		float cut_ = Fine(rest * 520.0) * 0.45 + Fine(rest * 270.0) * 0.55, torn = smoothstep(0.66, 0.74, Fine(rest * vec3(47.0, 31.0, 31.0) + 6.0) * 0.75 + Fine(rest * 190.0) * 0.25);
		float skin = Hide(rest * vec3(95.0, 60.0, 60.0));
		float chalk = smoothstep(0.34, 0.70, Fine(rest * vec3(13.0, 8.0, 8.0) + 2.0) * 0.6 + Fine(rest * 58.0) * 0.4);
		bump = cut_ * 0.0009 + skin * 0.0009 + Fine(rest * 70.0) * 0.0012 + Fine(rest * 24.0) * 0.0040 - 0.0022 * torn;
		c.Colour = mix(vec3(0.0480, 0.0490, 0.0500), vec3(0.1000, 0.1000, 0.0980), chalk) * (0.45 + 1.10 * cut_) * (0.70 + 0.40 * skin);
		c.Colour = mix(c.Colour, vec3(0.0120), 0.80 * torn);
		c.Rough = 1.0;
		c.Shine = 0.0;
		// A sleeve of coarse cloth is sewn round the foam: threads over and under, two seams along it, drawn in at the ties and
		// pressed flat where helmets knock.
		float round_ = free > 0.5 ? 0.153 : 0.226;
		// No thread keeps its distance: the cloth was pulled askew when it was sewn on, and is worn flat in places.
		vec2 weft = vec2(uv.x * (free > 0.5 ? 44.0 : 64.0) + 0.5 * (Fine(rest * vec3(21.0, 13.0, 13.0) + 9.0) - 0.5), uv.y / 0.0036 + 0.5 * (Fine(rest * 24.0 + 1.0) - 0.5)), knot = fract(weft) - 0.5;
		float proud_ = 0.70 + 0.35 * smoothstep(0.28, 0.72, Fine(rest * vec3(25.0, 17.0, 17.0) + 40.0) * 0.65 + 0.35 * Fine(rest * 83.0 + 3.0));
		float over_ = mod(floor(weft.x) + floor(weft.y), 2.0), fine_ = smoothstep(0.42, 0.16, max(fwidth(weft.y), min(fwidth(weft.x), fwidth(weft.y) * 3.0)));
		float thread = mix(1.0 - 4.0 * knot.x * knot.x, 1.0 - 4.0 * knot.y * knot.y, over_) * (1.0 - 0.8 * pow(2.0 * abs(over_ > 0.5 ? knot.x : knot.y), 4.0));
		thread = mix(0.55, thread, fine_ * proud_);
		float slubs = Fine(vec3(floor(weft.y) * 0.37, uv.x * 14.0, 3.0)) * 0.5 + Fine(vec3(floor(weft.x) * 0.41, uv.y * 40.0, 9.0)) * 0.5;
		float dent = Fine(rest * vec3(17.0, 13.0, 13.0) + 4.0), gathers = Fine(vec3(uv.x * 13.0, uv.y * 8.0, 7.0));
		float seam_ = abs(fract(uv.x * 2.0 + 0.30) - 0.5) * 0.5 * round_, lies_ = smoothstep(0.0115, 0.0030, seam_);
		float stitch_ = smoothstep(0.0013, 0.0006, abs(seam_ - 0.0040)) * smoothstep(0.40, 0.30, abs(fract(uv.y / 0.0105 + 0.9 * Fine(vec3(uv.y * 31.0, 2.0, 5.0))) - 0.5)) * smoothstep(0.30, 0.42, Fine(vec3(uv.y * 47.0, 8.0, 1.0)));
		vec3 cloth = vec3(0.062, 0.064, 0.066) * (0.55 + 0.62 * thread) * (0.72 + 0.56 * slubs) * (0.92 + 0.10 * chalk);
		cloth *= 1.0 - 0.40 * smoothstep(0.0036, 0.0002, seam_);
		cloth = mix(cloth, vec3(0.120, 0.116, 0.104), 0.60 * stitch_);
		cloth *= 0.70 + 0.60 * (0.6 * Fine(rest * 190.0 + 8.0) + 0.4 * Fine(rest * 85.0 + 2.0));
		// Fibres have come loose and lie across the threads, each bent its own way.
		float loose_ = 0.0;
		for (int k = 0; k < 2; k++) {
			float from_ = float(k) * 17.0, line_ = abs(Fine(rest * (k == 0 ? vec3(41.0, 88.0, 63.0) : vec3(96.0, 37.0, 52.0)) + from_) - 0.5);
			loose_ = max(loose_, smoothstep(0.030, 0.0, line_) * smoothstep(0.62, 0.72, Fine(rest * vec3(84.0, 77.0, 81.0) + from_ + 3.0)));
		}
		cloth += vec3(0.028, 0.027, 0.025) * loose_ * smoothstep(0.0024, 0.0010, grain);
		c.Colour = mix(c.Colour, cloth, SEWN);
		bump = mix(bump, 0.00032 * thread * fine_ + 0.0010 * dent + 0.0004 * gathers + 0.0008 * lies_ - 0.0012 * exp(-pow(seam_ / 0.0034, 2.0)) + 0.00020 * loose_, SEWN);
	} else if (kind == 3) {
		// Woven cloth, quilted: fine threads, soft creases and stitched lines.
		float threads = sin(uv.x * 900.0) * sin(uv.y * 5200.0);
		bump = threads * 0.00006 * smoothstep(0.0009, 0.0003, grain) + Fine(rest * vec3(70.0, 70.0, 48.0)) * 0.0022 + Fine(rest * 190.0) * 0.0006;
		c.Colour = vec3(0.0208, 0.0232, 0.0264) * (0.93 + 0.14 * dust);
		c.Rough = 0.82;
		c.Shine = 0.03;
		if (free > 0.5) {
			// A sleeve: its texture is a turn round it and metres down it. Quilted in panels by double seams.
			float side = fract(uv.x + 0.5) - 0.5, down = uv.y + 0.006 * sin(uv.x * 12.6);
			float seam = min(abs(abs(side - 0.21) - 0.0085), abs(abs(side + 0.27) - 0.0085)) * 0.37;
			for (int ring = 0; ring < 5; ring++) seam = min(seam, abs(abs(down - 0.125 - 0.092 * float(ring)) - 0.0032));
			bump -= 0.0014 * smoothstep(0.0055, 0.0, seam) * smoothstep(0.0100, 0.0040, grain);
			float thread = smoothstep(0.0011, 0.0004, seam) * smoothstep(0.0016, 0.0006, grain);
			c.Colour += thread * 0.020 * step(0.0, sin((uv.y + uv.x * 0.37) * 1900.0));
			// Creases finer than the mesh has, across the sleeve and winding, their backs rubbed paler.
			float crease = Fine(vec3(rest.xy * 17.0 + rest.z * 14.0, rest.z * 47.0)) * 2.0 - 1.0;
			float crest = 1.0 - sqrt(crease * crease + 0.02);
			bump += 0.0042 * crest * crest;
			c.Colour *= 0.93 + 0.12 * smoothstep(0.45, 0.85, crest);
			// The sponsor's name round the upper arm, tops to the shoulder; only the right sleeve has it.
			// Small, washed out, and lost where the cloth is creased or turns away under the arm.
			vec2 at = vec2((0.125 - side) * 0.36, uv.y - 0.216) * 1.55;
			at.y += 0.010 * crease;
			if (rest.x > 0.0 && at.x > -0.004 && at.x < 0.110 && at.y > -0.004 && at.y < 0.060) {
				const float name_[6] = float[6](17.0, 10.0, 27.0, 27.0, 24.0, 32.0);
				float ink = 0.0;
				for (int k = 0; k < 6; k++) ink = max(ink, Letter(at, vec2(float(k) * 0.0168, 0.0), vec2(0.0205, 0.0290), name_[k], 0.46));
				float worn = (0.55 + 0.6 * dust) * (1.0 - 0.60 * smoothstep(0.45, 0.85, crest)) * smoothstep(0.22, 0.46, Fine(rest * 95.0) * 0.5 + dust * 0.5);
				c.Colour = mix(c.Colour, vec3(0.150, 0.160, 0.160), ink * worn);
				float bar = step(0.0005, at.x) * step(at.x, 0.1035) * step(0.033, at.y) * step(at.y, 0.044);
				c.Colour = mix(c.Colour, vec3(0.018, 0.088, 0.092), bar * worn);
			}
		} else {
			// Body and legs: long folds that hang from the shoulders and pull from the hips, and flat double seams round the
			// armholes, over the yoke and down the sides.
			vec3 h = vec3(abs(rest.x), rest.yz);
			float pull = Fine(vec3(h.x * 34.0 + h.y * 9.0, h.y * 11.0, h.z * 30.0 - h.y * 7.0));
			// The crest is round: a sharp one is a line where dark cloth turns bright at once.
			float crest = (pull - 0.5) * 2.0;
			float fold = 1.0 - (sqrt(crest * crest + 0.09) - 0.3) / 0.744;
			bump += 0.0040 * fold * fold;
			c.Colour *= 0.93 + 0.12 * smoothstep(0.55, 0.95, fold);
			float seam = abs(length(vec2(h.x - 0.150 - 0.25 * (h.y - 0.90), 0.0)) - 0.0035);
			seam = min(seam, abs(abs(h.z - 0.205 + 0.35 * (h.y - 0.90)) - 0.0035));
			if (rest.y < 0.80) seam = min(seam, abs(abs(h.y - 0.690) - 0.0030));
			bump -= 0.0014 * smoothstep(0.0055, 0.0, seam) * smoothstep(0.0100, 0.0040, grain);
			float thread = smoothstep(0.0011, 0.0004, seam) * smoothstep(0.0016, 0.0006, grain);
			c.Colour += thread * 0.020 * step(0.0, sin((rest.y + rest.z + h.x) * 1500.0));
		}
	} else if (kind == 4) {
		vec3 h = vec3(abs(rest.x) - 0.5, rest.yz);
		// Down the forearm from the wrist, across it, and out of the back of the hand.
		const vec3 WRIST = vec3(0.033, -0.031, 0.072), ARM = vec3(0.375, -0.783, 0.496);
		const vec3 ACROSS = vec3(0.472, 0.622, 0.624), BACK = vec3(0.797, 0.0, -0.603);
		vec3 sleeve = h - WRIST;
		float down = dot(sleeve, ARM), aside = dot(sleeve, ACROSS), above = dot(sleeve, BACK);
		float thumb = smoothstep(0.35, 0.65, free), far = length(h.xz);
		// Pale piping: along the thumb, over the wrist to the hem, and down the far side of the gauntlet.
		float pipe = min(Segment(h, vec3(-0.036, 0.030, 0.034), vec3(-0.003, 0.027, 0.046)), Segment(h, vec3(-0.003, 0.027, 0.046), vec3(0.020, -0.004, 0.074)));
		if (down > 0.012) pipe = min(pipe, abs(above + 0.004));
		float thin = max(0.0008, grain * 0.5);
		float piped = smoothstep(thin * 1.6, thin * 0.5, pipe) * min(0.0008 / thin * 1.4, 1.0);
		// Sewn seams: down the back to the knuckles, round the wrist, before the hem.
		float seam = min(Segment(h, vec3(0.047, 0.023, 0.004), vec3(0.052, -0.012, 0.050)), Segment(h, vec3(0.047, 0.001, 0.004), vec3(0.053, -0.022, 0.050)));
		seam = min(seam, Segment(h, vec3(0.043, -0.022, 0.004), vec3(0.053, -0.034, 0.050)));
		seam = min(seam, min(abs(down - 0.004), abs(down - 0.024)));
		seam = min(seam, abs(down - 0.108));
		// Matt woven stuff that is creased all over: thin dark folds across the back of the hand and round the wrist and
		// the joints, wide ones on the gauntlet.
		float along = dot(h - vec3(0.034, 0.0, -0.005), vec3(-0.012, -0.372, 0.928));
		float cuff = smoothstep(0.020, 0.028, down);
		float stray = Fine(h * 46.0 + 9.0) * 1.7;
		float line = 1.0 - smoothstep(0.0, 0.13, abs(Fine(vec3(along * 66.0 + stray, h.y * 26.0, h.x * 26.0)) - 0.5));
		float other = 1.0 - smoothstep(0.0, 0.10, abs(Fine(vec3(h.y * 88.0 + stray, h.x * 34.0 + 4.0, h.z * 34.0)) - 0.5));
		float wave = 1.0 - smoothstep(0.0, 0.16, abs(Fine(vec3(down * 44.0 + stray * 0.7, aside * 17.0, above * 17.0)) - 0.5));
		float creased = mix(max(line * smoothstep(0.62, 0.40, Fine(h * 31.0 + 2.0)), other * 0.7 * smoothstep(0.55, 0.40, Fine(h * 37.0 + 6.0))), wave * 0.55, cuff);
		creased *= smoothstep(0.0060, 0.0022, grain);
		float bloom = Fine(rest * vec3(24.0, 30.0, 24.0) + 3.0);
		float weave = sin((aside + above) * 2600.0) * sin((down + h.y) * 2600.0) * smoothstep(0.0007, 0.0003, grain);
		bump = Fine(rest * 60.0) * 0.0022 + Fine(rest * 190.0) * 0.0009 * smoothstep(0.0035, 0.0012, grain) + weave * 0.00010;
		bump -= 0.0019 * creased;
		bump -= 0.0013 * smoothstep(0.0036, 0.0, seam) * smoothstep(0.0080, 0.0030, grain);
		bump += 0.0010 * smoothstep(0.0022, 0.0006, pipe);
		float mottle = Fine(rest * 210.0) * smoothstep(0.0040, 0.0014, grain);
		c.Colour = mix(vec3(0.120, 0.121, 0.109), vec3(0.205, 0.205, 0.184), smoothstep(0.2, 0.8, bloom * 0.6 + dust * 0.4)) * (0.88 + 0.24 * mottle);
		// The gauntlet is a duller, stiffer hide, its hem turned and rubbed.
		c.Colour = mix(c.Colour, vec3(0.094, 0.097, 0.091) * (0.75 + 0.5 * bloom), cuff);
		c.Colour *= 1.0 + 0.45 * smoothstep(0.1155, 0.1185, down) * step(down, 0.124);
		c.Colour = mix(c.Colour, c.Colour * 0.74, step(0.004, down) * step(down, 0.024));
		c.Colour *= 1.0 - 0.42 * smoothstep(max(0.0016, grain), 0.0, seam) * min(0.0016 / max(grain, 0.0016) + 0.25, 1.0);
		c.Colour *= 1.0 - 0.42 * creased;
		// Dirt of a long day: grey smears on the knuckles, the thumb and the hem.
		float dirt = smoothstep(0.50, 0.74, Fine(rest * 27.0 + 11.0) * 0.7 + mottle * 0.3);
		c.Colour = mix(c.Colour, vec3(0.040, 0.038, 0.032), dirt * 0.45);
		// The gripping side is black suede: the inside of the palm, and the fingers from their middle joints on.
		float grip = max(smoothstep(0.013, 0.005, h.x) * smoothstep(0.030, 0.020, h.z), smoothstep(0.030, 0.022, far)) * (1.0 - thumb * smoothstep(0.024, 0.028, far)) * step(down, 0.0);
		c.Colour = mix(c.Colour, vec3(0.0165, 0.0160, 0.0150) * (0.7 + 0.8 * mottle), grip);
		c.Colour = mix(c.Colour, vec3(0.34, 0.325, 0.27), piped * (1.0 - grip) * 0.85);
		// The maker's two bars on the back of the hand.
		vec2 badge = vec2(h.z * 0.92 - h.y * 0.39 - 0.030, h.y + h.z * 0.42 - 0.004);
		if (h.x > 0.036 && down < -0.012 && abs(badge.y) < 0.0095) {
			float slant = badge.x + badge.y * 0.5;
			c.Colour = mix(c.Colour, vec3(0.36, 0.19, 0.015), smoothstep(0.0024, 0.0019, abs(slant + 0.005)) * (0.6 + 0.4 * mottle));
			c.Colour = mix(c.Colour, vec3(0.30, 0.30, 0.28), smoothstep(0.0040, 0.0035, abs(slant - 0.004)) * (0.6 + 0.4 * mottle));
		}
		c.Rough = 0.92;
		c.Shine = 0.022;
	} else if (kind == 7) {
		bump = Fine(rest * 1300.0) * 0.0002 * smoothstep(0.001, 0.0004, grain) + Fine(rest * 160.0) * 0.0003;
		float worn = smoothstep(0.45, 0.8, Fine(rest * 34.0) * 0.6 + 0.4 * dust);
		c.Colour = mix(vec3(0.020, 0.020, 0.021), vec3(0.050, 0.048, 0.046), worn);
		float mark = smoothstep(0.0120, 0.0112, min(uv.y, 1.0367 - uv.y));
		c.Colour = mix(c.Colour, vec3(0.36, 0.215, 0.018) * (0.55 + 0.6 * dust), mark);
		// Suede goes smooth and pale where hands slide over it.
		float bare = smoothstep(0.50, 0.72, Fine(rest * vec3(17.0, 17.0, 17.0) + 5.0)) * (0.6 + 0.4 * worn) * (1.0 - mark);
		c.Colour += vec3(0.030, 0.029, 0.027) * bare;
		// Nicks through to the pale foam, and grey dust in the suede.
		float nick = smoothstep(0.72, 0.84, Fine(rest * vec3(210.0, 210.0, 120.0))) * smoothstep(0.55, 0.7, Fine(rest * 21.0 + 9.0)) * (1.0 - mark);
		c.Colour += vec3(0.060, 0.056, 0.050) * nick;
		c.Rough = mix(mix(0.85, 0.55, worn), 0.34, bare);
		// Two hands have lain at the same two places for years: there the nap is gone, dark and greasy, with a pale ragged end.
		float hand = abs(abs(uv.y - 0.5183) - 0.259) + 0.034 * (Fine(rest * 41.0 + 2.0) - 0.5);
		float held = smoothstep(0.098, 0.066, hand);
		float ragged = smoothstep(0.030, 0.0, abs(hand - 0.092)) * smoothstep(0.35, 0.65, Fine(rest * 95.0));
		c.Colour = mix(c.Colour, vec3(0.017, 0.016, 0.015) * (0.8 + 0.5 * worn), 0.75 * held) + vec3(0.062, 0.058, 0.051) * ragged;
		c.Rough = mix(c.Rough, 0.27 + 0.10 * dust, held);
		// The closed hand shuts out the light on both sides of itself.
		c.Colour *= 1.0 - 0.72 * smoothstep(0.098, 0.050, hand);
		// Greasy suede: the bright glass lies along it as one soft line, broken where the nap still stands.
		float greasy = smoothstep(0.34, 0.66, Fine(rest * 31.0 + 6.0) * 0.6 + Fine(rest * 88.0 + 1.0) * 0.4);
		c.Rough = clamp(mix(0.72, 0.50, greasy), 0.48, 0.72);
		float even = 0.80 + 0.30 * (Fine(rest * 190.0) - 0.5) + 0.25 * (greasy - 0.5);
		c.Colour = mix(c.Colour, mix(vec3(0.0215, 0.0211, 0.0206) * (0.85 + 0.30 * dust), vec3(0.36, 0.215, 0.018) * (0.55 + 0.6 * dust), mark) * (1.0 - 0.72 * smoothstep(0.098, 0.050, hand)), 0.8 * RIM);
		c.Rough = mix(c.Rough, 0.60 - 0.04 * greasy, RIM);
		c.Shine = 0.072 * mix(0.35 + 1.0 * greasy, even, RIM) * (1.0 - 0.8 * smoothstep(0.098, 0.050, hand));
		// Nap that was stroked this way and that: matt, light and dark in finger wide patches with grain in them. Only where the two hands
		// lie and slide is it worn off, there the hide is smooth and gleams.
		float smooth_ = smoothstep(0.170, 0.115, hand) * (1.0 - mark), nap = Fine(rest * vec3(47.0, 47.0, 60.0) + 7.0) * 0.55 + Fine(rest * 118.0 + 2.0) * 0.45;
		nap_ = mix(1.0, mix((0.45 + 1.10 * smoothstep(0.32, 0.68, nap)), 1.15, smooth_), SEWN);
		float pile = Fine(rest * 520.0) * 0.6 + Fine(rest * 290.0) * 0.4;
		c.Colour *= mix(1.0, mix((0.40 + 1.20 * smoothstep(0.32, 0.68, nap)) * (0.55 + 0.90 * pile), 0.80, smooth_), SEWN);
		c.Rough = mix(c.Rough, mix(0.86, 0.36, smooth_), SEWN);
		c.Shine *= mix(1.0, mix(0.30, 1.9, smooth_), SEWN);
		bump += SEWN * (1.0 - smooth_) * (0.0006 * nap + 0.00035 * pile);
		// Grease of gloves goes on past the places where they lie, and comes in blots on the rest: there the window stands in the hide.
		float grease_ = (1.0 - mark) * max(smoothstep(0.250, 0.130, hand), 0.75 * smoothstep(0.50, 0.66, Fine(rest * 19.0 + 21.0) * 0.7 + 0.3 * nap));
		c.Rough = mix(c.Rough, 0.29, grease_);
		c.Shine = mix(c.Shine, 0.165 * (0.6 + 0.8 * pile) * (1.0 - 0.8 * smoothstep(0.098, 0.050, hand)), grease_);
		c.Colour *= 1.0 - 0.35 * grease_;
		// Sewn shut on the inside with a thread that goes to and fro over the joint.
		float off_ = (uv.x - 0.19) * 0.10, wave_ = abs(fract(uv.y / 0.0120) - 0.5) * 4.0 - 1.0;
		float sewn_ = smoothstep(0.0013, 0.0005, abs(off_ - 0.0026 * wave_) * 0.62) * step(abs(off_), 0.0031);
		c.Colour *= 1.0 - 0.6 * SEWN * smoothstep(0.0016, 0.0004, abs(off_));
		c.Colour = mix(c.Colour, vec3(0.090, 0.088, 0.082), 0.8 * SEWN * sewn_);
	} else if (kind == 8) {
		// Its edges are rubbed to dull metal. They fade with distance, for a bright line thinner than a pixel breaks up.
		float bare = smoothstep(0.10, 0.62, wear * (0.35 + 1.3 * dust)) * mix(1.0, 0.55, smoothstep(0.0006, 0.0022, grain));
		// Dust and hands have made the box's black paint a brown grey, unevenly.
		float handled = smoothstep(0.30, 0.72, Fine(rest * 27.0 + 15.0) * 0.6 + Fine(rest * 74.0) * 0.4);
		c.Colour = mix(mix(vec3(0.027, 0.0274, 0.0280), vec3(0.060, 0.0585, 0.0540), handled), vec3(0.27), bare);
		c.Metal = 0.6 * bare;
		c.Rough = mix(0.36 + 0.1 * dust, 0.55, bare);
		// The wheel's own plate is painted dull black: only its rubbed edges show against the dark behind.
		if (free > 0.5) {
			c.Colour = mix(vec3(0.0062), vec3(0.17), min(bare * (0.9 + 1.0 * smoothstep(0.35, 0.65, Fine(rest * 37.0 + 8.0))), 1.0));
			c.Rough = max(c.Rough, 0.60);
			// Dirt of gloves has gathered in its corners: along the rims and round the screws, thick here and none there.
			float packed_ = smoothstep(0.80, 0.35, open) * smoothstep(0.34, 0.66, Fine(rest * 55.0 + 27.0) * 0.6 + 0.4 * Fine(rest * 230.0));
			float film_ = smoothstep(0.50, 0.74, Fine(rest * vec3(33.0, 41.0, 33.0) + 61.0) * 0.7 + 0.3 * Fine(rest * 170.0));
			c.Colour += vec3(0.0310, 0.0262, 0.0190) * (0.9 * packed_ + 0.35 * film_);
		}
		// Years of gloves: the black has gone grey in clouds and is chipped to the metal, and
		// dust sits in it.
		float cloud = Fine(rest * vec3(19.0, 23.0, 19.0) + 3.0) * 0.65 + Fine(rest * 61.0) * 0.35;
		float dull = free > 0.5 ? 0.60 : 1.0;
		c.Colour += vec3(0.0130, 0.0130, 0.0122) * smoothstep(0.42, 0.72, cloud) * dull;
		vec2 flat_ = rest.xy + rest.zz * vec2(0.31, 0.47);
		float chip = smoothstep(0.76, 0.82, Fine(rest * 270.0)) * smoothstep(0.50, 0.66, cloud) * smoothstep(0.0030, 0.0012, grain);
		c.Colour += vec3(0.120) * chip;
		c.Rough += 0.16 * smoothstep(0.42, 0.72, cloud);
		// Fingers in dirty gloves miss their switch: dull smears about as wide as a fingertip, thick here and none there.
		float smear = smoothstep(0.42, 0.82, Fine(vec3(flat_ * vec2(92.0, 64.0), 1.0))) * smoothstep(0.34, 0.70, Fine(vec3(flat_ * 15.0, 6.0)));
		c.Colour += vec3(0.050, 0.047, 0.039) * smear * (0.6 + 0.6 * dust) * dull;
		c.Rough += 0.14 * smear;
	} else if (kind == 9) {
		c.Colour = vec3(0.42, 0.42, 0.43) * (0.7 + 0.4 * dust);
		c.Metal = 1.0;
		c.Rough = 0.34;
	} else if (kind == 11) {
		c.Colour = vec3(0.62, 0.39, 0.15);
		c.Metal = 1.0;
		c.Rough = 0.33;
	} else if (kind == 5) {
		// The head's own frame: x across, y up, z back. Black over dark teal, two tan bands over the crown.
		vec3 h = rest - vec3(0.0, 1.13, 0.22);
		float side = abs(h.x), soft = max(grain * 0.7, 0.0006);
		c.Colour = mix(vec3(0.013, 0.014, 0.015), vec3(0.016, 0.027, 0.029), smoothstep(0.02, -0.05, h.y));
		float band = smoothstep(soft, -soft, abs(side - 0.054) - 0.011) + 0.6 * smoothstep(soft, -soft, abs(side - 0.074) - 0.0025);
		c.Colour = mix(c.Colour, vec3(0.150, 0.128, 0.086), min(band, 1.0) * smoothstep(0.045, 0.060, h.y));
		// Red from the chin's corner up to the back of the head, edged in tan, with a white chevron that points ahead.
		float line = (h.y + 0.128 - 0.66 * (h.z + 0.075) + 1.1 * max(h.z - 0.02, 0.0) * max(h.z - 0.02, 0.0)) * 0.83;
		float arrow = h.z + 0.092 - abs(h.y + 0.108) * 4.4;
		vec3 red = vec3(0.215, 0.011, 0.013) * (0.75 + 0.4 * dust);
		vec3 white = vec3(0.38, 0.37, 0.335) * (0.8 + 0.3 * dust);
		float far = soft * 4.5;
		vec3 livery = mix(red, vec3(0.012), smoothstep(-0.012 - far, -0.012 + far, arrow));
		livery = mix(livery, white, smoothstep(-far, far, arrow));
		livery = mix(livery, vec3(0.012), smoothstep(0.070 - far, 0.070 + far, arrow));
		livery = mix(livery, red, smoothstep(0.082 - far, 0.082 + far, arrow));
		c.Colour = mix(c.Colour, livery, smoothstep(soft, -soft, line));
		c.Colour = mix(c.Colour, vec3(0.16, 0.135, 0.09), smoothstep(0.0022 + soft, 0.0022 - soft, abs(line)));
		// Two slits to breathe through on each side of the chin.
		vec2 slit = vec2(abs(side - 0.078) - 0.0060, h.y + 0.101);
		float cut = max(abs(slit.x) - 0.0024, abs(slit.y) - 0.0130);
		if (h.z < -0.05) c = Cabin(mix(c.Colour, vec3(0.002), smoothstep(soft, -soft, cut)), 0.2, 0.05, 0.0);
		// A season of gravel and gloves: the lacquer is dulled in patches, dust lies on the crown, and small chips and rubs show
		// the pale shell.
		float rubbed_ = smoothstep(0.42, 0.74, Fine(h * vec3(21.0, 34.0, 21.0) + 4.0) * 0.65 + Fine(h * 90.0) * 0.35);
		float chips = smoothstep(0.78, 0.86, Fine(h * 330.0 + 2.0)) * smoothstep(0.45, 0.70, Fine(h * 31.0 + 7.0));
		float strokes = smoothstep(0.62, 0.80, Fine(vec3(h.y * 260.0 + h.z * 90.0, h.z * 34.0, h.x * 34.0))) * smoothstep(0.45, 0.70, Fine(h * 19.0 + 1.0));
		// Rain that dried on it left rings and dots.
		vec2 cell_ = vec2(atan(h.x, -h.z) * 0.13, h.y) * 105.0, at__ = fract(cell_) - 0.5;
		float which_ = Hash(vec3(floor(cell_), 19.0)), ring_ = abs(length(at__ - 0.30 * (vec2(which_, fract(which_ * 37.0)) - 0.5)) - 0.05 - 0.15 * fract(which_ * 91.0));
		c.Colour += SCUFFS * vec3(0.150, 0.145, 0.130) * step(0.60, which_) * smoothstep(0.10, 0.02, ring_) * smoothstep(0.0030, 0.0012, grain);
		c.Colour += vec3(0.060, 0.058, 0.052) * (0.9 * chips + mix(0.45, 4.2, SCUFFS) * strokes) + vec3(0.0095, 0.0090, 0.0078) * mix(1.0, 6.5, SCUFFS) * rubbed_ * (0.35 + 0.65 * smoothstep(-0.2, 0.9, n.y));
		c.Rough = 0.20 + 0.10 * dust + 0.42 * rubbed_ + 0.2 * strokes;
		c.Shine = 0.046 * (1.0 - 0.60 * rubbed_);
	} else if (kind == 32) {
		// The collar: quilted black cloth.
		bump = Fine(rest * vec3(60.0, 90.0, 60.0)) * 0.0022 + Fine(rest * 700.0) * 0.00012;
		c.Colour = vec3(0.020, 0.020, 0.021) * (0.8 + 0.4 * dust);
		c.Rough = 0.85;
		c.Shine = 0.025;
	} else if (kind == 6) {
		// Clear, coated and used: over what lies behind, the face or the wood past it, the windows stand in it, uneven
		// where it was wiped. Dust and dried drops catch the light.
		c = Cabin(vec3(0.004), 0.05, 0.0, 0.0);
		vec3 local = TurnBack(turn, i.View), own = rest - vec3(0.0, 1.124, 0.22);
		vec3 h = own / vec3(0.098, 0.118, 0.118), ahead = -local / vec3(0.098, 0.118, 0.118);
		float along = max(-dot(h, ahead) / dot(ahead, ahead), 0.0);
		float past = smoothstep(0.94, 1.02, length(h + ahead * along));
		float edge = pow(1.0 - clamp(dot(n, v), 0.0, 1.0), 4.0);
		vec2 q = vec2(atan(own.x, -own.z) * 0.14, own.y);
		// Where a cloth wiped it, the picture waves a little.
		vec3 off = vec3(Fine(vec3(q * 22.0, 3.0)), Fine(vec3(q * 22.0, 13.0)), Fine(vec3(q * 22.0, 23.0))) - 0.5;
		vec3 mirror = Mirrored(p, reflect(-v, normalize(n + off * 0.012)), 0.05, true);
		float dust_ = smoothstep(0.62, 0.86, Fine(own * 420.0)) * 0.6 + smoothstep(0.50, 0.9, Fine(own * 38.0));
		// Wiped with a wet glove: streaks that run round it, and spots where drops have dried.
		float smear = smoothstep(0.38, 0.78, Fine(vec3(q.x * 13.0 + q.y * 5.0, q.y * 95.0 - q.x * 22.0, 6.0)) * 0.7 + Fine(vec3(q * 30.0, 9.0)) * 0.3);
		// Fine scratches of dry wipes run across it in bows, each a hair wide, and are only seen near the light.
		float bow = Fine(vec3(q.x * 9.0, q.y * 7.0, 4.0)) * 6.0;
		float hair = smoothstep(0.045, 0.0, abs(Fine(vec3(q.x * 26.0 + bow, q.y * 210.0 + bow * 3.0, 7.0)) - 0.5)) * smoothstep(0.50, 0.72, Fine(vec3(q * 41.0, 12.0)));
		hair = max(hair, smoothstep(0.045, 0.0, abs(Fine(vec3(q.x * 170.0 + q.y * 120.0, q.y * 24.0 - q.x * 17.0, 15.0)) - 0.5)) * smoothstep(0.56, 0.74, Fine(vec3(q * 33.0, 22.0))));
		vec2 cell = q * 115.0, in_ = fract(cell) - 0.5;
		float own_ = Hash(vec3(floor(cell), 3.0)), spot = length(in_ - 0.28 * (vec2(own_, fract(own_ * 37.0)) - 0.5)) - 0.10 - 0.16 * fract(own_ * 91.0);
		float dried = step(0.62, own_) * smoothstep(0.16, 0.0, abs(spot)) * smoothstep(0.0040, 0.0018, grain);
		dust_ += 0.9 * smear + 1.1 * dried;
		// A few wet drops still hang on it: dark round the edge, with the sky upside down in the middle.
		vec2 wide_ = q * vec2(52.0, 46.0), at_ = fract(wide_) - 0.5;
		float which = Hash(vec3(floor(wide_), 11.0)), drop = length(at_ - 0.30 * (vec2(which, fract(which * 53.0)) - 0.5)) - 0.07 - 0.11 * fract(which * 29.0);
		float wet = step(0.72, which) * smoothstep(0.03, -0.02, drop), eye = step(0.72, which) * smoothstep(-0.02, -0.09, drop + 0.25 * (at_.y + 0.05));
		// Its coat gives back most of the bright sky and hardly anything of the dark.
		picture = Mirrored(p, -v, 0.05, true) * vec3(0.125, 0.150, 0.130) * past;
		picture = mix(picture, vec3(0.0), 0.45 * dot(mirror, vec3(0.333))) + mirror * mix(0.35, 1.0, dot(mirror, vec3(0.333))) * (0.52 + 0.48 * edge) * max(1.0 - 0.34 * dust_, 0.25) * 1.5;
		float light_ = dot(Lit(p, n, seen), vec3(0.333)) + 0.25 * dot(mirror, vec3(0.333));
		picture = picture * (1.0 - 0.55 * wet) + sky * gap * 0.050 * eye * (0.4 + 0.6 * smoothstep(-0.1, 0.5, n.y - n.z));
		picture += vec3(0.95, 1.0, 1.0) * light_ * (0.003 + 0.020 * dust_ + 0.11 * hair);
	} else if (kind == 10) {
		vec3 hues[4] = vec3[4](vec3(0.42, 0.012, 0.016), vec3(0.055, 0.06, 0.26), vec3(0.014), vec3(0.14));
		c = Cabin(hues[clamp(int(free + 0.5), 0, 3)] * (0.8 + 0.3 * dust), 0.38, 0.045, 0.0);
	} else if (kind == 12) {
		bump = Fine(rest * 420.0) * 0.0001 * smoothstep(0.0012, 0.0005, grain) + Fine(rest * vec3(9.0, 9.0, 16.0)) * 0.003;
		c.Colour = vec3(0.0125, 0.0124, 0.0122) * (0.8 + 0.4 * dust);
		picture = Haze(p);
		// Sewn across every hand's breadth.
		float hem = abs(fract(rest.z * 7.0) - 0.5) / 7.0;
		c.Colour *= mix(0.5, 1.0, smoothstep(0.0005, 0.0030, hem));
		bump -= 0.0025 * smoothstep(0.012, 0.0, hem);
		c.Rough = 0.9;
		c.Shine = 0.02;
	} else if (kind == 13) {
		// Bone paint over sheet steel, scratched and dusty low down.
		c.Colour = vec3(0.20, 0.205, 0.20) * (0.72 + 0.4 * dust);
		c.Colour = mix(c.Colour, vec3(0.06, 0.055, 0.045), smoothstep(0.75, 0.25, rest.y) * 0.7 * dust);
		c.Colour = mix(c.Colour, vec3(0.05), smoothstep(0.80, 0.86, Fine(rest * vec3(90.0, 420.0, 46.0)) * 0.8 + 0.2 * dust) * 0.5);
		c.Rough = 0.42;
	} else if (kind == 14) {
		c.Colour = vec3(0.02, 0.035, 0.015);
		// Out by the time the eye is behind the car: there a lamp is one bright dot in the rear window.
		glow = free > 0.5 ? 0.9 * smoothstep(3.0, 1.5, length(lighting.Eye.xyz - i.WorldPosition)) : 0.0;
	} else if (kind == 15) {
		// The rim runs into the colour below, and strokes finer than the picture grow faint instead of breaking up.
		// A marker's line is never quite straight, and swells where the hand slows down.
		vec2 bent = free < 0.1 ? 0.0085 * (vec2(Fine(rest * 210.0 + 3.0), Fine(rest * 210.0 + 31.0)) - 0.5) : vec2(0.0);
		float ink = texture(letters, uv + bent).r;
		if (free < 0.1) ink += 0.16 * (Fine(rest * 150.0 + 11.0) - 0.42);
		// Rubbed off where fingers go: strokes thin out and here and there one is gone.
		float gone = smoothstep(0.40, 0.66, Fine(rest * 310.0) * 0.40 + Fine(rest * 95.0) * 0.35 + Fine(rest * 34.0 + 3.0) * 0.25) * step(0.1, free);
		ink -= 0.10 * gone;
		// Light ink on black looks thinner than it is, so its strokes are drawn bolder.
		float edge_ = free > 0.03 ? 0.54 : 0.57;
		float soft = clamp(fwidth(uv.y) * 28.0, 0.02, 0.38);
		if (free > 0.03 && free < 0.1) soft *= 0.75;
		if (ink < edge_ - soft) discard;
		// The wheel's letters are paint under gloves: thin in patches, the T of the name half gone, the rest scraped at one side.
		bool painted_ = abs(free - 0.55) < 0.01;
		float left_ = 1.0, brown_ = 0.0;
		if (painted_) {
			vec2 cell_ = floor(uv * 8.0), in_ = fract(uv * 8.0);
			float ragged_ = Fine(rest * 640.0) * 0.45 + Fine(rest * 260.0 + 4.0) * 0.55;
			float thin_ = smoothstep(0.36, 0.60, Fine(rest * 78.0 + 21.0) * 0.6 + 0.4 * ragged_);
			left_ = mix(0.10, 0.85, thin_) * mix(0.55, 1.0, smoothstep(0.40, 0.47, ragged_ + 0.20 * thin_));
			if (cell_.y * 8.0 + cell_.x == 29.0) left_ *= mix(0.05, 1.0, smoothstep(0.10, -0.06, in_.y - 0.46 + 0.55 * (ragged_ - 0.5) + 0.35 * (in_.x - 0.5)));
			brown_ = smoothstep(edge_ + 0.22, edge_ - 0.02, ink) * (0.5 + 0.5 * ragged_);
			soft *= 0.8;
		}
		vec3 below = free < 0.1 ? vec3(0.24, 0.22, 0.15) : vec3(0.02);
		c.Colour = mix(below, (free < 0.1 ? vec3(0.020, 0.021, 0.025) * (0.6 + 0.8 * dust) : vec3(free) * (0.30 + 0.70 * dust) * (1.0 - 0.30 * gone)), smoothstep(edge_ - soft, edge_ + soft, ink));
		if (painted_) c.Colour = mix(vec3(0.0090, 0.0086, 0.0078), c.Colour * mix(vec3(0.80), vec3(0.44, 0.37, 0.27), 0.65 * brown_), left_);
		// Switches are read at night too: the legends have a weak light of their own.
		if (free > 0.1) picture = vec3(0.92, 1.0, 0.96) * LEGEND * (painted_ ? 0.42 * left_ * (1.0 - 0.5 * brown_) : 1.0) * free * (1.0 - 0.45 * gone) * smoothstep(edge_ - soft, edge_ + soft, ink);
		c.Rough = 0.7;
	} else if (kind == 16) {
		c.Colour = vec3(0.165, 0.154, 0.112) * (0.75 + 0.45 * Fine(rest * 160.0)) * (0.80 + 0.40 * Fine(rest * 46.0 + 9.0));
		// The list on the door was torn off the roll: ragged at both ends.
		if (rest.x < -0.60 && rest.y > 0.88 && abs(rest.z + 0.375) > 0.0555 - 0.0045 * Fine(vec3(rest.x * 420.0, sign(rest.z + 0.375) * 7.0, 3.0)) - 0.0050 * Fine(vec3(rest.x * 95.0, sign(rest.z + 0.375) * 5.0, 8.0))) discard;
		bump = Fine(rest * vec3(900.0, 200.0, 300.0)) * 0.00015;
		c.Rough = 0.7;
	} else if (kind == 17) {
		float weave = sin(uv.y * 2600.0) * smoothstep(0.0012, 0.0004, grain);
		bump = weave * 0.00012 + Fine(rest * 80.0) * 0.0006;
		c.Colour = vec3(0.19, 0.016, 0.019) * (0.7 + 0.5 * dust);
		c.Rough = 0.62;
	} else if (kind == 18) {
		c.Colour = vec3(0.014) * (0.8 + 0.5 * dust);
		c.Rough = 0.55;
	} else if (kind == 19) {
		c.Colour = vec3(0.018) * (0.8 + 0.4 * dust);
		c.Rough = 0.34;
		bump = Fine(rest * 300.0) * 0.0001;
	} else if (kind == 20) {
		c.Colour = vec3(0.011) * (0.8 + 0.4 * dust);
		c.Rough = 0.5;
		c.Shine = 0.03;
		if (p.y > 1.2) picture = Haze(p) * smoothstep(0.2, -0.5, n.y);
	} else if (kind == 21) {
		// Thin edges sink into what they lie on before they get finer than the picture, or they break up into dots.
		c.Colour = mix(vec3(0.20, 0.205, 0.205) * (0.55 + 0.7 * dust), vec3(0.045), smoothstep(0.0012, 0.0036, grain));
		c.Rough = 0.45;
	} else if (kind == 34) {
		// Black hide drawn over the dash, old and dusty: cushions of some millimetres, slack where it lies over the foam.
		float cells = mix(105.0, 128.0, FINER), hide = Hide(rest * cells), slack = Fine(rest * vec3(9.0, 26.0, 26.0) + 5.0), pores = Fine(rest * 420.0);
		// Its grain is only sharp where nobody leans: sleeves and cloths have polished the rest flat.
		float polished = smoothstep(0.28, 0.74, Fine(rest * vec3(4.2, 9.0, 9.0) + 31.0) * 0.75 + Fine(rest * vec3(17.0, 26.0, 26.0)) * 0.25);
		hide = mix(hide, 0.62, mix(0.85, 0.60, FINER) * polished);
		pores = mix(pores, 0.5, polished);
		bump = hide * 0.00013 * mix(1.0, 0.45, FINER) + pores * 0.00005 + slack * 0.0014 + Fine(rest * vec3(38.0, 60.0, 60.0)) * 0.0004;
		float patches = Fine(rest * vec3(11.0, 17.0, 17.0) + 21.0) * 0.6 + Fine(rest * 47.0) * 0.4;
		c.Colour = vec3(0.0150, 0.0153, 0.0156) * (0.80 + 0.19 * hide) * (0.88 + 0.24 * patches) + wear * 0.004 * hide;
		// Dust lies in drifts and in the creases; what a sleeve touches stays black.
		float lies = smoothstep(0.35, 0.95, n.y), drift = smoothstep(0.34, 0.74, Fine(rest * vec3(5.0, 9.0, 13.0) + 2.0) * 0.65 + 0.35 * patches);
		float specks = smoothstep(0.62, 0.90, Fine(rest * 330.0)) * (0.1 + 0.9 * drift) * (1.0 - 0.8 * polished);
		c.Colour += vec3(0.0066, 0.0062, 0.0053) * lies * (0.62 + 0.38 * drift * (1.25 - 0.5 * hide) + 0.35 * specks);
		// No cloth gets into the corner under the glass or behind the pillars: there the dust stays, thick and pale.
		float corner_ = max(smoothstep(-0.655, -0.735, rest.z + 0.061 * rest.x * rest.x), smoothstep(0.50, 0.66, abs(rest.x))) * smoothstep(0.30, 0.90, n.y);
		c.Colour += vec3(0.0110, 0.0103, 0.0088) * corner_ * (0.35 + 0.9 * Fine(rest * 57.0 + 4.0));
		// Before the glass it lies as a film, but for two bows where a sleeve went through it.
		float wiped = 0.0;
		for (int k = 0; k < 2; k++) {
			float bow_ = abs(length(rest.xz - (k == 0 ? vec2(0.02, -0.30) : vec2(0.40, -0.22))) - (k == 0 ? 0.335 : 0.415)) + 0.022 * (Fine(rest * vec3(24.0, 40.0, 40.0) + 3.0) - 0.5);
			wiped = max(wiped, smoothstep(0.040, 0.026, bow_) * smoothstep(0.20, 0.13, abs(rest.x - (k == 0 ? 0.06 : 0.42))));
		}
		float film = smoothstep(-0.52, -0.69, rest.z + 0.061 * rest.x * rest.x) * smoothstep(0.55, 0.95, n.y);
		c.Colour += DUST * vec3(0.0150, 0.0143, 0.0127) * film * (0.30 + 1.0 * smoothstep(0.25, 0.75, Fine(rest * vec3(11.0, 19.0, 19.0) + 9.0))) * (1.0 - 0.85 * wiped) * (1.0 + HANDLED * (1.5 * smoothstep(0.30, 0.70, 0.6 * Fine(rest * vec3(27.0, 46.0, 46.0) + 23.0) + 0.4 * Fine(rest * 140.0)) - 0.5));
		// Two hands have held on to the roll: four greasy fingers each, dragged down as they let go, none like the next.
		float print_ = 0.0;
		for (int k = 0; k < 8; k++) {
			float own = Hash(vec3(float(k), 5.0, 23.0));
			vec2 at = vec2(rest.x - (k < 4 ? -0.03 : 0.335) - 0.0225 * float(k % 4) - 0.004 * own, rest.y - rest.z * 0.8 - (k < 4 ? 1.355 : 1.372) - 0.012 * own - 0.006 * float((k % 4) * (3 - k % 4)));
			at.x -= 0.18 * at.y;
			float drag = smoothstep(0.0078, 0.0020, abs(at.x)) * smoothstep(0.012, 0.004, at.y) * smoothstep(-0.045 - 0.02 * own, -0.006, at.y);
			print_ = max(print_, drag * (0.35 + 0.65 * own));
		}
		print_ *= 0.15 + 0.55 * smoothstep(0.35, 0.65, Fine(rest * 83.0 + 5.0));
		// The palms beside them left broad dull smears, and boxes went over the edge: some long scratches, no two alike.
		vec2 over = vec2(rest.x, rest.y - rest.z * 0.8);
		float palm = smoothstep(0.50, 0.72, Fine(vec3(over.x * 15.0 + over.y * 6.0, over.y * 34.0 - over.x * 9.0, 71.0)) * 0.7 + Fine(vec3(over * 58.0, 73.0)) * 0.3);
		float cuts = 0.0;
		for (int k = 0; k < 6; k++) {
			float a_ = Hash(vec3(float(k), 3.0, 41.0)), b_ = Hash(vec3(float(k), 7.0, 43.0)), c_ = Hash(vec3(float(k), 11.0, 47.0));
			vec2 from_ = vec2(-0.08 + 0.115 * float(k) + 0.04 * a_, 1.225 + 0.135 * b_), way_ = (0.022 + 0.060 * c_) * vec2(cos((a_ - 0.5) * 1.7), sin((a_ - 0.5) * 1.7));
			float t_ = clamp(dot(over - from_, way_) / dot(way_, way_), 0.0, 1.0), wide_ = max(0.0010 + 0.0006 * b_, grain * 0.9);
			cuts = max(cuts, smoothstep(wide_ * 1.6, wide_ * 0.4, length(over - from_ - way_ * t_ - 0.0035 * (c_ - 0.5) * vec2(0.0, 1.0) * sin(t_ * 3.0))) * min(0.0016 / wide_, 1.0) * (0.35 + 0.65 * c_) * smoothstep(0.0, 0.2, t_));
		}
		c.Colour = c.Colour * (1.0 + MARKS * (0.22 * (palm - 0.45) - 0.30 * print_)) + MARKS * vec3(0.030, 0.029, 0.027) * cuts * smoothstep(0.30, 0.60, Fine(rest * 120.0 + 13.0));
		// Scratches along the roll, where boxes and buckles were dragged over it.
		float roll = smoothstep(0.93, 0.62, n.y) * smoothstep(0.05, 0.30, n.y);
		float scratch = smoothstep(0.035, 0.0, abs(Fine(vec3(rest.x * 14.0 + 3.0, (rest.y - rest.z) * 130.0 + rest.x * 21.0, 51.0)) - 0.5)) * smoothstep(0.58, 0.72, Fine(rest * vec3(13.0, 29.0, 29.0) + 8.0)) * smoothstep(0.0030, 0.0012, grain);
		c.Colour += vec3(0.0300, 0.0290, 0.0270) * scratch * (0.25 + 0.75 * roll);
		// Knees, helmets and spanners struck the roll and the face below: dull rubbed places without an edge.
		float struck = smoothstep(0.52, 0.78, Fine(vec3(rest.x * 9.0, (rest.y + rest.z * 0.6) * 17.0, 2.5)) * 0.7 + 0.3 * patches);
		c.Colour += vec3(0.0040, 0.0039, 0.0037) * struck * smoothstep(0.98, 0.70, n.y) * (0.4 + 0.6 * hide);
		float sewn = abs(rest.z + 0.585 + 0.05 * rest.x * rest.x), seen_ = smoothstep(0.0060, 0.0025, grain);
		bump -= 0.0020 * smoothstep(0.0050, 0.0, sewn) * seen_;
		c.Colour *= 1.0 - 0.45 * smoothstep(0.0035, 0.0008, sewn) * seen_;
		float thread = smoothstep(max(0.0011, grain * 0.7), 0.0004, abs(sewn - 0.0055)) * min(0.0010 / max(grain, 0.0010), 1.0);
		c.Colour += vec3(0.055, 0.054, 0.050) * thread * mix(0.6, step(0.32, fract(rest.x * 160.0)), smoothstep(0.0024, 0.0012, grain));
		// The grain pressed into the hide. What lies flat has it longer away from the eye, or it is finer than the picture there. Dust sits between its knobs.
		float flatly_ = smoothstep(0.80, 0.97, n.y), knob_ = mix(Hide(rest * 170.0) * 0.65 + Hide(rest * 98.0 + 7.0) * 0.35, 0.20 + 0.68 * (Hide(rest * vec3(190.0, 190.0, 74.0)) * 0.6 + Hide(rest * vec3(110.0, 110.0, 43.0) + 7.0) * 0.4), flatly_);
		c.Colour *= 0.35 + 0.95 * knob_;
		c.Colour += vec3(0.0130, 0.0124, 0.0108) * (1.0 - knob_) * (0.35 + 0.65 * drift) * smoothstep(-0.1, 0.6, n.y);
		// Dust thick enough to be seen lies in the corners, and stands as a ridge where a wipe ended.
		c.Colour += vec3(0.0260, 0.0246, 0.0212) * corner_ * smoothstep(0.30, 0.75, Fine(rest * vec3(23.0, 41.0, 41.0) + 44.0) * 0.6 + 0.4 * Fine(rest * 190.0));
		// The roll and the face below were wiped too, in a hurry: the arm's bows are clean, a grey film stays between them.
		float film_ = 1.0;
		for (int k = 0; k < 4; k++) {
			vec2 to_ = vec2(rest.x, rest.y - 0.8 * rest.z) - vec2(0.03 + 0.21 * float(k), 1.085 + 0.030 * float((k * 3) % 4));
			float off_ = abs(length(to_) - 0.205 - 0.018 * float(k % 3)) + 0.026 * (Fine(rest * vec3(19.0, 31.0, 31.0) + float(k)) - 0.5);
			film_ = min(film_, smoothstep(0.024, 0.040, off_));
		}
		c.Colour += vec3(0.0560, 0.0533, 0.0467) * film_ * smoothstep(0.98, 0.75, n.y) * (0.25 + 0.95 * smoothstep(0.30, 0.72, Fine(rest * vec3(13.0, 21.0, 21.0) + 37.0) * 0.6 + 0.4 * Fine(rest * 73.0))) * (1.2 - 0.6 * knob_);
		float ridge_ = 0.0;
		for (int k = 0; k < 2; k++) {
			float bow_ = abs(length(rest.xz - (k == 0 ? vec2(0.02, -0.30) : vec2(0.40, -0.22))) - (k == 0 ? 0.335 : 0.415)) + 0.022 * (Fine(rest * vec3(24.0, 40.0, 40.0) + 3.0) - 0.5);
			ridge_ = max(ridge_, smoothstep(0.008, 0.002, abs(bow_ - 0.042)) * smoothstep(0.22, 0.14, abs(rest.x - (k == 0 ? 0.06 : 0.42))));
		}
		ridge_ *= film * smoothstep(0.35, 0.60, Fine(rest * 66.0 + 19.0));
		c.Colour += vec3(0.0280, 0.0265, 0.0235) * ridge_ + vec3(0.0110, 0.0105, 0.0092) * film * (1.0 - wiped);
		// Rubbed smooth on top, so the low sky lies on it as a sheen that shifts with every bump.
		c.Rough = 0.82 - 0.10 * wear - 0.06 * hide + 0.08 * drift * lies - 0.10 * polished - 0.14 * print_;
		c.Shine = 0.030 + 0.012 * polished + 0.020 * print_;
		// Where it is polished the windows stand in it, faint and drawn out.
		vec3 flat_ = normalize(n + 0.007 * (vec3(slack, 0.5, Fine(rest * vec3(13.0, 20.0, 20.0))) - 0.5));
		// The low sky lies on the hide as a broad sheen, strong under the glass and spent before it reaches the driver. It shows
		// what the dull light hides: dust kills it, a sleeve's bow and rubbed places take more of it, cuts and creases break it.
		float clean = mix(1.0 - 0.42 * film * smoothstep(0.25, 0.75, Fine(rest * vec3(11.0, 19.0, 19.0) + 9.0)), 1.45, wiped * film) * (1.0 - 0.6 * ridge_);
		clean *= (0.78 + 0.30 * polished + 0.4 * print_) * (1.0 - 0.45 * corner_) * (0.72 + 0.50 * hide) * (0.20 + 1.10 * knob_) * (1.0 - 0.7 * cuts) * (0.95 + 0.10 * palm) * mix(0.14, 0.68, smoothstep(-0.44, -0.70, rest.z + 0.061 * rest.x * rest.x));
		// A cloth has left faint broad strokes, most of them along the dash. Any stronger they hide the window's shape.
		float strokes_ = Fine(vec3(rest.x * 5.2 + rest.z * 3.0, rest.z * 21.0 - rest.x * 3.4, 83.0)) * 0.6 + Fine(vec3(rest.x * 13.0 - rest.z * 6.0, rest.z * 58.0 + rest.x * 9.0, 87.0)) * 0.4;
		clean *= mix(0.86, 1.10, smoothstep(0.32, 0.66, strokes_));
		c.Colour += vec3(0.0022, 0.0021, 0.0018) * smoothstep(0.50, 0.34, strokes_) * lies * (0.4 + 0.6 * patches);
		// Dust, fluff and hairlines stand up into that flat light and glitter against it.
		float hairs = smoothstep(0.050, 0.0, abs(Fine(vec3(rest.x * 95.0 + rest.z * 40.0, rest.z * 21.0 - rest.x * 9.0, 61.0)) - 0.5)) * smoothstep(0.52, 0.68, Fine(rest * vec3(15.0, 21.0, 21.0) + 14.0)) * smoothstep(0.0034, 0.0014, grain);
		clean += (0.85 * hairs + 0.60 * specks) * smoothstep(0.30, 0.80, n.y) + 0.9 * scratch * (0.25 + 0.75 * roll);
		picture = Mirrored(p, reflect(-v, flat_), 0.40, false) * (0.004 + SHEEN * pow(1.0 - clamp(dot(flat_, v), 0.0, 1.0), 4.0)) * clean * open;
		// Close to the glass the low part of the windscreen lies in it: the wood as a soft dark strip with its tops, going by.
		float back_ = rest.z + 0.735 + 0.061 * rest.x * rest.x;
		float tops_ = 0.040 + 0.040 * Noise(vec3(rest.x * 7.0 + travel * 0.045, 4.0, 1.0)) + 0.020 * Noise(vec3(rest.x * 25.0 + travel * 0.16, 9.0, 3.0));
		picture *= 1.0 - 0.42 * smoothstep(tops_ + 0.014, tops_ - 0.014, back_) * smoothstep(0.4, 0.9, n.y);
		// Two outlets for the glass, let into the cloth. Finer than the picture they widen and pale instead of breaking up.
		float across_ = max(abs(rest.x - 0.015) - 0.155, 0.0), other = max(abs(rest.x - 0.415) - 0.170, 0.0);
		float lies_ = rest.z + 0.655 + 0.061 * rest.x * rest.x, step_ = fwidth(rest.z);
		float wide = max(0.0055, step_ * 1.2);
		float groove = smoothstep(wide * 1.4, wide * 0.6, abs(lies_)) * min(0.0055 / wide, 1.0) * smoothstep(0.008, 0.0, min(across_, other)) * step(0.88, rest.y);
		c.Colour *= 1.0 - 0.85 * groove;
		c.Colour += vec3(0.0340, 0.0320, 0.0273) * groove * smoothstep(0.42, 0.70, Fine(rest * vec3(61.0, 40.0, 40.0) + 29.0));
		c.Shine *= 1.0 - groove;
		picture *= 1.0 - 0.92 * groove;
		// Thin webs bridge the outlets and catch the light.
		float web = smoothstep(max(0.0030, grain * 1.2), 0.0010, abs(fract(rest.x / 0.058) - 0.5) * 0.058) * min(0.0030 / max(grain, 0.0011), 1.0);
		c.Colour += vec3(0.100, 0.102, 0.104) * web * groove;
		// The lip behind an outlet is bent up and worn pale.
		float lip = smoothstep(wide * 0.9, wide * 0.2, abs(lies_ + wide * 1.3)) * min(0.0040 / wide, 1.0) * smoothstep(0.008, 0.0, min(across_, other)) * step(0.88, rest.y);
		c.Colour += vec3(0.012) * lip;
		// What the outlets blow out lies round them.
		float blown = smoothstep(0.034, 0.004, abs(lies_ + 0.004)) * smoothstep(0.030, 0.0, min(across_, other)) * step(0.88, rest.y) * (1.0 - groove);
		c.Colour += HANDLED * vec3(0.0300, 0.0284, 0.0245) * blown * smoothstep(0.25, 0.80, Fine(rest * vec3(34.0, 60.0, 60.0) + 17.0) * 0.6 + 0.4 * Fine(rest * 170.0));
		// The hide is in two pieces, joined between the outlets: a dull dent over the crest with a soft crease in it.
		float joint_ = rest.x - 0.207 - 0.0024 * (Noise(vec3(rest.y * 30.0, rest.z * 30.0, 4.0)) - 0.5), wide_ = max(0.0030, fwidth(rest.x) * 1.3);
		laid_ -= (0.36 * min(0.0040 / wide_, 1.0) * exp(-joint_ * joint_ / (wide_ * wide_)) + 0.14 * exp(-joint_ * joint_ / 0.00020)) * smoothstep(0.823, 0.878, rest.y);
		// Metres up the skin of the roll, near enough, where the lead and the screws are.
		float up_ = rest.y - 0.8 * rest.z;
		if (abs(up_ - 1.3375) < 0.0145) for (int k = 0; k < 3; k++) {
			vec2 on_ = vec2(rest.x - (k == 0 ? -0.085 : k == 1 ? 0.176 : 0.238), (up_ - 1.3375) / 1.02) / 0.0066;
			float from_ = length(on_), head_ = smoothstep(1.16, 0.80, from_);
			laid_ += head_ * (0.44 + 0.40 * clamp(0.75 * on_.y - 0.25 * on_.x, -1.0, 1.0) - 0.45 * smoothstep(0.36, 0.10, from_)) - 0.34 * exp(-pow((from_ - 1.22) / 0.28, 2.0)) * (1.0 - head_);
		}
		// The lead and the scraps of tape that hold it touch the hide: the glass is before them, so their shade falls towards the seats.
		if (abs(up_ - 1.295) < 0.080) {
			float share_ = (rest.x + 0.231) / 0.728, under_ = (1.3100 - 0.0129 * sin(share_ * 13.0) - 0.0113 * share_ - 0.0222 * share_ * share_ - up_) / 1.09;
			float shade_ = (under_ < 0.0 ? exp(-under_ * under_ / 0.000020) : exp(-under_ / 0.0085)) * smoothstep(-0.01, 0.01, share_) * smoothstep(1.01, 0.99, share_);
			const vec4 SCRAPS[4] = vec4[4](vec4(-0.2164, 1.3062, 0.942, 0.334), vec4(0.0114, 1.3161, 0.992, 0.129), vec4(0.2546, 1.2839, 0.997, -0.079), vec4(0.4861, 1.2750, 0.951, -0.308));
			for (int k = 0; k < 4; k++) {
				vec2 to_ = vec2(rest.x - SCRAPS[k].x, (SCRAPS[k].y - up_) / 1.09 - 0.0025), cs_ = SCRAPS[k].zw;
				vec2 past_ = abs(vec2(to_.x * cs_.x + to_.y * cs_.y, to_.y * cs_.x - to_.x * cs_.y)) - vec2(0.0115, 0.0305);
				shade_ = max(shade_, 0.85 * smoothstep(0.0095, 0.0, length(max(past_, 0.0))));
			}
			laid_ *= 1.0 - 0.62 * shade_;
		}
		// A paper label, yellowed and rubbed, with one corner gone. Its ink reads DEMIST over a grey line.
		vec2 on_ = vec2(rest.x - 0.535 + 0.03 * (rest.y - 0.828), 0.828 - rest.y + 0.035 * (rest.x - 0.535)), half_ = vec2(0.0290, 0.0105);
		vec2 tag = on_ / half_ * 0.5 + 0.5;
		float worn_ = Fine(rest * 170.0 + 2.0), ink = 0.0;
		const float WORD[6] = float[6](13.0, 14.0, 22.0, 18.0, 28.0, 29.0);
		for (int k = 0; k < 6; k++) ink = max(ink, Letter(tag, vec2(0.09 + 0.135 * float(k), 0.10), vec2(0.150, 0.56), WORD[k], 0.45));
		ink = max(ink, 0.7 * step(abs(tag.x - 0.42), 0.32) * step(abs(tag.y - 0.80), 0.045));
		vec2 out__ = abs(on_) - half_;
		// It tears at its edges only, so the word stays whole.
		float rim_ = smoothstep(-0.0030, -0.0008, max(out__.x, out__.y));
		float paper = smoothstep(0.0006, -0.0006, max(max(out__.x, out__.y), on_.x - on_.y - 0.0310 + 0.004 * (worn_ - 0.5))) * step(-0.52, rest.z) * LABEL;
		c.Colour = mix(c.Colour, mix(vec3(0.105, 0.100, 0.083) * (0.60 + 0.55 * worn_), vec3(0.022), 0.92 * ink * smoothstep(0.15, 0.35, worn_ + 0.15)), paper * (1.0 - rim_ * smoothstep(0.50, 0.62, Fine(rest * 95.0 + 31.0))));
	} else if (kind == 35) {
		c.Colour = mix(vec3(0.030), vec3(0.008), smoothstep(0.0010, 0.0024, grain));
		c.Rough = 0.6;
		c.Shine = 0.04 * smoothstep(0.0024, 0.0010, grain);
		// The fan has blown dust on the slats for years.
		c.Colour += HANDLED * vec3(0.046, 0.043, 0.036) * smoothstep(-0.1, 0.7, n.y) * (0.3 + 0.9 * Fine(rest * 130.0));
	} else if (kind == 22) {
		c = Cabin(vec3(0.004), 0.9, 0.0, 0.0);
	} else if (kind == 23) {
		c.Colour = vec3(0.022, 0.0225, 0.024) * (0.8 + 0.4 * dust);
		c.Rough = 0.42;
	} else if (kind == 24) {
		// Grey hammer paint over sheet steel: cooler than what is plastic, dark, with the windows as long soft lines in its gloss.
		bump = Fine(rest * 240.0) * 0.00012 * smoothstep(0.0032, 0.0014, grain);
		c.Colour = vec3(0.021, 0.023, 0.026) * (0.8 + 0.4 * dust);
		c.Rough = 0.28;
		c.Shine = 0.24;
	} else if (kind == 25) {
		c.Colour = vec3(0.034, 0.035, 0.037) * (0.65 + 0.7 * dust) + 0.016 * smoothstep(0.55, 0.75, Fine(rest * 140.0));
		// Each key is greasy where a finger lands and grey round it.
		float pressed = smoothstep(0.40, 0.75, Fine(rest * 105.0 + 3.0));
		c.Colour += vec3(0.024, 0.023, 0.019) * pressed;
		c.Rough = 0.50 + 0.15 * pressed;
	} else if (kind == 26) {
		c.Colour = vec3(0.013) * (0.8 + 0.5 * dust);
		c.Rough = 0.33;
	} else if (kind == 27) {
		vec3 hues[4] = vec3[4](vec3(0.30, 0.02, 0.02), vec3(0.30, 0.17, 0.01), vec3(0.03, 0.07, 0.25), vec3(0.20, 0.20, 0.19));
		c = Cabin(hues[clamp(int(free + 0.5), 0, 3)], 0.3, 0.05, 0.0);
	} else if (kind == 28) {
		bump = Fine(rest * 90.0) * 0.001;
		c.Colour = mix(vec3(0.020), vec3(0.060, 0.052, 0.040), smoothstep(0.45, 0.8, Fine(rest * 9.0))) * (0.7 + 0.5 * dust);
		c.Rough = 0.7;
		if (free > 0.5) {
			// Bare tread plate under the feet: short raised bars that lie crosswise by turns, bright where heels turn, mud between.
			vec2 at_ = vec2(rest.x, rest.y * 1.25) / 0.034, cell_ = floor(at_), in_ = fract(at_) - 0.5;
			float way_ = mod(cell_.x + cell_.y, 2.0) * 2.0 - 1.0, long_ = (in_.x + way_ * in_.y) * 0.707, wide_ = (in_.x - way_ * in_.y) * 0.707;
			float bar_ = smoothstep(0.05, -0.05, abs(wide_) - 0.125 * (1.0 - 5.0 * long_ * long_));
			float trodden = smoothstep(0.35, 0.70, Fine(rest * vec3(8.0, 11.0, 8.0) + 3.0) * 0.7 + 0.3 * dust);
			c.Colour = mix(vec3(0.030, 0.028, 0.025), vec3(0.048, 0.044, 0.037), dust) * (0.55 + 0.6 * trodden) + 0.130 * bar_ * (0.25 + 0.75 * trodden);
			bump = 0.0016 * bar_;
			c.Rough = 0.5;
			if (free > 1.5) {
				// The pads: dull cast metal, polished a little where soles press.
				bump = 0.0;
				c.Colour = vec3(0.072, 0.070, 0.066) * (0.6 + 0.9 * trodden) * (0.7 + 0.6 * dust);
			}
		}
	} else if (kind == 29) {
		bump = Fine(rest * 80.0) * 0.0012 + Fine(rest * 600.0) * 0.0002;
		c.Colour = vec3(0.016) * (0.8 + 0.4 * dust);
		c.Rough = 0.9;
		c.Shine = 0.02;
	} else if (kind == 30) {
		c.Colour = vec3(0.15, 0.155, 0.15) * (0.6 + 0.6 * dust);
		c.Rough = 0.42;
	} else if (kind == 31) {
		// Nobody sees this light: the figures' pane covers it. The upscaler forgets sooner where what is drawn last differs
		// much from what lies behind it, and an old figure would stand under the new one for a third of a second.
		picture = vec3(6.0 / DARK);
	} else if (kind == 36) {
		c = Cabin(vec3(0.010, 0.011, 0.014), 0.12, 0.05, 0.0);
		// Wiped with a glove a hundred times: grease in bows and dust in the corners, which dims the figures and takes the
		// light of the windscreen.
		float grease = Fine(vec3(length(uv - vec2(1.4, 1.9)) * 13.0, uv.x * 2.5, 3.0)) * 0.6 + Fine(vec3(uv * vec2(9.0, 6.0), 8.0)) * 0.4;
		vec2 rim_ = min(uv, 1.0 - uv) * vec2(1.6, 1.0);
		float dirty = 0.75 * smoothstep(0.42, 0.72, grease) + 0.8 * smoothstep(0.16, 0.0, min(rim_.x, rim_.y)) * (0.4 + 0.6 * dust) + 0.5 * smoothstep(0.70, 0.88, Fine(vec3(uv * vec2(80.0, 50.0), 5.0)));
		picture = Display(uv) * (1.0 - 0.20 * min(dirty, 1.0));
		// The figures shine through a thick pane: a little less light than their own, by place more or less of it.
		picture *= 0.60 + 0.38 * smoothstep(0.32, 0.68, 0.65 * Noise(vec3(uv * vec2(3.2, 2.4), 31.0)) + 0.35 * grease);
		// The housing stands over the pane and shades it along its upper edge and the one towards the window.
		picture *= mix(0.55, 1.0, smoothstep(0.0, 0.055, uv.y)) * mix(0.70, 1.0, smoothstep(0.0, 0.030, uv.x));
		// The windscreen lies in the cover glass, over the figures too: a broad slanting sheet from the upper right, its near side
		// ragged with the trees that go by, spent towards the lower edge. It slides as the car turns. The rest of the pane keeps a
		// thin veil, so its black is never quite black.
		float wood_ = Noise(vec3(uv.x * 11.0 + travel * 0.05, uv.y * 5.0, 5.0)) - 0.5;
		float near_ = uv.x - 0.500 + 0.34 * uv.y - 3.0 * glide - 0.060 * wood_;
		float sheet_ = smoothstep(-0.050, 0.045, near_) * mix(1.0, 0.38, smoothstep(0.12, 0.46, near_)) * smoothstep(1.10, 0.20, uv.y) * smoothstep(0.04, 0.20, uv.y);
		picture += sky * min(sqrt(gap), 1.1) * (0.0200 + 0.0100 * min(dirty, 1.0) + 0.175 * sheet_ * (0.80 + 0.40 * min(dirty, 1.0)));
		c.Colour += vec3(0.034, 0.034, 0.032) * dirty;
		c.Rough += 0.16 * dirty;
	} else if (kind == 37) {
		// Threads along and across, grime rolled into the edges, and the silver rubbed off in places.
		bump = Fine(rest * 130.0) * 0.0010 + Fine(rest * 620.0) * 0.00012;
		float worn_ = smoothstep(0.42, 0.66, Fine(rest * vec3(120.0, 160.0, 120.0)) * 0.6 + 0.4 * dust);
		vec3 silver = free > 1.5 ? vec3(0.255, 0.262, 0.262) : vec3(0.118, 0.121, 0.122);
		c.Colour = free > 0.5 && free < 1.5 ? vec3(0.052, 0.050, 0.045) * (0.7 + 0.6 * dust) : mix(silver, 0.38 * silver, 0.75 * worn_);
		c.Rough = 0.62;
		if (free > 1.5) {
			// Wound on by hand over soft foam: it lies in slanting folds, each a sharp back with a shaded side, and laps over itself.
			vec2 at_ = vec2(uv.x * 0.14, uv.y);
			float fold_ = Fine(vec3(at_.x * 15.0 + at_.y * 30.0, at_.y * 50.0 - at_.x * 22.0, 5.0)) - 0.5, small = Fine(vec3(at_.x * 40.0 - at_.y * 50.0, at_.y * 105.0 + at_.x * 25.0, 11.0)) - 0.5;
			float back_ = exp(-fold_ * fold_ / 0.030), little = exp(-small * small / 0.020);
			float lap = fract((at_.y + 0.09 * at_.x) / 0.0215);
			bump += SEWN * (0.0030 * back_);
			c.Colour *= 1.0 + SEWN * (0.22 * back_ + 0.08 * little - 0.10 - 0.30 * smoothstep(0.0, 0.06, fold_) * smoothstep(0.20, 0.06, fold_) - 0.34 * smoothstep(0.09, 0.0, min(lap, 1.0 - lap)));
		}
	} else if (kind == 33) {
		c.Colour = vec3(0.022, 0.023, 0.025) * (0.8 + 0.4 * dust);
		c.Rough = 0.4;
	}

	// Whoever reaches for a switch in the dark finds the plate beside it first: round and under each one the black is grey with
	// fingers, dull in the middle of a print and shiny at its edge.
	if ((kind == 8 || kind == 23 || kind == 25) && HANDLED > 0.0) {
		vec3 off_ = rest - vec3(0.080, 0.697, -0.335);
		vec2 at_ = vec2(dot(off_, vec3(0.9902, -0.0319, 0.1359)), dot(off_, vec3(0.0842, 0.9130, -0.3992)));
		if (abs(at_.x) < 0.092 && abs(at_.y) < 0.146 && abs(dot(off_, off_) - dot(at_, at_)) < 0.0012) {
			float print_ = 0.0;
			for (int k = 0; k < 11; k++) {
				vec2 of_ = k < 3 ? vec2(-0.058 + 0.057 * float(k), 0.102) : vec2(-0.052 + 0.036 * mod(float(k - 3), 4.0), k < 7 ? 0.018 : -0.029);
				for (int j = 0; j < 2; j++) {
					float a_ = Hash(vec3(float(k), float(j), 81.0)), b_ = Hash(vec3(float(k), float(j), 87.0));
					vec2 to_ = at_ - of_ - vec2((a_ - 0.5) * 0.030, -0.010 - 0.020 * b_);
					to_ = vec2(to_.x + 0.5 * (a_ - 0.5) * to_.y, to_.y * 0.62);
					float far = length(to_) / (k < 3 ? 0.0100 : 0.0072);
					print_ = max(print_, smoothstep(1.15, 0.80, far) * (0.55 + 0.45 * smoothstep(0.3, 0.9, far)) * (0.45 + 0.55 * b_));
				}
			}
			print_ *= 0.45 + 0.75 * Fine(rest * vec3(240.0, 90.0, 90.0));
			c.Colour += HANDLED * vec3(0.075, 0.071, 0.062) * print_ * (1.0 - 0.8 * c.Metal);
			c.Rough = mix(c.Rough, 0.52, 0.6 * print_);
		}
	}
	// Mud comes in on boots and gloves: thick low down by the sill, in splashes and wiped streaks on the door's cap and the tube.
	if ((kind == 0 || kind == 1 || kind == 13 || kind == 24) && rest.x < -0.45 && rest.z < 0.45) {
		float height_ = kind == 13 || kind == 24 ? smoothstep(0.78, 0.36, rest.y) : (kind == 1 ? 0.05 * smoothstep(0.36, 0.10, abs(rest.z + 0.24)) : 0.0);
		float drops = Fine(rest * 74.0 + 6.0) * 0.55 + Fine(rest * 23.0 + 9.0) * 0.45, streak = Fine(rest * vec3(38.0, 26.0, 30.0) + 15.0);
		float mud = smoothstep(0.03, 0.10, max(drops - 0.72, 0.8 * (streak - 0.76)) + 0.30 * height_) * step(0.001, height_) * (kind == 1 ? 0.35 : 1.0);
		c.Colour = mix(c.Colour, vec3(0.074, 0.058, 0.041) * (0.65 + 0.6 * dust), 0.80 * mud);
		c.Rough = mix(c.Rough, 0.95, mud);
		c.Shine = mix(c.Shine, 0.02, mud);
		c.Metal *= 1.0 - mud;
		bump += 0.0007 * mud * (0.5 + drops);
	}
	if (kind == 0 || kind == 1 || kind == 8 || (kind >= 23 && kind <= 26) || kind == 33) {
		// Grey road dust lies where no sleeve wipes it off, in corners and on what faces up, in some places and not in others.
		float patchy = smoothstep(0.30, 0.70, Fine(rest * vec3(9.0, 14.0, 9.0) + 7.0) * 0.7 + 0.3 * dust);
		float corner = smoothstep(0.62, 0.22, open) * (0.35 + 0.65 * smoothstep(-0.2, 0.7, n.y)) + 0.45 * smoothstep(0.55, 0.95, n.y);
		float lain = min(corner, 1.0) * patchy;
		// On the cap an arm wipes the cushions, and dust stays in the creases and in specks: evenly, with no clouds in it.
		if (pressed_ >= 0.0) lain = min(corner, 1.0) * (0.30 + 0.34 * (1.0 - pressed_) + 0.45 * smoothstep(0.60, 0.80, Fine(rest * 330.0)));
		c.Colour = mix(c.Colour, vec3(0.060, 0.056, 0.046) * (0.5 + 1.0 * dust), 0.75 * lain * (1.0 - c.Metal));
		c.Rough = mix(c.Rough, 0.85, 0.7 * lain);
		// The paint of an edge goes first, but not all along it.
		if (kind != 8) {
			float rubbed = smoothstep(0.35, 0.85, wear * (0.45 + 0.9 * patchy)) * mix(1.0, 0.4, smoothstep(0.0008, 0.0026, grain));
			c.Colour += vec3(0.085, 0.084, 0.079) * rubbed * (0.5 + dust);
		}
	}

	n = Bumped(n, p, bump);
	if (dot(n, v) < 0.02) n = normalize(n + v * (0.02 - dot(n, v)));
	float facing = clamp(dot(n, v), 0.0, 1.0);
	vec3 base = mix(vec3(c.Shine), c.Colour, c.Metal);
	vec3 fresnel = base + (max(vec3(1.0 - c.Rough), base) - base) * pow(1.0 - facing, 5.0);
	// Only the wiper, built round its own shaft, is out in the open. The pillars reach through the glass's plane too.
	bool outdoors = rest.y < 0.1 && Behind(p) < 0.0;
	// Light goes into foam and comes out beside: it takes it from all round, as if turned half to the windows.
	vec3 lit = Lit(p, kind == 2 ? normalize(n + vec3(0.75 * sign(p.x), 0.10, -0.55)) : n, seen);
	vec3 light = c.Colour * (1.0 - c.Metal) * (outdoors ? sky * (0.42 + 0.40 * n.y) : lit);
	// The sill, the suit and the lining throw light back on the cage's tubes, so their dust, scratches and chips show on the
	// side that looks at the seats too.
	if (kind == 1) light += c.Colour * (1.0 - 0.6 * c.Metal) * sky * gap * 1.05 * (0.55 + 0.45 * n.z) * smoothstep(0.50, 0.95, p.y);
	// Fine dust stands out along every edge that turns away from the eye towards a window: a thin bright line on bars, sills
	// and pillars.
	if (kind != 34 && kind != 6 && kind != 31 && kind != 36 && kind != 12) light += lit * EDGE * (kind == 2 || kind == 7 || (kind == 8 && free > 0.5) ? 0.30 : 1.0) * pow(1.0 - facing, 3.0) * (0.45 + 1.1 * dust) * smoothstep(0.78, 0.94, p.y);
	// The nap of the wheel's rim stands up into the low sky: a broad soft light on what looks up, black beneath.
	if (kind == 7) light = light * mix(0.45, 1.0, smoothstep(-0.35, 0.55, n.y)) + lit * nap_ * (0.6 + 0.8 * dust) * (0.105 * smoothstep(0.20, 0.95, n.y) + 0.110 * pow(1.0 - facing, 1.5) * smoothstep(-0.1, 0.6, n.y));
	// The door's window lies on the wheel's plate and its letters as a dull broad light, without which no hand could throw a shade there.
	if ((kind == 8 || kind == 15) && free > 0.5 && dot(p - HUB, p - HUB) < 0.03) light += (kind == 8 ? 1.0 : 2.8) * sky * sqrt(gap) * 0.021 * (0.55 + 0.9 * dust) * max(n.z, 0.0) * mix(0.35, 1.0, smoothstep(0.68, 0.90, p.y));
	// Trees that pass and the wet glass let the light through in broad uneven bars.
	if (kind == 34) light *= mix(0.93, 0.66, UNEVEN) + mix(0.0, 0.52, UNEVEN) * smoothstep(0.22, 0.78, Noise(vec3(p.x * 4.1 + p.z * 2.3 + travel * 0.020, p.x * 1.3 - p.z * 3.0, 3.0)) * 0.7 + Noise(vec3(p.x * 9.0 - travel * 0.013, p.z * 7.0, 8.0)) * 0.3);
	// The dash's roll faces the seats: the low sky lies along it as a soft band before it turns down into the dark.
	if (kind == 34) light *= mix(0.80, 0.40, smoothstep(0.55, 0.95, n.y));
	if (kind == 34) light *= 1.0 + 0.20 * SKYLIGHT * exp(-pow((n.y - 0.58) / 0.24, 2.0)) * step(0.0, n.z);
	// Its face hangs under the roll and looks at the dark behind the seats.
	if (kind == 34) light *= mix(0.07, 1.0, smoothstep(0.16, 0.90, n.y));
	// Where two things meet no light gets in; the display's box throws its own shade on the dash behind and under it.
	float meets = outdoors ? 1.0 : mix(0.16, 1.0, smoothstep(0.22, 0.86, open));
	if (kind == 34) {
		vec3 box = max(abs(p - DISPLAY - vec3(0.0, -0.012, -0.03)) - vec3(0.044, 0.034, 0.02), 0.0);
		meets *= mix(0.30, 1.0, smoothstep(0.0, 0.055, length(box)));
	}
	light *= meets * (outdoors ? 1.0 : DARK);
	// Down by the pedals: what the door's window sends past the driver's knee, spent towards the tunnel. It finds what faces it and
	// leaves all else black.
	if (!outdoors && p.y < 0.80 && p.z < -0.40 && kind != 31 && kind != 36 && kind != 15) {
		float finds = max(dot(n, vec3(-0.42, 0.66, 0.62)), 0.0);
		float reach_ = smoothstep(0.80, 0.70, p.y) * smoothstep(-0.40, -0.46, p.z) * mix(0.25, 1.0, exp(-max(p.x + 0.60, 0.0) / 0.42));
		light += UNDER * (min(c.Colour, vec3(0.105)) + (kind == 34 ? 0.022 * (0.4 + 1.2 * dust) : 0.004) + 0.110 * pow(1.0 - facing, 3.0)) * sky * sqrt(gap) * (0.06 + 0.94 * finds * finds) * reach_ * 0.46;
	}
	// Soft light right beside the glass: the dash's top under the windscreen, the door's cap under its window, and the upper side of
	// the cage's bars and their padding. A hand's breadth further in most of it is spent, and below the dash there is none.
	if (!outdoors && kind != 6 && kind != 31 && kind != 36 && kind != 12) {
		float high = smoothstep(0.84, 0.92, p.y), up_ = smoothstep(0.30, 0.95, n.y);
		float ahead = exp(-max(p.z + 0.061 * p.x * p.x + 0.735, 0.0) / 0.090) * smoothstep(0.76, 0.66, abs(p.x));
		float beside = exp(-max(0.728 - abs(p.x), 0.0) / 0.030) * smoothstep(0.50, 0.30, p.z);
		float spill = max(ahead, kind == 34 ? 0.0 : beside) * up_ * high;
		light *= 1.0 + SPILL * (kind == 34 ? 5.5 : 4.2) * spill;
		if (kind == 34) picture *= 1.0 + SPILL * (4.2 * ahead - 0.30);
		if (kind == 1 || kind == 2 || kind == 37 || kind == 18 || kind == 30) {
			float open_ = max(dot(n, normalize(vec3(-0.55 * sign(p.x), 0.62, -0.55))), 0.0), aside_ = max(dot(n, vec3(0.93 * sign(p.x), 0.36, 0.0)), 0.0);
			light += SPILL * (c.Colour * (kind == 2 ? 5.0 : 4.0) + (kind == 2 ? 0.026 : 0.075)) * (0.45 + 0.75 * dust) * sky * gap * (open_ * open_ + 0.45 * aside_ * aside_ * aside_) * smoothstep(0.86, 1.02, p.y) * exp(-max(p.z + 0.55, 0.0) / 0.55) * mix(0.35, 1.0, open);
		}
	}
	// The dash's cloth is worn smooth: seen flat towards the glass it is pale with sky, and towards the seats it falls dark.
	if (kind == 34) {
		float back_ = smoothstep(0.03, 0.24, p.z + 0.061 * p.x * p.x + 0.735);
		light *= mix(1.65, 0.55, back_);
		picture *= mix(2.20, 0.40, back_);
	}
	// The side windows throw the wheel and the hands on the dash as soft shadows, the near one's the darker.
	if (kind == 34 || kind == 0) {
		float shade = min(0.95 * Thrown(p, vec3(-0.70, 0.42, 0.58)) + 0.55 * Thrown(p, vec3(0.80, 0.34, 0.50)), 0.85);
		light *= 1.0 - shade;
		picture *= 1.0 - 0.9 * shade;
	}
	if (kind != 36) picture *= DARK;
	light += fresnel * Mirrored(p, reflect(-v, n), c.Rough, false) * mix(open * open, 1.0, 0.1) * GLEAM;
	// The hands press on the rim: a dark soft line round fingers and thumb, and their shade on the spoke beside them.
	float touched = Touched(rest, kind == 7);
	light *= touched * laid_;
	picture *= touched * laid_;
	// The lit display throws a faint cold light on the hub, the spokes and the hood round it.
	vec3 lit_ = DISPLAY - p;
	float far_ = dot(lit_, lit_);
	if (far_ < 0.09 && kind != 31 && kind != 36 && !outdoors)
		light += (c.Colour + 0.25 * fresnel) * vec3(0.62, 0.78, 0.90) * 0.0042 * max(dot(n, lit_ / sqrt(far_)), 0.0) * smoothstep(0.0, 0.06, p.z - DISPLAY.z + 0.03) / (far_ + 0.004) * smoothstep(0.09, 0.03, far_);
	o.Albedo = c.Colour;
	o.Normal = i.Normal;
	o.Occlusion = 0.0;
	o.Specular = 0.0;
	o.Roughness = 1.0;
	o.Alpha = 1.0;
	o.Emissive = (light + glow * vec3(0.25, 1.0, 0.12) * sky + picture) / FILM;
}
]]

-- Slack cloth lies in rings where the arm bends and before the gauntlet; `down` is metres from the shoulder.
local RINGS = [[float down = -0.078 + 0.581 * i.MeshUV.y, round_ = i.MeshUV.x * 6.2832;
	float slack = exp(-pow((down - 0.285) / 0.060, 2.0)) + 0.6 * smoothstep(0.390, 0.470, down);
	// Heavy cloth breaks into a few broad folds. They start in the crook of the elbow and open like a fan both ways, round the back
	// and with a steep dark side, and are spent before the shoulder and the gauntlet. No fold goes all the way round.
	float crook = sin(round_), past_ = down - 0.285, warp = Noise(vec3(sin(round_), cos(round_), down * 5.0) * 0.9 + 3.0) - 0.5;
	float fan = past_ / (0.040 + 0.012 * (1.0 - crook)) + 1.5 * warp + 0.75 * cos(round_), at_ = fract(fan), own_ = floor(fan) * 3.7;
	float bends = smoothstep(-0.270, -0.110, past_) * smoothstep(0.215, 0.110, past_), spent = bends * (0.30 + 0.70 * smoothstep(0.32, 0.58, Noise(vec3(own_, 1.2 * cos(round_) + 3.0, 1.2 * sin(round_) + 5.0))));
	float fold = smoothstep(0.0, 0.26, at_) * (1.0 - smoothstep(0.26, 1.0, at_)), under = exp(-pow(min(at_, 1.0 - at_) / 0.10, 2.0));
	vec3 lies_ = vec3(sin(round_ + down * 10.0), cos(round_ + down * 10.0), 0.0) * 0.95;
	float first = Noise(lies_ + vec3(0.0, 0.0, down * 13.0)) - 0.5;
	round_off = 0.38;
	height += FOLDS * spent * fold + 0.0028 * exp(-first * first / 0.020) * (1.0 - bends);
	colour *= mix(1.0, (0.70 + 0.66 * fold) * (1.0 - 0.30 * under), spent) * (1.0 - 0.14 * slack * (1.0 - fold));]]

local GLOVE = [[// Leather, knitted wool, heavy cloth and webbing: all that sets them apart in tone is in the picture. The upper half of the
	// second channel is the dirt of cloth, the lower that of leather.
	vec3 hub_ = p - HUB;
	float off_ = length(vec2(length(vec2(hub_.x, dot(hub_, HUB_UP))) - 0.165, dot(hub_, HUB_BACK))) - 0.016;
	float woven = smoothstep(0.46, 0.54, stuff.g);
	float dirty = clamp(stuff.g * 2.0 - woven, 0.0, 1.0);
	float grips = smoothstep(0.05, 0.80, dirty) * mix(1.0, 0.70, smoothstep(0.004, 0.012, off_)) * (1.0 - 0.60 * lever_);
	// The finger ends that come round inside the rim are in its shade and in that of the hand, the deeper behind it the darker.
	float in_ = smoothstep(0.163, 0.149, length(vec2(hub_.x, dot(hub_, HUB_UP)))) * smoothstep(0.018, 0.000, dot(hub_, HUB_BACK));
	// The top quarter of the third channel is how yellow the leather is, and its end the orange of a tag.
	vec3 hide = mix(vec3(0.660, 0.632, 0.575), vec3(0.610, 0.605, 0.590), woven);
	float yellow = clamp(stuff.b * 4.0 - 3.0, 0.0, 1.0);
	hide = mix(hide, vec3(0.700, 0.640, 0.470), smoothstep(0.05, 0.50, yellow));
	hide = mix(hide, vec3(0.850, 0.400, 0.100), smoothstep(0.70, 0.95, yellow));
	stuff.b = min(stuff.b / 0.75, 1.0);
	// Palm and finger insides are dark and damp from the rim.
	colour = stuff.r * mix(hide, mix(vec3(0.185, 0.160, 0.126), hide * 0.45, woven), grips);
	colour *= 1.0 - 0.30 * in_;
	// Where glove and rim have rubbed on each other the hide is darker and smooth, and dirt has gathered in its seams.
	float used_ = (1.0 - woven) * (1.0 - lever_) * max(smoothstep(0.35, 0.80, dirty), smoothstep(0.013, 0.004, off_));
	colour *= mix(vec3(1.0), vec3(0.79, 0.75, 0.67), used_) * mix(0.62, 1.0, smoothstep(0.40, 0.82, stuff.a));
	// Leather pressed on the rim: a tight dark line of touch that goes when the hand lets go.
	colour *= mix(0.30, 1.0, smoothstep(0.0, 0.0055, off_)) * mix(0.62, 1.0, smoothstep(0.002, 0.016, off_));
	back = 0.033 * (1.0 - 0.7 * in_);
	// The hand lies in the light of the glass, the gauntlet behind it less and less.
	float away = length(p - HUB - vec3(sign(p.x - HUB.x) * 0.165, 0.015, 0.0));
	colour *= mix(0.70, 1.0, smoothstep(0.165, 0.055, away));
	coarse = 0.0;
	// Worn leather keeps a little of the window where it is greasy, cloth nothing.
	shine = (0.010 * (0.35 + 0.65 * grips) + 0.018 * used_) * (1.0 - woven);
	rough = mix(0.60, 0.42, used_);
	// The small creases are cut into the fourth channel, 2 mm at the most.
	height += 0.0020 * stuff.a * (1.0 - 0.5 * in_) * (1.0 - 0.45 * used_);]]

-- The suit is dark blue, with one coloured bar on it.
local SLEEVE = [[colour = mix((stuff.r - 0.20 * smoothstep(0.42, 0.58, stuff.r) * smoothstep(0.70, 0.64, stuff.r)) * 0.80 * SUIT + 0.10 * smoothstep(0.64, 0.72, stuff.r), vec3(0.150, 0.026, 0.020), stuff.g);
	// Coarse twill of uneven yarn, wide enough for the driver's eye: slanting ribs, and thick places along each yarn. It goes
	// back to its mean before a rib is finer than two pixels.
	coarse = 0.75;
	float seen_ = smoothstep(0.0019, 0.0009, grain), run_ = rest.x + rest.y * 1.4;
	float rib = sin(run_ * 1250.0 + 2.4 * Noise(rest * 130.0)) * (0.75 + 0.25 * smoothstep(0.35, 0.65, Noise(rest * 47.0 + 21.0)));
	float slub = Noise(vec3(run_ * 390.0, (rest.x - rest.y * 1.4) * 120.0, 2.0)) + Noise(vec3((rest.x - rest.y * 1.4) * 370.0, run_ * 130.0, 8.0)) - 1.0;
	colour *= max(1.0 + (0.11 * rib + 0.25 * slub) * seen_, 0.2);
	height += (0.00006 * rib + 0.00016 * slub) * seen_;]]

-- `stuff` sets its colour, yarn and gloss, `share` how much of the windows' light it keeps, `creased` how much of the small creases of cloth it has, `deep` is how light a fold's bottom stays, `more` is what it adds to `height`.
local function Worn(stuff: string, deep: string, more: string, share: string, creased: string, wrap: string): string
	return WORN .. `const float SHARE = {share}, CREASED = {creased}, WRAP = {wrap};\n` .. MENDS .. LIGHT .. string.format(WORN_SURFACE, stuff, more, deep)
end

-- Puts the shaders in the world once, whoever asks.
function Shaders.Install()
	local sources: { [string]: string } = {
		RallyCabin = CABIN_VALUES .. MENDS .. LIGHT .. VERTEX .. CABIN,
		RallyGlove = Worn(GLOVE, "0.26", "", "0.47", "0.0", "1.0"),
		RallySleeve = Worn(SLEEVE, "0.15", RINGS, "1.00", "0.5", "0.5"),
	}
	for name, source in sources do
		if workspace:FindFirstChild(name) == nil then
			local shader = Instance.new("ShaderScript")
			shader.Name = name
			shader.Source = source
			shader.Parent = workspace
		end
	end
end

return Shaders
