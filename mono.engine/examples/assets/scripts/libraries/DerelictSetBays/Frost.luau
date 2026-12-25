--!strict
--!native
-- Ice for the cryo bay: crystals that stand on edges, the rime they grow out of, glass that has
-- frozen over from its rim, and the cold cloth behind it.
--
-- Local lamps give the engine's own surfaces no highlight and nothing shines through them, and
-- frost is nothing but those two. So ice brings its own `Light`: it scatters to all sides, lets a
-- share through from behind, and holds small mirrors that flash one after the other as a lamp
-- goes by. The price is that a lamp's shadow does not fall on it.
--
-- Places in the shaders are metres on the thing itself (`Attribute1`), so the pattern stays when
-- the thing moves and keeps its fine steps far from the middle of the world.

local Kit = require(script.Parent.Parent.DerelictKit)

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Frost = {}

-- What the shaders of the pods share: the figure's torch with a soft edge.
--
-- A cone of the engine ends in a line, and on a pod the torch would be a white disc cut out of
-- paper. `Torch` finds its cones among the lamps by their reach of 26 metres, which no other lamp
-- here has, and answers the way to it with the factor that makes one round pool of their sum. `Lamp`
-- is the light of a sample with that factor.
local TORCH = [[
#include "engine/look"

vec4 Torch(vec3 place) {
	vec3 toward = vec3(0.0);
	float middle = 0.0, here = 0.0, away = 0.0;
	for (int index = 0; index < int(lights.Count.x); index++) {
		if (lights.Position[index].w < 25.5) continue;
		toward = normalize(lights.Position[index].xyz - place);
		float edge = lights.Direction[index].w, bright = lights.Colour[index].g;
		float aligned = dot(-toward, normalize(lights.Direction[index].xyz));
		away = acos(clamp(aligned, -1.0, 1.0));
		middle += bright;
		here += bright * smoothstep(edge, mix(edge, 1.0, 0.1), aligned);
	}
	return vec4(toward, exp(-pow(away / 0.165, 2.4)) * middle / max(here, 0.05));
}

vec3 Lamp(LightSample l, vec4 torch, float others) {
	return l.Colour * l.Shadow * (dot(l.Direction, torch.xyz) > 0.99999 ? torch.w : others);
}
]]

-- What ice stands on besides: the small mirrors.
local SHARED = TORCH .. [[
#pragma parameter float glint = 1
#pragma parameter vec3 deep = 0.42, 0.62, 0.74

// Small mirrors on a grid of `P` metres. Cells keep about the size of a pixel or two, or they
// would flicker from afar where no eye could part them.
float Glints(vec3 place, vec3 halfway, vec3 normal, float pixel) {
	float level = max(0.0, log2(max(pixel * 1.6, 0.0011) / 0.0011));
	float size = 0.0011 * exp2(floor(level));
	float sum = 0.0;
	for (int layer = 0; layer < 2; layer++) {
		vec3 cell = floor(place / size) + 0.5;
		vec3 random = LookHash3(cell + float(layer) * 37.0);
		vec3 tilted = normalize(normal * 1.3 + (random - 0.5) * 2.0);
		float spark = pow(max(dot(tilted, halfway), 0.0), 900.0);
		sum += spark * step(0.55, LookHash(cell + 11.0)) * mix(1.0 - fract(level), fract(level), float(layer));
		size *= 2.0;
	}
	return sum;
}
]]

-- Crystals and frozen panes are one shader, told apart by `pane`: the driver compiles every shader ten
-- times over while the film loads, and a value costs nothing.
local ICE = SHARED .. [[
#pragma parameter vec4 door = 0, 0, 0, 0 // middle in the world, w half its width
#pragma parameter vec4 strips = 0, 0, 0, 0 // x of both, height, first z; w how long
#pragma parameter vec3 outline = 0.4, 0.86, 0.2 // half its width and height, and its round corners
#pragma parameter float pane = 0 // 1 for the glass of a pod

void CrystalSurface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 grain = i.Attributes[0];
	vec3 place = i.Attributes[1].xyz;
	float slow = LookNoise(place * 46.0);
	float fine = LookNoise(place * 420.0);
	// Clear and blue at the root, white where it is thin and full of air.
	o.Albedo = mix(deep, vec3(0.86, 0.92, 0.96), clamp(grain.x * 0.75 + slow * 0.35, 0.0, 1.0)) * (0.8 + 0.2 * fine);
	vec3 facing = dot(i.Normal, i.View) < 0.0 ? -i.Normal : i.Normal;
	vec3 rough = LookHash3(floor(place / 0.0016)) - 0.5;
	o.Normal = normalize(facing + rough * 0.55);
	o.Roughness = 0.5;
	o.Occlusion = 1.0 - 0.65 * grain.z;
	o.Custom[0] = vec4(place, length(fwidth(place)) * 0.6);
	o.Custom[1] = vec4(grain.x, grain.z, 0.0, 0.0);
	o.Custom[2] = Torch(i.WorldPosition);
}

vec3 CrystalLight(SurfaceOutput s, LightSample l) {
	vec3 view = normalize(lighting.Eye.xyz - inWorldPosition);
	float side = dot(s.Normal, l.Direction);
	float front = max(side, 0.0), back = max(-side, 0.0);
	float open = 1.0 - 0.6 * s.Custom[1].y;
	vec3 scattered = s.Albedo * (front * 0.7 + 0.2 + back * mix(0.35, 0.8, s.Custom[1].x) * vec3(0.72, 0.9, 1.0));
	// Thin ice glows when the lamp is behind it.
	float toward = pow(max(dot(-view, l.Direction), 0.0), 6.0);
	scattered += vec3(0.8, 0.93, 1.0) * toward * 0.6 * s.Custom[1].x;
	float flash = Glints(s.Custom[0].xyz, normalize(view + l.Direction), s.Normal, s.Custom[0].w);
	return (scattered * open + flash * 14.0 * glint) * Lamp(l, s.Custom[2], 1.0);
}

// The glass. `Attribute0` is metres from the rim, a number for the pane, then across and up in
// metres from its middle. It reflects the warm door and the cold strips by asking where the
// mirrored ray meets them, since see-through things get no reflections of their own.

// How much of a ceiling strip is lit `along` metres behind the first: one every 2.2 m, 0.9 long, and
// alive are number 0 and 3 at the left, 1 and 4 at the right, as Cryo builds them.
float Strip(float along, bool left, float soft) {
	float number = floor((along - 0.5) / 2.2 + 0.5);
	float off = abs(along - 0.5 - number * 2.2) - 0.45;
	float alive = number > -0.5 && along < strips.w && int(mod(number + 0.5, 3.0)) == (left ? 0 : 1) ? 1.0 : 0.0;
	return alive * (1.0 - smoothstep(-soft, soft, off));
}

// The outline of the pane as one line: x how far along it the nearest point of the rim is, with 0 in
// the middle of the right side, and y how far away.
vec2 Along(vec2 p, float rim) {
	vec2 straight = outline.xy - outline.z, q = abs(p) - straight;
	float bend = outline.z * 1.5708, quarter = straight.y + bend + straight.x;
	float on = q.x > 0.0 && q.y > 0.0 ? straight.y + outline.z * atan(q.y, q.x) : q.x > q.y ? abs(p.y) : quarter - abs(p.x);
	on = p.x < 0.0 ? 2.0 * quarter - on : on;
	return vec2(p.y < 0.0 ? -on : on, rim);
}

// Needles of frost: straight, short and close together, each with its own lean. They root on the rim
// every `apart` metres and reach at most `reach` metres into the glass.
float Needles(vec2 on, float apart, float reach, float seed, float pixel) {
	float cell = floor(on.x / apart), best = 0.0;
	for (int k = -2; k <= 2; k++) {
		vec3 random = LookHash3(vec3(cell + float(k) + 300.0, seed, 7.0));
		float tall = reach * (0.35 + 0.65 * random.z);
		vec2 q = on - vec2((cell + float(k) + 0.5 + (random.x - 0.5) * 0.9) * apart, 0.0);
		vec2 way = normalize(vec2((random.y - 0.5) * 1.8, 1.0));
		float left = 1.0 - dot(q, way) / tall;
		float thin = apart * 0.42 * left;
		best = max(best, (1.0 - smoothstep(thin - pixel * 0.5, thin + pixel, abs(q.x * way.y - q.y * way.x))) * smoothstep(0.0, 0.25, left));
	}
	return best;
}

void PaneSurface(SurfaceInput i, inout SurfaceOutput o) {
	float rim = i.Attributes[0].x, seed = i.Attributes[0].y * 91.0;
	vec2 p = i.Attributes[0].zw;
	vec3 at = vec3(p, seed);
	float broad = LookFbm(at * 4.0);
	float close = LookFbm(at * 21.0 + 3.0);
	// Ice grows from the rim, in patches, and most from the foot, where the cold air lies.
	// Every pod has its own share: the place in the world decides, for all wear two panes.
	float share = LookNoise(i.WorldPosition * vec3(1.9, 2.6, 1.9) + 7.0);
	float cold = (0.55 + 0.75 * smoothstep(0.1, -0.8, p.y)) * (0.55 + 0.9 * smoothstep(0.3, 0.7, broad)) * (0.35 + 1.4 * share);
	cold = min(cold, 1.9);
	float gaps = smoothstep(0.26, 0.4, LookNoise(i.WorldPosition * 5.5 + 3.0));
	float pixel = length(fwidth(p)) * 0.7;
	vec2 on = Along(p, rim) + (close - 0.5) * 0.012;
	// Under the needles the rim is closed: a white crust with a torn front.
	float torn = LookNoise(vec3(p * 330.0, seed)) * 0.4 + LookNoise(vec3(p * 95.0, seed + 1.0)) * 0.6;
	float reach = 0.012 + 0.03 * cold;
	float crust = smoothstep(reach * (0.7 + 0.8 * torn), reach * 0.3, rim);
	vec2 root = on - vec2(0.0, reach * 0.6);
	float needles = max(Needles(root, 0.0062, 0.045 * cold, seed, pixel), 0.85 * Needles(root, 0.0034, 0.03 * cold, seed + 5.0, pixel));
	// Rime has bloomed white over the glass behind them, in grains, and thins out to the clear middle.
	// Threads that drops drew when they ran down stay open.
	float grain = mix(LookNoise(vec3(p * 620.0, seed + 2.0)), 0.5, clamp(pixel * 500.0, 0.0, 1.0));
	float far = rim / (0.02 + 0.028 * cold) + (close - 0.5) * 1.1;
	float bloom = 0.8 * exp(-max(far, 0.0) * max(far, 0.0)) * (0.7 + 0.6 * grain);
	bloom = max(bloom, 0.12 * exp(-rim / 0.05) * (0.4 + broad));
	bloom *= 1.0 - 0.6 * smoothstep(0.72, 0.8, LookNoise(vec3(p.x * 60.0, p.y * 1.3, seed)));
	// It is clear a hand's breadth from the rim, for what lies behind is what the shot is about.
	float edge = smoothstep(0.125, 0.07, rim + (close - 0.5) * 0.04);
	float ice = edge * clamp(max(max(crust, needles * (0.75 + 0.25 * close)) * (0.25 + 0.75 * gaps), bloom), 0.0, 1.0);

	vec3 facing = dot(i.Normal, i.View) < 0.0 ? -i.Normal : i.Normal;
	vec3 rough = LookHash3(floor(vec3(p, seed) / 0.0018)) - 0.5;
	o.Normal = normalize(facing + rough * 0.7 * ice);
	o.Albedo = mix(vec3(0.02, 0.03, 0.035), mix(deep, vec3(0.88, 0.94, 0.98), 0.35 + 0.65 * close), ice);
	o.Roughness = mix(0.06, 0.6, ice);
	float grazing = pow(1.0 - clamp(dot(facing, i.View), 0.0, 1.0), 5.0);
	float mirror = (0.05 + 0.95 * grazing) * (1.0 - 0.85 * ice);

	// What the pane mirrors: the door on the far wall and the strips under the ceiling.
	vec3 ray = reflect(-i.View, normalize(facing + rough * 0.05 * ice + (LookFbm(at * 9.0) - 0.5) * 0.04));
	vec3 seen = vec3(0.0);
	float soft = 0.12 + ice * 0.8;
	if (ray.z < -0.02) {
		vec3 hit = i.WorldPosition + ray * ((door.z - i.WorldPosition.z) / ray.z);
		vec2 off = abs(hit.xy - door.xy) - vec2(door.w, door.w * 1.55);
		// Wet and frozen glass breaks the picture of the door up, and it dies away to its ends.
		float up = (hit.y - door.y) / (door.w * 1.55);
		float broken = smoothstep(0.3, 0.62, LookFbm(vec3(p.x * 26.0, p.y * 5.0, seed + 4.0)));
		seen += vec3(1.0, 0.34, 0.06) * 2.6 * smoothstep(soft, -soft, max(off.x, off.y)) * (0.12 + 0.88 * broken) * exp(-up * up * 1.6);
	}
	if (ray.y > 0.05) {
		vec3 hit = i.WorldPosition + ray * ((strips.y - i.WorldPosition.y) / ray.y);
		float lamp = Strip(strips.z - hit.z, hit.x < door.x, 0.02);
		float across = abs(abs(hit.x - door.x) - strips.x);
		seen += vec3(0.5, 0.78, 1.0) * 5.0 * lamp * smoothstep(0.05 + soft * 0.3, 0.0, across);
	}
	o.Alpha = clamp(max(ice * 0.93, mirror) + 0.07, 0.0, 0.97);
	o.Emissive = seen * mirror / max(o.Alpha, 0.05);
	o.Custom[0] = vec4(p, seed, length(fwidth(p)) * 0.6);
	o.Custom[1] = vec4(ice, o.Alpha, crust, 0.0);
	o.Custom[2] = Torch(i.WorldPosition);
	o.Custom[3] = vec4(facing, 0.0);
}

vec3 PaneLight(SurfaceOutput s, LightSample l) {
	vec3 view = normalize(lighting.Eye.xyz - inWorldPosition);
	float ice = s.Custom[1].x;
	float side = dot(s.Normal, l.Direction);
	vec3 lamp = Lamp(l, s.Custom[2], 1.0);
	// Ice close to a lamp glows without burning out; only its glints take the whole light.
	float close = max(lamp.r, max(lamp.g, lamp.b));
	vec3 scattered = s.Albedo * (max(side, 0.0) * 0.75 + 0.14 + max(-side, 0.0) * 0.6) * ice / (1.0 + 0.6 * close);
	vec3 halfway = normalize(view + l.Direction);
	float flash = Glints(s.Custom[0].xyz, halfway, s.Normal, s.Custom[0].w) * 7.0 * glint * s.Custom[1].z;
	// The lamp itself, mirrored in the clean glass, which the grains of the ice do not break up.
	float open = max(1.0 - ice * 2.0, 0.0);
	float bright = side > 0.0 ? min(BrdfGgx(s.Custom[3].xyz, view, l.Direction, 0.07) * 0.05, 0.12) * open * open : 0.0;
	return (scattered + (flash + bright) / max(s.Custom[1].y, 0.05)) * lamp;
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	if (pane > 0.5) PaneSurface(i, o);
	else CrystalSurface(i, o);
}

vec3 Light(SurfaceOutput s, LightSample l) {
	return pane > 0.5 ? PaneLight(s, l) : CrystalLight(s, l);
}
]]

-- Cloth, straps and plates in a closed pod. A lamp's light goes through a pane as if no ice were
-- there, and through the tub as well: so the torch is dimmed here and holds its highlights back, and
-- the other lamps count for little. Hoar lies on what is turned up. The part's colour is the paint.
local BED = TORCH .. [[
#pragma parameter float gloss = 0
#pragma parameter float weave = 1
#pragma parameter float folds = 0 // how deep the creases of a cloth are
#pragma parameter float rime = 0 // how much of it lies under thick frost
#pragma parameter float quilt = 0 // metres from seam to seam of a quilted cloth
#pragma parameter float square = 0 // 1 where the seams lie at whole texture coordinates and not in diamonds
#pragma parameter float open = 0 // 1 where no pane is before it

// Creases of a cloth that lies long: sharp ridges, most of them across the body.
float Crease(vec2 p, float seed) {
	vec2 bent = p + 0.03 * vec2(LookNoise(vec3(p * 7.0, seed)), LookNoise(vec3(p * 7.0, seed + 4.0)));
	float large = 1.0 - abs(LookNoise(vec3(bent * vec2(6.0, 15.0), seed + 1.0)) * 2.0 - 1.0);
	float small = 1.0 - abs(LookNoise(vec3((bent.x + bent.y) * 13.0, (bent.y - bent.x) * 30.0, seed + 2.0)) * 2.0 - 1.0);
	return large * large * 0.7 + small * small * 0.3;
}

// How high a quilted cloth stands at a place in metres: 0 in its seams and 1 between them.
float Quilted(vec2 p) {
	vec2 off = abs(sin(vec2(p.x + p.y, p.x - p.y) * 2.2214 / quilt));
	return pow(off.x * off.y, 0.4);
}

// Metres to the nearest two seams of square cushions, one that runs along and one across. No seam is quite
// straight, and the cloth is gathered along it in small puckers.
vec2 Seams(vec2 p) {
	p += 0.035 * (vec2(LookNoise(vec3(p * 1.3, 1.0)), LookNoise(vec3(p * 1.3, 5.0))) * 2.0 - 1.0);
	vec2 off = abs(sin(p * 3.14159)) * 0.318;
	vec2 pucker = vec2(LookNoise(vec3(p.y * 8.0, floor(p.x + 0.5), 2.0)), LookNoise(vec3(p.x * 8.0, floor(p.y + 0.5), 3.0)));
	off *= quilt;
	return off * mix(vec2(1.0), 0.8 + 0.4 * pucker, exp(-off / 0.016));
}

// Metres that a square cushion stands out: steep at the seams and nearly flat in its middle.
float Cushion(vec2 p) {
	vec2 full = 1.0 - exp(-Seams(p) / 0.028);
	return 0.030 * full.x * full.y;
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 piece = i.Attributes[0];
	vec3 at = vec3(i.MeshUV * weave, piece.x * 9.0);
	float seam = 0.0;
	float crease = 0.5;
	vec2 slope = vec2(0.0);
	if (folds > 0.0) {
		float e = 0.004;
		crease = Crease(at.xy, at.z);
		slope = (vec2(Crease(at.xy + vec2(e, 0.0), at.z), Crease(at.xy + vec2(0.0, e), at.z)) - crease) * folds * 5.0;
	}
	if (square > 0.5) {
		const float e = 0.012;
		float high = Cushion(i.MeshUV);
		vec2 rise = vec2(Cushion(i.MeshUV + vec2(e, 0.0)), Cushion(i.MeshUV + vec2(0.0, e))) - high;
		slope += clamp(rise / (e * quilt), -1.3, 1.3);
		vec2 near = Seams(i.MeshUV);
		float off = min(near.x, near.y);
		seam = smoothstep(0.0045, 0.0015, off);
		piece.z = max(piece.z, 0.7 * exp(-off / 0.014));
	} else if (quilt > 0.0) {
		float e = 0.002, high = Quilted(i.MeshUV);
		vec2 rise = vec2(Quilted(i.MeshUV + vec2(e, 0.0)), Quilted(i.MeshUV + vec2(0.0, e))) - high;
		slope += clamp(rise / e * quilt * 0.13, -1.1, 1.1);
		piece.z = max(piece.z, 0.85 * smoothstep(0.5, 0.15, high));
	}
	if (folds + quilt > 0.0) o.Normal = ApplyNormalMap(i.Normal, i.MeshUV, normalize(vec3(-slope, 1.0)) * 0.5 + 0.5);
	// Bedding is even in tone, so its seams are what the eye finds.
	float broad = mix(LookFbm(at * 5.0), 0.5, 0.7 * square);
	float thread = LookNoise(vec3(at.xy * vec2(900.0, 260.0), 1.0)) + LookNoise(vec3(at.xy * vec2(260.0, 900.0), 2.0));
	thread = mix(thread * 0.5, 0.5, clamp(length(fwidth(at.xy)) * 700.0, 0.0, 1.0));
	float hoar = smoothstep(0.42, 0.72, broad + 0.35 * o.Normal.y + 0.22 * (crease - 0.5)) * (1.0 - gloss) * (1.0 - piece.z) * (1.0 - square);
	o.Albedo = mix(inColour.rgb * (0.72 + 0.4 * thread) * (0.75 + 0.5 * broad) * (1.0 - folds * 0.55 * (1.0 - crease)), vec3(0.55, 0.62, 0.66), hoar * 0.6);
	// Dust and hoar lie on the upper side of every cushion, so each has a light and a dark half.
	o.Albedo *= (1.0 - 0.6 * seam) * (1.0 + square * clamp(0.8 * (o.Normal.y - i.Normal.y), -0.45, 0.6));
	o.Roughness = mix(0.75, 0.12, gloss);
	if (rime > 0.0) {
		// Thick frost in patches, no two sleepers alike. It fills what lies deep.
		vec3 w = i.WorldPosition;
		float grain = LookNoise(w * 330.0), edge = mix(0.72, 0.43, rime), soft = mix(0.16, 0.03, rime);
		float under = smoothstep(edge - soft, edge + soft, LookFbm(w * 15.0) + 0.1 * (grain - 0.5) + 0.06 * piece.z);
		o.Albedo = mix(o.Albedo, vec3(0.46, 0.53, 0.58) * (0.6 + 0.65 * grain), under * mix(0.6, 0.95, rime));
		o.Normal = normalize(o.Normal + (LookHash3(floor(w / 0.0017)) - 0.5) * 0.45 * under);
		piece.z *= 1.0 - 0.7 * under;
	}
	o.Occlusion = 1.0 - 0.8 * piece.z;
	o.Custom[1].x = o.Occlusion;
	// A visor mirrors the pale rim of the pod where it bends away, and the strips of the ceiling over it.
	float above = reflect(-i.View, i.Normal).y;
	o.Emissive = vec3(0.03, 0.045, 0.06) * gloss * pow(1.0 - clamp(dot(i.Normal, i.View), 0.0, 1.0), 2.0);
	float misted = smoothstep(0.35, 0.65, LookNoise(i.WorldPosition * vec3(9.0, 14.0, 9.0)));
	o.Emissive += vec3(0.075, 0.115, 0.15) * smoothstep(0.7, 1.0, gloss) * smoothstep(0.56, 0.7, above) * smoothstep(0.84, 0.74, above) * (0.15 + 0.85 * misted);
	o.Custom[2] = Torch(i.WorldPosition);
}

vec3 Light(SurfaceOutput s, LightSample l) {
	vec3 view = normalize(lighting.Eye.xyz - inWorldPosition);
	vec3 lamp = Lamp(l, s.Custom[2], mix(0.18, 1.0, open)) * 0.95;
	float side = max(dot(s.Normal, l.Direction) * 0.9 + 0.1, 0.0);
	vec3 lit = lamp * side * s.Custom[1].x;
	lit /= 1.0 + 0.4 * max(lit.r, max(lit.g, lit.b));
	float shine = gloss > 0.0 && side > 0.0 ? BrdfGgx(s.Normal, view, l.Direction, s.Roughness) * 0.06 * gloss : 0.0;
	return s.Albedo * lit + lamp * min(shine, 3.0);
}
]]

-- Open grating: upright bars with a rod across them every tenth of a metre, worn bright on top. A ray
-- goes on into the slab, so from the side the eye meets the flank of the next bar and only looks
-- through where it is steep enough. The engine's own metal shows no lamp and would lie there black.
-- Its texture coordinates are the kit's Grating.
local GRATING = [[
#include "engine/look"
#pragma parameter float span = 1

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	const vec2 every = vec2(0.034, 0.1), half_ = vec2(0.0032, 0.0036);
	const float deep = 0.032;
	vec2 p = i.MeshUV * span;
	float pixel = max(fwidth(p.x), fwidth(p.y));
	float worn = LookFbm(vec3(p * 2.3, i.Attributes[0].x * 9.0));
	float dirt = LookFbm(vec3(p * 11.0, 4.0));
	o.Albedo = mix(vec3(0.13, 0.12, 0.11), vec3(0.42, 0.4, 0.37), smoothstep(0.35, 0.65, worn)) * (1.0 - 0.5 * smoothstep(0.45, 0.75, dirt));
	o.Roughness = 0.34 + 0.25 * dirt;
	o.Custom[0].x = 1.0;
	if (i.Normal.y < 0.7) return;

	// From the middle of a hole, and how far the ray drifts on its way down through the slab.
	vec2 in_ = (fract(p / every) - 0.5) * every, room = every * 0.5 - half_;
	float bar = max(step(room.x, abs(in_.x)), step(room.y, abs(in_.y)));
	vec2 drift = -i.View.xz / max(i.View.y, 0.05) * deep;
	vec2 until = (room - in_ * sign(drift)) / max(abs(drift), vec2(1e-5));
	// The rods lie in the upper third only.
	if (until.y > 0.35) until.y = 2.0;
	float met = min(until.x, until.y);
	// From afar holes and bars are one dark tone; no hole is cut that a pixel cannot show.
	float near = 1.0 - smoothstep(0.35, 0.8, pixel / every.x);
	if (bar < 0.5 && met > 1.0 && near > 0.5) discard;
	float flank = met > 1.0 ? 0.0 : 0.4 * (1.0 - met * 0.8);
	float light = mix(0.32, mix(flank, 1.0, bar), near);
	o.Albedo *= mix(0.5 + 0.5 * light, 1.0, bar);
	o.Custom[0].x = light;
}

vec3 Light(SurfaceOutput s, LightSample l) {
	vec3 view = normalize(lighting.Eye.xyz - inWorldPosition);
	float side = max(dot(s.Normal, l.Direction), 0.0);
	return s.Albedo * (side * 0.6 + BrdfGgx(s.Normal, view, l.Direction, s.Roughness) * 0.8) * s.Custom[0].x * l.Colour * l.Shadow;
}
]]

-- What on the avionics wall has to show the lamps, for the engine's own surfaces have no highlight of a
-- lamp: brushed steel, and the copper and the blue glass of the module. `kind` tells them apart in one
-- shader, for each shader more is ten more compilations while the film loads.
local BENCH = [[
#include "engine/look"
#pragma parameter float kind = 0 // 0 steel, 1 copper, 2 glass
#pragma parameter float span = 1 // steel: metres that one of the texture coordinates covers
#pragma parameter float lamps = 1 // glass: how bright the row of lamps in the slot is
// The middle of the module's glass in the world, and in w the wall's face: behind it no lamp of the room
// gets at the module, and the frame, which stands 0.065 before it, keeps the first hand's breadth dark.
#pragma parameter vec4 place = 0, 0, 0, 1000

const vec3 TINT = vec3(0.05, 0.14, 0.62);

// Brushed steel that shows the lamps: a long glint across the brush lines, scratches and the dull
// marks of hands. No lamp's shadow falls on it, so it is for plates that stand in the open.
void SteelSurface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 piece = i.Attributes[0];
	vec2 p = i.MeshUV * span + piece.x * vec2(3.0, 7.0);
	float pixel = max(fwidth(p.x), fwidth(p.y));
	float lines = mix(LookNoise(vec3(p.x * 1400.0, p.y * 9.0, 1.0)), 0.5, clamp(pixel * 900.0, 0.0, 1.0));
	float broad = LookFbm(vec3(p * 5.0, 2.0));
	float hands = smoothstep(0.45, 0.75, LookFbm(vec3(p * 13.0, 3.0)));
	float edge = smoothstep(0.55, 1.0, piece.y);
	o.Albedo = vec3(0.19, 0.185, 0.175) * (0.7 + 0.35 * lines + 0.3 * broad) * (1.0 - 0.45 * hands) * (1.0 - 0.6 * piece.z) + 0.12 * edge;
	o.Roughness = 0.36 + 0.24 * hands + 0.1 * broad;
	vec3 along = normalize(cross(i.Normal, abs(i.Normal.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
	o.Normal = normalize(i.Normal + along * (lines - 0.5) * 0.5);
}

vec3 SteelLight(SurfaceOutput s, LightSample l) {
	vec3 view = normalize(lighting.Eye.xyz - inWorldPosition);
	float side = max(dot(s.Normal, l.Direction), 0.0);
	return (s.Albedo * side * 0.8 + vec3(0.5, 0.48, 0.45) * min(BrdfGgx(s.Normal, view, l.Direction, s.Roughness), 2.5)) * l.Colour * l.Shadow;
}

// Enamelled copper wire: each turn has a bright line, darker where hands and heat were.
void CopperSurface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 piece = i.Attributes[0];
	float heat = LookFbm(vec3(i.WorldPosition.z * 9.0, i.WorldPosition.y * 9.0, 3.0));
	float turn = LookHash(vec3(piece.x * 91.0, 3.0, 1.0));
	vec3 bright = mix(vec3(0.80, 0.36, 0.17), vec3(0.90, 0.50, 0.26), turn);
	o.Albedo = mix(bright, vec3(0.24, 0.10, 0.07), smoothstep(0.45, 0.75, heat) * 0.7) * (1.0 - 0.6 * piece.z);
	// Each turn is a cord of thin wire.
	float cord = i.WorldPosition.y / 0.0042, fineness = clamp(fwidth(cord) * 1.5, 0.0, 1.0);
	o.Albedo *= mix(0.55 + 0.6 * abs(sin(cord * 3.14159)), 0.93, fineness);
	o.Roughness = 0.26 + 0.2 * heat;
	// The key hangs close above, so the turns shine most in their upper half.
	float down = (place.y - i.WorldPosition.y) / 0.3;
	o.Custom[0] = vec4(smoothstep(place.w - 0.03, place.w - 0.13, i.WorldPosition.x), 0.25 + 1.6 * exp(-pow((down - 0.3) / 0.24, 2.0)), 0.0, 0.0);
}

// Upright turns: a lamp runs up and down them as one long streak, wherever it stands, and what is left
// of it round them is a soft sheen.
vec3 CopperLight(SurfaceOutput s, LightSample l) {
	vec3 view = normalize(lighting.Eye.xyz - inWorldPosition);
	float side = max(dot(s.Normal, l.Direction), 0.0);
	vec3 halfway = normalize(view + l.Direction);
	vec3 flat_ = normalize(vec3(halfway.x, halfway.y * 0.25, halfway.z));
	float streak = pow(max(dot(s.Normal, flat_), 0.0), 90.0) * exp(-halfway.y * halfway.y * 1.2) * smoothstep(0.0, 0.2, side) * s.Custom[0].y;
	float shine = min(BrdfGgx(s.Normal, view, l.Direction, s.Roughness), 2.0);
	vec3 metal = s.Albedo * (side * 0.3 + shine * 0.6 + streak * 1.6) + vec3(1.0, 0.8, 0.62) * streak * 0.35;
	return metal * s.Custom[0].x * l.Colour * l.Shadow;
}

// Thick blue glass over windings: the eye looks two centimetres down into it.
void GlassSurface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 bent = refract(-i.View, i.Normal, 0.66);
	vec2 on = vec2(i.WorldPosition.z - place.z, place.x - i.WorldPosition.x);
	vec2 deep = on + vec2(bent.z, -bent.x) / max(-bent.y, 0.25) * 0.024;
	float top = smoothstep(0.6, 0.9, i.Normal.y);
	float board = abs(fract(deep.x / 0.126 + 0.5) - 0.5) * 0.126;
	float wound = abs(sin(deep.y * 3.14159 / 0.0085));
	float pixel = clamp(fwidth(deep.y) / 0.0085, 0.0, 1.0);
	wound = mix(wound, 0.64, pixel);
	float round_ = sqrt(max(1.0 - pow(board / 0.052, 2.0), 0.0));
	float coil = smoothstep(0.054, 0.05, board) * (0.25 + 0.75 * wound) * (0.35 + 0.65 * round_);
	float bar = smoothstep(0.0045, 0.0035, abs(deep.x)) + smoothstep(0.006, 0.005, abs(abs(deep.y) - 0.17));
	vec3 inside = vec3(0.75, 0.5, 0.36) * coil + vec3(0.55) * clamp(bar, 0.0, 1.0);
	float way = 1.0 / max(-bent.y, 0.3);
	float dust = LookFbm(vec3(on * 14.0, 1.0));
	float wipe = smoothstep(0.35, 0.7, LookNoise(vec3(on.x * 22.0 + on.y * 9.0, on.y * 5.0, 2.0)));
	o.Albedo = mix(TINT * 0.4, inside * pow(TINT * 1.5, vec3(way * 0.75)), top);
	o.Custom[0] = vec4(dust * wipe * 0.05 + 0.012 * smoothstep(0.25, 0.262, max(abs(on.x), abs(on.y))), smoothstep(place.w - 0.03, place.w - 0.13, i.WorldPosition.x), 0.0, 0.0);
	o.Roughness = 0.07 + 0.12 * dust * wipe;
	// The row of lamps in the slot lies mirrored in it as a streak. A true mirror would show it a hand's
	// breadth deeper in the wall, where the frame hides it from the camera.
	vec3 ray = reflect(-i.View, i.Normal);
	float mirror = 0.05 + 0.95 * pow(1.0 - clamp(dot(i.Normal, i.View), 0.0, 1.0), 5.0);
	float run = (place.w + 0.05 - i.WorldPosition.x) / max(ray.x, 0.02);
	vec2 hit = vec2(i.WorldPosition.z - place.z + ray.z * run, i.WorldPosition.y - place.y + ray.y * run);
	float off = abs(hit.y - 0.052 - 0.004 * (dust - 0.5)), ends = smoothstep(0.36, 0.26, abs(hit.x + 0.28));
	float cells = 0.55 + 0.45 * smoothstep(0.12, 0.3, abs(fract(hit.x / 0.042) - 0.5));
	float row = step(0.02, ray.x) * ends * (0.34 * smoothstep(0.0075, 0.002, off) * cells + 0.012 * exp(-off * off / 0.0006));
	o.Emissive = vec3(1.0, 0.5, 0.12) * 4.0 * row * mirror * lamps * top;
}

vec3 GlassLight(SurfaceOutput s, LightSample l) {
	vec3 view = normalize(lighting.Eye.xyz - inWorldPosition);
	float side = max(dot(s.Normal, l.Direction), 0.0);
	float shine = BrdfGgx(s.Normal, view, l.Direction, max(s.Roughness, 0.09)) * 0.05;
	return (s.Albedo * side + s.Custom[0].x * side + shine) * s.Custom[0].y * l.Colour * l.Shadow;
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	if (kind > 1.5) GlassSurface(i, o);
	else if (kind > 0.5) CopperSurface(i, o);
	else SteelSurface(i, o);
}

vec3 Light(SurfaceOutput s, LightSample l) {
	if (kind > 1.5) return GlassLight(s, l);
	return kind > 0.5 ? CopperLight(s, l) : SteelLight(s, l);
}
]]

-- What the engine itself lights: films on a wall, lettering and the floor. `kind` tells them apart in one
-- shader, as in BENCH.
local PAINT = [[
#include "engine/look"
#pragma parameter float kind = 0 // 0 film, 1 lettering, 2 the floor of the cryo bay
// It fills the gap behind `kind`: there are sixteen numbers in rows of four, and no vector runs over a row.
#pragma parameter vec2 stands = 0, 0 // floor: how firmly the left and the right boot stand
#pragma parameter vec4 door = 0, 0, 0, 0 // floor: middle in the world, w half its width
#pragma parameter vec4 strips = 0, 0, 0, 0 // floor: x of both, height, first z; w how long
#pragma parameter vec4 ankles = 0, 0, 0, 0 // floor: x and z of the left and the right one in the world

// A steel floor under a film of water: puddles in its low places, tread and scuffs between them,
// and hoar by the walls. The engine's rays do the mirroring, which wants it smooth. Its texture
// coordinates are those of the kit's Metal, three metres to one.
// How much of a ceiling strip is lit `along` metres behind the first: one every 2.2 m, 0.9 long, and
// alive are number 0 and 3 at the left, 1 and 4 at the right, as Cryo builds them.
float Strip(float along, bool left, float soft) {
	float number = floor((along - 0.5) / 2.2 + 0.5);
	float off = abs(along - 0.5 - number * 2.2) - 0.45;
	float alive = number > -0.5 && along < strips.w && int(mod(number + 0.5, 3.0)) == (left ? 0 : 1) ? 1.0 : 0.0;
	return alive * (1.0 - smoothstep(-soft, soft, off));
}

// How much light a boot that points down the aisle keeps from the floor: nearly all of it under the
// sole, and less and less for a hand's breadth round it.
float Trodden(vec2 from, float firm) {
	float near = length(max(abs(from - vec2(0.0, -0.065)) - vec2(0.04, 0.15), 0.0));
	return firm * (0.4 * smoothstep(0.06, 0.015, near) + 0.58 * exp(-near * near / 0.013));
}

void FloorSurface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 piece = i.Attributes[0];
	vec2 p = i.MeshUV * 3.0 + piece.x * vec2(17.0, 31.0);
	float broad = LookFbm(vec3(p * 1.7, 1.0));
	float mid = LookFbm(vec3(p * 9.0, 2.0));
	float fine = LookNoise(vec3(p * 160.0, 3.0));
	float scuff = LookNoise(vec3(p.x * 14.0, p.y * 210.0, 4.0));
	float wet = smoothstep(0.3, 0.47, broad + (mid - 0.5) * 0.25 - piece.y * 0.1);
	float stain = smoothstep(0.35, 0.8, mid);
	o.Albedo = mix(vec3(0.19, 0.2, 0.21), vec3(0.09, 0.087, 0.083), stain * (1.0 - 0.6 * wet)) * (1.0 - 0.35 * wet) * (0.8 + 0.4 * fine);
	// What it mirrors itself, below, wants water as smooth as it is. A lamp's highlight in that would be a
	// burnt hole, so for lamps the water is stirred: a wide soft patch.
	float even = mix(0.24 + 0.16 * fine + 0.14 * scuff, 0.05 + 0.05 * mid, wet);
	o.Roughness = mix(0.42 + 0.12 * fine + 0.1 * scuff, 0.3 + 0.12 * mid, wet);
	o.Metalness = mix(0.72, 0.86, wet);
	o.Occlusion = 1.0 - 0.6 * piece.z;
	float e = 0.02;
	vec2 slope = vec2(LookNoise(vec3((p + vec2(e, 0.0)) * 30.0, 5.0)), LookNoise(vec3((p + vec2(0.0, e)) * 30.0, 5.0))) - LookNoise(vec3(p * 30.0, 5.0));
	o.Normal = normalize(i.Normal + vec3(slope.x, 0.0, slope.y) * mix(0.09, 0.012, wet));

	// The door and the strips lie in it as long streaks, also where no light is traced: the rougher
	// the floor and the longer the way, the wider they run out, and most of all towards the eye.
	vec3 ray = reflect(-i.View, normalize(i.Normal + vec3(slope.x, 0.0, slope.y) * mix(0.03, 0.01, wet)));
	vec3 seen = vec3(0.0);
	if (ray.z < -0.02 && ray.y > 0.0) {
		float far = max((door.z - i.WorldPosition.z) / ray.z, 0.0);
		vec2 soft = (0.03 + far * even * 0.35) * vec2(1.0, 2.5);
		// The sliding leaf covers half a metre of the opening at the right.
		vec2 open = vec2(door.w - 0.25, 1.0);
		vec2 off = abs(i.WorldPosition.xy + ray.xy * far - door.xy + vec2(0.25, 0.0)) - open;
		vec2 lit = smoothstep(soft, -soft, off) * min(open / soft, vec2(1.0));
		seen += vec3(1.0, 0.34, 0.06) * 0.42 * lit.x * lit.y;
	}
	if (ray.y > 0.05) {
		float far = (strips.y - i.WorldPosition.y) / ray.y;
		vec2 hit = i.WorldPosition.xz + ray.xz * far;
		float soft = 0.05 + far * even * 0.4;
		float across = abs(abs(hit.x - door.x) - strips.x);
		seen += vec3(0.5, 0.78, 1.0) * 1.6 * smoothstep(soft, 0.0, across) * min(0.06 / soft, 1.0) * Strip(strips.z - hit.y, hit.x < door.x, soft);
	}
	float grazing = pow(1.0 - clamp(dot(i.Normal, i.View), 0.0, 1.0), 5.0);
	o.Emissive = seen * mix(o.Albedo * 0.8, vec3(1.0), grazing) * mix(0.55, 1.0, wet) * o.Occlusion;
	// Under a boot even the shine of the steel goes, so there it is as dull as it is dark.
	float trodden = 1.0 - min(Trodden(i.WorldPosition.xz - ankles.xy, stands.x) + Trodden(i.WorldPosition.xz - ankles.zw, stands.y), 0.97);
	o.Albedo *= trodden;
	o.Emissive *= trodden;
	o.Occlusion *= trodden;
	o.Roughness = mix(0.9, o.Roughness, trodden);
}

// Scratches of one lean: rows `apart` metres from each other, of which few carry a stroke, and that a
// short one.
float Scratches(vec2 at, float lean, float apart, float few, float pixel) {
	vec2 q = vec2(at.x * cos(lean) + at.y * sin(lean), at.y * cos(lean) - at.x * sin(lean));
	q.y += 0.004 * sin(q.x * 9.0 + lean * 20.0);
	float row = floor(q.y / apart);
	vec3 random = LookHash3(vec3(row, lean * 40.0, 3.0));
	float off = abs(q.y - (row + 0.2 + 0.6 * random.x) * apart), thin = 0.0002 + 0.0005 * random.y * random.y;
	float stroke = smoothstep(few, few + 0.12, LookNoise(vec3(q.x * (8.0 + 20.0 * random.z), row * 7.3, lean * 10.0)));
	return stroke * (1.0 - smoothstep(thin, thin + pixel, off)) * min(1.0, 2.2 * thin / pixel + 0.35);
}

// Where hands and tools come every day: bare scratches, and grease that fingers left in dabs and wiped
// along. `near` is 0 in the middle and 1 at the edge.
void Handled(vec2 near, vec2 at, float broad, inout SurfaceOutput o) {
	float pixel = max(length(fwidth(at)) * 0.7, 1e-5);
	float often = smoothstep(1.0, 0.35, length(near) + (broad - 0.5) * 0.9);
	// Most run the way things are pulled across, few up and down.
	float bare = max(Scratches(at, 0.07, 0.006, 0.66, pixel), Scratches(at, -0.09, 0.009, 0.7, pixel));
	bare = max(bare, max(Scratches(at, 0.24, 0.023, 0.76, pixel), 0.8 * Scratches(at, 1.42, 0.017, 0.71, pixel)));
	float wiped = LookFbm(vec3(at.x * 16.0 + at.y * 9.0, at.y * 34.0 - at.x * 12.0, 6.0));
	float dabs = smoothstep(0.56, 0.7, LookNoise(vec3(at * 46.0, 8.0))) * smoothstep(0.45, 0.6, LookNoise(vec3(at * 11.0, 9.0)));
	float grease = max(smoothstep(0.4, 0.62, wiped), dabs * 0.9);
	bare *= smoothstep(0.1, 0.5, often);
	grease *= often;
	// Nothing of it ends at the straight edge of its sheet.
	float inside = smoothstep(1.0, 0.72, max(abs(near.x), abs(near.y)));
	bare *= inside;
	grease *= inside;
	o.Albedo = mix(vec3(0.022, 0.018, 0.014), vec3(0.52, 0.5, 0.47), bare);
	o.Roughness = mix(0.24, 0.35, bare);
	o.Alpha = clamp(max(bare * 0.55, grease * 0.8), 0.0, 0.9);
}

// Dirt as a thin film before a wall. `Attribute0` is the place on the piece in metres from its
// middle and half its size; a height below zero says that the piece is round, for a fitting. A width below
// zero is a place that hands and tools have worn, and both below zero the shine of lamps.
void FilmSurface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 a = i.Attributes[0];
	vec3 at = i.Attributes[1].xyz;
	vec2 size = abs(a.zw);
	float broad = LookFbm(at * 6.0);
	if (a.z < 0.0 && a.w < 0.0) {
		// What small lamps throw on the paint round them. It takes nothing of the wall away.
		float round_ = length(a.xy / size), worn = LookFbm(at * vec3(30.0, 18.0, 30.0));
		o.Albedo = vec3(0.0);
		o.Alpha = 0.12 * smoothstep(1.0, 0.8, round_);
		o.Emissive = inColour.rgb * vec3(1.0, 0.5, 0.13) * 2.6 * exp(-round_ * round_ * 4.5) * (0.45 + 1.1 * worn);
		return;
	}
	if (a.z < 0.0) {
		Handled(a.xy / size, vec2(at.x + at.z, at.y), broad, o);
		return;
	}
	float fine = LookFbm(at * 45.0 + 4.0);
	float across = at.x + at.z;
	float runs = smoothstep(0.52, 0.85, LookNoise(vec3(across * 75.0, at.y * 4.0, 2.0)) * 0.7 + LookNoise(vec3(across * 210.0, at.y * 6.0, 5.0)) * 0.3);
	float dirt;
	if (a.w > 0.0) {
		// A panel: dark in its joints, with threads that water drew down from the upper one.
		vec2 left = size - abs(a.xy);
		float joint = min(left.x, left.y);
		dirt = exp(-joint / (0.006 + 0.03 * broad * broad)) * (0.45 + 0.7 * fine);
		dirt += 0.75 * runs * smoothstep(0.35, 0.65, broad) * exp(-(size.y - a.y) / 0.17);
		dirt += 0.5 * smoothstep(0.5, 0.75, broad) * fine + 0.3 * smoothstep(0.2, 0.0, a.y + size.y) * fine;
	} else {
		float near = length(a.xy / size);
		dirt = smoothstep(1.0, 0.25, near + (fine - 0.5) * 0.7) * (0.5 + 0.6 * fine);
		dirt += 1.1 * runs * smoothstep(0.9, 0.2, abs(a.x) / size.x) * smoothstep(-size.y, 0.0, a.y) * step(a.y, 0.0);
	}
	o.Albedo = mix(vec3(0.03, 0.026, 0.022), vec3(0.075, 0.045, 0.024), smoothstep(0.4, 0.7, broad));
	o.Roughness = 0.9;
	o.Alpha = clamp(dirt * 0.72, 0.0, 0.85);
}

// Faded and rubbed, but never through, so that thin strokes stay whole from afar.
void PrintSurface(SurfaceInput i, inout SurfaceOutput o) {
	float rubbed = LookFbm(vec3(i.MeshUV * 30.0, i.Attributes[0].x * 9.0));
	o.Albedo = inColour.rgb * (0.8 + 0.5 * rubbed);
	o.Roughness = 0.6;
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	if (kind > 1.5) FloorSurface(i, o);
	else if (kind > 0.5) PrintSurface(i, o);
	else FilmSurface(i, o);
}
]]

local store = Instance.new("Folder")
store.Name = "DerelictSetBays"
store.Parent = ReplicatedStorage
local made: { [string]: Material } = {}

local shaders: { [string]: boolean } = {}

-- The material `name`, made once. Any number of them share the shader `shader` and differ in `values`,
-- which cost nothing, while the driver compiles each shader when the film loads.
function Frost.Look(name: string, shader: string, source: string, values: { [string]: any }?): Material
	local ready = made[name]
	if ready ~= nil then
		return ready
	end
	if not shaders[shader] then
		shaders[shader] = true
		local program = Instance.new("ShaderScript")
		program.Name = shader
		program.Source = source
		program.Parent = store
	end
	local material = Instance.new("Material")
	material.Name = name
	material.Shader = shader
	for key, value in values or {} do
		-- The method is not in the type of a material.
		(material :: any):SetMaterialParameter(key, value)
	end
	material.Parent = store
	made[name] = material
	return material
end

-- Things in a closed pod: `gloss` 0 for cloth and 1 for a face plate. `weave` is the metres that one
-- of the texture coordinates covers, `folds` how creased a cloth is and `rime` how much of it lies under
-- thick frost, both 0 to 1. `quilt` is the metres between the seams of a quilted cloth.
function Frost.Bed(gloss: number, weave: number, folds: number?, rime: number?, quilt: number?): Material
	local deep, white, seams = folds or 0, rime or 0, quilt or 0
	return Frost.Look(`BaysBed {gloss} {weave} {deep} {white} {seams}`, "BaysBed", BED, { gloss = gloss, weave = weave, folds = deep, rime = white, quilt = seams })
end

-- The quilted bedding of a pod, whose texture coordinates count its cushions of `size` metres. `open` is
-- for a pod without a pane before it.
function Frost.Bedding(size: number, open: boolean): Material
	local bare = if open then 1 else 0
	return Frost.Look(`BaysBedding {size} {bare}`, "BaysBed", BED, { weave = size, rime = 0.1, quilt = size, square = 1, open = bare })
end

function Frost.WetFloor(): Material
	return Frost.Look("BaysWetFloor", "BaysPaint", PAINT, { kind = 2 })
end

function Frost.Grating(span: number): Material
	return Frost.Look("BaysGrating", "BaysGrating", GRATING, { span = span })
end

function Frost.Print(): Material
	return Frost.Look("BaysPrint", "BaysPaint", PAINT, { kind = 1 })
end

-- `span` is the metres that one picture of the surface it takes the place of covers.
function Frost.Brushed(span: number): Material
	return Frost.Look("BaysBrushed", "BaysBench", BENCH, { kind = 0, span = span })
end

-- The module's own surfaces. Both want to be told their `place`.
function Frost.Copper(): Material
	return Frost.Look("BaysModuleCopper", "BaysBench", BENCH, { kind = 1 })
end

function Frost.BlueGlass(): Material
	return Frost.Look("BaysModuleGlass", "BaysBench", BENCH, { kind = 2 })
end

local function FrozenPane(): Material
	return Frost.Look("BaysFrostGlass", "BaysIce", ICE, { pane = 1 })
end

-- Geometry ------------------------------------------------------------------

local STRIDE = 56
type Sheet = { Vertices: buffer, Count: number, Indices: buffer, Corners: number, Low: Vector3, High: Vector3 }

local function NewSheet(vertices: number, corners: number): Sheet
	return {
		Vertices = buffer.create(vertices * STRIDE),
		Count = 0,
		Indices = buffer.create(corners * 4),
		Corners = 0,
		Low = Vector3.one * math.huge,
		High = Vector3.one * -math.huge,
	}
end

local function Put(sheet: Sheet, at: Vector3, normal: Vector3, a: number, b: number, c: number, d: number): number
	local index = sheet.Count
	local o, bytes = index * STRIDE, sheet.Vertices
	buffer.writef32(bytes, o, at.X)
	buffer.writef32(bytes, o + 4, at.Y)
	buffer.writef32(bytes, o + 8, at.Z)
	buffer.writef32(bytes, o + 12, normal.X)
	buffer.writef32(bytes, o + 16, normal.Y)
	buffer.writef32(bytes, o + 20, normal.Z)
	buffer.writef32(bytes, o + 24, a)
	buffer.writef32(bytes, o + 28, b)
	buffer.writef32(bytes, o + 32, c)
	buffer.writef32(bytes, o + 36, d)
	buffer.writef32(bytes, o + 40, at.X)
	buffer.writef32(bytes, o + 44, at.Y)
	buffer.writef32(bytes, o + 48, at.Z)
	sheet.Count = index + 1
	sheet.Low = sheet.Low:Min(at)
	sheet.High = sheet.High:Max(at)
	return index
end

local function Face(sheet: Sheet, a: number, b: number, c: number)
	local o = sheet.Corners * 4
	buffer.writeu32(sheet.Indices, o, a)
	buffer.writeu32(sheet.Indices, o + 4, b)
	buffer.writeu32(sheet.Indices, o + 8, c)
	sheet.Corners += 3
end

-- Meshes still to be handed to the engine.
local waiting: { () -> () } = {}

-- Hands over all meshes made so far and waits once for all of them: one takes some two ticks. Call
-- it before Place.
function Frost.Settle()
	local jobs = waiting
	waiting = {}
	Kit.Together(jobs)
end

-- A mesh once made is worn by any number of parts.
export type Piece = { Mesh: EditableMesh, Size: Vector3, Middle: CFrame, Material: Material, Transparency: number }

local function Finish(sheet: Sheet, name: string, material: Material, transparency: number): Piece
	local mesh = Instance.new("EditableMesh")
	mesh.Name = name
	local vertices = buffer.create(sheet.Count * STRIDE)
	buffer.copy(vertices, 0, sheet.Vertices, 0, sheet.Count * STRIDE)
	local indices = buffer.create(sheet.Corners * 4)
	buffer.copy(indices, 0, sheet.Indices, 0, sheet.Corners * 4)
	local layout: EditableMeshBufferLayout = {
		VertexCount = sheet.Count,
		IndexFormat = "u32",
		Stride = STRIDE,
		Position = 0,
		Normal = 12,
		Attribute0 = 24,
		Attribute1 = 40,
	}
	table.insert(waiting, function()
		assert(mesh:SetGeometryFromBuffer(layout, vertices, indices), `{name}: the geometry was refused`)
		mesh.Parent = store
	end)
	return {
		Mesh = mesh,
		Size = (sheet.High - sheet.Low):Max(Vector3.one * 1e-4),
		Middle = CFrame.new((sheet.High + sheet.Low) / 2),
		Material = material,
		Transparency = transparency,
	}
end

function Frost.Place(piece: Piece, parent: Instance, at: CFrame): MeshPart
	local part = Instance.new("MeshPart")
	part.Name = piece.Mesh.Name
	part.Anchored = true
	part.CanCollide = false
	part.CanQuery = false
	part.CanTouch = false
	part.CastShadow = false
	part.MeshId = piece.Mesh.ContentId
	part.Size = piece.Size
	part.CFrame = at * piece.Middle
	part.Transparency = piece.Transparency
	part.MaterialInstance = piece.Material
	part.Parent = parent
	return part
end

-- A closed line in the plane of X and Y with the way out of it at each point.
export type Line = { { At: Vector3, Out: Vector3 } }

-- The rim of a rounded opening, a point every `step` metres.
function Frost.Rim(width: number, height: number, corner: number, step: number): Line
	local line: Line = {}
	local x, y = width / 2 - corner, height / 2 - corner
	local function straight(from: Vector3, to: Vector3, out: Vector3)
		local count = math.max(1, math.round((to - from).Magnitude / step))
		for index = 0, count - 1 do
			table.insert(line, { At = from:Lerp(to, index / count), Out = out })
		end
	end
	local function bend(cx: number, cy: number, from: number)
		local count = math.max(2, math.round(corner * math.pi / 2 / step))
		for index = 0, count - 1 do
			local angle = from + math.pi / 2 * index / count
			local out = Vector3.new(math.cos(angle), math.sin(angle), 0)
			table.insert(line, { At = Vector3.new(cx, cy, 0) + out * corner, Out = out })
		end
	end
	local w, h = width / 2, height / 2
	straight(Vector3.new(w, -y, 0), Vector3.new(w, y, 0), Vector3.xAxis)
	bend(x, y, 0)
	straight(Vector3.new(x, h, 0), Vector3.new(-x, h, 0), Vector3.yAxis)
	bend(-x, y, math.pi / 2)
	straight(Vector3.new(-w, y, 0), Vector3.new(-w, -y, 0), -Vector3.xAxis)
	bend(-x, -y, math.pi)
	straight(Vector3.new(-x, -h, 0), Vector3.new(x, -h, 0), -Vector3.yAxis)
	bend(x, -y, math.pi * 1.5)
	return line
end

export type GrowOptions = {
	-- Crystals on a metre of the line, 420 unless said.
	Many: number?,
	-- Length of a long crystal in metres, 0.03 unless said.
	Long: number?,
	-- Radius of the rime they stand on, 0.012 unless said.
	Crust: number?,
	Seed: number?,
}

-- Ice on a line whose front is +Z: a lumpy crust, and crystals in clumps out of it, longer at the
-- foot. 2 tris a needle and 12 for one with barbs.
function Frost.Grow(name: string, line: Line, options: GrowOptions?): Piece
	local choice: GrowOptions = options or {}
	local long, crust, seed = choice.Long or 0.03, choice.Crust or 0.012, choice.Seed or 1
	local dice = Random.new(seed)
	local count = #line
	local total = 0
	for index, point in line do
		total += (line[index % count + 1].At - point.At).Magnitude
	end
	local crystals = math.floor(total * (choice.Many or 420))
	local SIDES = 7
	local sheet = NewSheet((count + 1) * (SIDES + 1) + crystals * 18, count * SIDES * 6 + crystals * 36)

	-- How much ice sits at a place of the line: clumps with bare gaps, and more low down.
	local function thick(at: Vector3): number
		local lumps = math.noise(at.X * 6 + seed * 3.1, at.Y * 6, seed) + 0.5 * math.noise(at.X * 19, at.Y * 19, seed + 7)
		local low = math.clamp(0.5 - at.Y * 0.45, 0, 1)
		return math.clamp(0.42 + lumps * 1.15 + low * 0.35, 0.06, 1.5)
	end

	for index = 0, count do
		local point = line[index % count + 1]
		local size = thick(point.At)
		for side = 0, SIDES do
			local angle = side / SIDES * math.pi * 2
			local way = point.Out * math.cos(angle) + Vector3.zAxis * math.sin(angle)
			local bump = math.noise(point.At.X * 70 + side * 1.7, point.At.Y * 70, side % SIDES * 2.3 + seed)
			local radius = crust * (0.35 + size * 0.75) * (1 + bump * 0.9)
			Put(sheet, point.At + way * radius, way, 0.35 + bump * 0.5, seed % 1, 0.25, 0)
		end
		if index > 0 then
			local a, b = (index - 1) * (SIDES + 1), index * (SIDES + 1)
			for side = 0, SIDES - 1 do
				Face(sheet, a + side, a + side + 1, b + side + 1)
				Face(sheet, a + side, b + side + 1, b + side)
			end
		end
	end

	-- Most of the fringe: one thin blade seen from both sides, 4 tris.
	local function needle(root: Vector3, way: Vector3, side: Vector3, length: number, random: number)
		local face = way:Cross(side)
		local wide = 0.0005 + length * 0.07
		for turned = -1, 1, 2 do
			local normal = face * turned
			local a = Put(sheet, root - side * wide, normal, 0.2, random, 0.6, 0)
			local b = Put(sheet, root + side * wide, normal, 0.2, random, 0.6, 0)
			local tip = Put(sheet, root + way * length, normal, 1, random, 0, 0)
			if turned > 0 then
				Face(sheet, a, tip, b)
			else
				Face(sheet, a, b, tip)
			end
		end
	end

	-- A flat spear with two pairs of barbs, front and back.
	local function crystal(root: Vector3, way: Vector3, side: Vector3, length: number, random: number)
		local face = way:Cross(side)
		local wide = length * dice:NextNumber(0.1, 0.17)
		local lean = side * length * dice:NextNumber(-0.12, 0.12)
		for turned = -1, 1, 2 do
			local normal = face * turned
			local a = Put(sheet, root - side * wide * 0.5, normal, 0, random, 0.7, 0)
			local b = Put(sheet, root + side * wide * 0.5, normal, 0, random, 0.7, 0)
			local c = Put(sheet, root + way * length * 0.45 + side * wide * 0.55, normal, 0.6, random, 0.2, 0)
			local d = Put(sheet, root + way * length * 0.45 - side * wide * 0.55, normal, 0.6, random, 0.2, 0)
			local tip = Put(sheet, root + way * length + lean, normal, 1, random, 0, 0)
			local function tri(p: number, q: number, r: number)
				if turned > 0 then
					Face(sheet, p, q, r)
				else
					Face(sheet, p, r, q)
				end
			end
			tri(a, c, b)
			tri(a, d, c)
			tri(d, tip, c)
			for hand = -1, 1, 2 do
				local from = root + way * length * dice:NextNumber(0.3, 0.5)
				local barb = (way * 0.75 + side * hand).Unit * length * dice:NextNumber(0.25, 0.45)
				local p = Put(sheet, from, normal, 0.5, random, 0.3, 0)
				local q = Put(sheet, from + way * wide * 0.9, normal, 0.6, random, 0.2, 0)
				local r = Put(sheet, from + barb, normal, 1, random, 0, 0)
				if hand > 0 then
					tri(p, q, r)
				else
					tri(p, r, q)
				end
			end
		end
	end

	local placed = 0
	while placed < crystals do
		placed += 1
		local point = line[dice:NextInteger(1, count)]
		local size = thick(point.At)
		if dice:NextNumber() * 1.1 > size then
			continue
		end
		local along = point.Out:Cross(Vector3.zAxis)
		local angle = dice:NextNumber(-0.35, 1.15) * math.pi / 2
		-- Out of the rim to either side and up off its face, and leaning along it.
		local hand = if dice:NextNumber() < 0.6 then 1 else -1
		local out = point.Out * hand * math.cos(angle) + Vector3.zAxis * math.sin(angle)
		local way = (out + along * dice:NextNumber(-0.9, 0.9)).Unit
		local spin = Vector3.new(dice:NextNumber(-1, 1), dice:NextNumber(-1, 1), dice:NextNumber(-1, 1))
		local side = way:Cross(spin)
		if side.Magnitude < 0.05 then
			continue
		end
		local length = long * size * (0.25 + dice:NextNumber() ^ 2.2)
		local root = point.At + along * dice:NextNumber(-0.01, 0.01) + out * crust * 0.35 * size
		-- Only the long ones have had time for barbs.
		if length > long * 0.72 then
			crystal(root, way, side.Unit, length, dice:NextNumber())
		else
			needle(root, way, side.Unit, length, dice:NextNumber())
		end
	end
	return Finish(sheet, name, Frost.Look("BaysIce", "BaysIce", ICE), 0)
end

-- A pane with a rounded outline that bulges `dome` metres to +Z.
function Frost.Pane(name: string, width: number, height: number, corner: number, dome: number, seed: number): Piece
	local COLUMNS, ROWS = 18, 34
	local sheet = NewSheet((COLUMNS + 1) * (ROWS + 1), COLUMNS * ROWS * 6)
	local w, h = width / 2, height / 2
	for row = 0, ROWS do
		for column = 0, COLUMNS do
			local s, t = column / COLUMNS * 2 - 1, row / ROWS * 2 - 1
			local y = t * h
			-- Rows get shorter within the round corners, so the grid ends on the outline.
			local into = math.max(math.abs(y) - (h - corner), 0)
			local half = w - corner + math.sqrt(math.max(corner * corner - into * into, 0))
			local x = s * half
			local qx, qy = math.abs(x) - (w - corner), math.abs(y) - (h - corner)
			local outside = math.sqrt(math.max(qx, 0) ^ 2 + math.max(qy, 0) ^ 2) + math.min(math.max(qx, qy), 0) - corner
			local z = dome * (1 - (x / w) ^ 2) * (1 - (y / h) ^ 4)
			local normal = Vector3.new(2 * dome * x / w / w, 4 * dome * (y / h) ^ 3 / h, 1).Unit
			Put(sheet, Vector3.new(x, y, z), normal, math.max(-outside, 0), seed, x, y)
		end
	end
	for row = 0, ROWS - 1 do
		for column = 0, COLUMNS - 1 do
			local a = row * (COLUMNS + 1) + column
			local d = a + COLUMNS + 1
			Face(sheet, a, a + 1, d + 1)
			Face(sheet, a, d + 1, d)
		end
	end
	local glass = FrozenPane()
	;(glass :: any):SetMaterialParameter("outline", Vector3.new(w, h, corner))
	return Finish(sheet, name, glass, 0.5)
end

-- A patch of dirt: the middle, +Z out of the wall, and its size in metres.
-- `Kind` is a panel unless said: a "Fitting", a place that is often "Handled", or the "Shine" of lamps.
export type Soil = { At: CFrame, Width: number, Height: number, Kind: ("Fitting" | "Handled" | "Shine")? }

-- All dirt of a wall in one mesh, 2 tris a patch.
function Frost.Grime(name: string, soils: { Soil }): Piece
	local sheet = NewSheet(#soils * 4, #soils * 6)
	for _, soil in soils do
		local w, h = soil.Width / 2, soil.Height / 2
		local wide = if soil.Kind == "Handled" or soil.Kind == "Shine" then -w else w
		local high = if soil.Kind == "Fitting" or soil.Kind == "Shine" then -h else h
		local first = sheet.Count
		for _, corner in { Vector2.new(-1, -1), Vector2.new(1, -1), Vector2.new(1, 1), Vector2.new(-1, 1) } do
			local x, y = corner.X * w, corner.Y * h
			Put(sheet, soil.At:PointToWorldSpace(Vector3.new(x, y, 0)), soil.At.ZVector, x, y, wide, high)
		end
		Face(sheet, first, first + 1, first + 2)
		Face(sheet, first, first + 2, first + 3)
	end
	return Finish(sheet, name, Frost.Look("BaysGrime", "BaysPaint", PAINT), 0.5)
end

-- Tells the panes and the floor what stands in the room to be mirrored, in the world.
function Frost.Mirrors(door: Vector3, doorHalf: number, stripX: number, stripY: number, firstZ: number, long: number)
	for _, material in { FrozenPane(), Frost.WetFloor() } do
		(material :: any):SetMaterialParameter("door", Rect.new(door.X, door.Y, door.Z, doorHalf))
		;(material :: any):SetMaterialParameter("strips", Rect.new(stripX, stripY, firstZ, long))
	end
end

-- Darkens the floor under the boots. Each is x and z of an ankle in the world and 0 to 1 for how firmly
-- the boot stands.
function Frost.Tread(left: Vector3, right: Vector3)
	local floor = Frost.WetFloor() :: any
	floor:SetMaterialParameter("ankles", Rect.new(left.X, left.Y, right.X, right.Y))
	floor:SetMaterialParameter("stands", Vector2.new(left.Z, right.Z))
end

return Frost
