--!strict
-- The surface shaders of the ice hall. `Materials` puts them into the world and names them on its looks.
--
-- Lamps give a surface plain diffuse light only, and there is no sky inside a hall to reflect. So each shader adds what
-- ice and silver need: highlights of the lamps, light that comes through from behind, and a faint room made of a few
-- soft lights. All of it follows the ambient light and the lamps, so it goes dark when the hall does.
--
-- `metre` is how many world units a metre of the models takes. Depths and grains are in metres of the model.

local Shaders = {}

-- Shared by all of them.
Shaders.Common = [[
#include "engine/look"

// Lamps that only these looks know, for the many small pools the engine has no lamps left for. The rooms put their own
// in front of this module (`Materials.Paint`); without them there are none. For a place in metres: where the lamp that
// reaches it hangs, its light there, and a wide soft light `side` that comes from `from`.
#ifndef PAINTED
void Painted(vec3 p, out vec3 lamp, out vec3 light, out vec3 side, out vec3 from) {
	lamp = light = side = vec3(0.0);
	from = vec3(0.0, 1.0, 0.0);
}
#endif

// How bright the air of the room is: the scale for every reflection that no lamp makes.
vec3 Air() { return lighting.Ambient.rgb + 0.35 * lighting.OutdoorAmbient.rgb; }

struct Lamps {
	vec3 Shine;    // highlights
	vec3 Through;  // light that comes through the body towards the eye
	vec3 Soft;     // light past the edge of shade, for skin and milk ice
	vec3 Reach;    // all light that arrives, from any side
	vec3 Lit;      // plain light of painted lamps, which the engine does not know
};

// One lamp's share. `colour` is its light where it arrives.
void AddLamp(inout Lamps l, vec3 colour, vec3 toLight, vec3 normal, vec3 body, vec3 view, float roughness) {
	l.Reach += colour;
	l.Shine += colour * BrdfGgx(normal, view, toLight, roughness);
	l.Through += colour * pow(max(dot(view, -normalize(toLight + body * 0.45)), 0.0), 3.0);
	l.Soft += colour * max(BrdfWrap(dot(body, toLight), 0.5) - max(dot(body, toLight), 0.0) * 0.6, 0.0);
}

// `normal` for highlights, `body` for what is under them, both in the world.
Lamps ReadLamps(vec3 at, vec3 normal, vec3 body, vec3 view, float roughness, float metre) {
	Lamps l = Lamps(vec3(0.0), vec3(0.0), vec3(0.0), vec3(0.0), vec3(0.0));
	for (int index = 0; index < MAX_LIGHTS; index++) {
		if (index >= int(lights.Count.x)) break;
		vec3 offset = lights.Position[index].xyz - at;
		float range = lights.Position[index].w;
		float distance = length(offset);
		if (range <= 0.0 || distance > range) continue;
		vec3 toLight = offset / max(distance, 1e-4);
		float ratio = distance / range;
		float window = max(1.0 - ratio * ratio, 0.0);
		float falloff = window * window / (1.0 + distance * distance);
		float cone = lights.Direction[index].w;
		if (cone > -1.0) falloff *= smoothstep(cone, mix(cone, 1.0, 0.1), dot(-toLight, normalize(lights.Direction[index].xyz)));
		if (falloff <= 0.0) continue;
		// A lamp has a size, so a highlight is never sharper than it.
		float wide = clamp(roughness + 0.10 * metre / max(distance, 0.1), 0.06, 1.0);
		AddLamp(l, lights.Colour[index].rgb * falloff, toLight, normal, body, view, wide);
	}
	vec3 place = at / max(metre, 1e-3), lamp, light, side, from;
	Painted(place, lamp, light, side, from);
	if (light.b > 0.0) {
		vec3 offset = lamp - place;
		float distance = max(length(offset), 1e-3);
		AddLamp(l, light, offset / distance, normal, body, view, clamp(roughness + 0.15 / distance, 0.1, 1.0));
		l.Lit += light * max(dot(normal, offset / distance), 0.0);
	}
	if (side.b > 0.001) {
		AddLamp(l, side, from, normal, body, view, max(roughness, 0.5));
		l.Lit += side * max(dot(normal, from), 0.0);
	}
	// The peak of a highlight on a smooth skin is thousands of times its lamp. A few such pixels, and bloom makes white
	// balls of them.
	l.Shine /= 1.0 + 0.2 * max(l.Shine.r, max(l.Shine.g, l.Shine.b));
	return l;
}

// The room as a mirror in it would show it: a dark floor, pale tall windows on two sides, lights in the crown.
vec3 Room(vec3 direction) {
	float up = direction.y;
	float around = atan(direction.x, direction.z);
	vec3 colour = mix(vec3(0.04, 0.13, 0.20), vec3(0.24, 0.57, 0.84), smoothstep(-0.5, 0.9, up));
	float window = smoothstep(0.55, 0.95, cos(around * 6.0)) * smoothstep(-0.12, 0.1, up) * smoothstep(0.75, 0.45, up);
	colour += vec3(0.55, 1.25, 1.55) * window * (0.45 + 0.55 * abs(sin(around)));
	colour += vec3(1.6, 2.1, 2.6) * smoothstep(0.90, 0.985, up);
	colour += vec3(0.45, 0.75, 1.25) * smoothstep(0.80, 0.97, cos(around)) * smoothstep(-0.35, -0.1, up) * smoothstep(0.12, -0.05, up);
	return colour;
}

float Schlick(float facing, float base) { return base + (1.0 - base) * pow(1.0 - clamp(facing, 0.0, 1.0), 5.0); }

// Specks that catch the eye. Each is a cell with a direction of its own, never smaller than a pixel, so they turn on
// and off softly as the eye moves and do not boil. `at` in metres.
float Glints(vec3 at, vec3 view, float grain, float share) {
	float pixel = max(length(dFdx(at)), length(dFdy(at)));
	float level = max(log2(max(pixel * 1.8, grain) / grain), 0.0);
	float whole = floor(level), sum = 0.0;
	for (int step = 0; step < 2; step++) {
		float cell = grain * exp2(whole + float(step));
		vec3 q = at / cell;
		vec3 id = floor(q);
		vec3 random = LookHash3(id + whole + float(step));
		if (random.x * 0.5 + random.y * 0.5 < 1.0 - share) {
			vec3 aim = normalize(LookHash3(id.zxy + 11.0 + whole + float(step)) * 2.0 - 1.0 + 1e-4);
			float lit = smoothstep(0.90, 1.0, abs(dot(aim, view)));
			float inside = smoothstep(0.55, 0.15, length(q - id - 0.5));
			sum += lit * inside * (step == 0 ? 1.0 - (level - whole) : level - whole) * exp2(-0.7 * (whole + float(step)));
		}
	}
	return sum;
}

// One axis of a projection along three axes: the place on that plane, and back.
vec2 Flat(vec3 p, int axis) { return axis == 0 ? p.zy : axis == 1 ? p.xz : p.xy; }
vec3 Lifted(vec2 q, int axis) { return axis == 0 ? vec3(0.0, q.y, q.x) : axis == 1 ? vec3(q.x, 0.0, q.y) : vec3(q, 0.0); }

vec3 AxisShares(vec3 normal) {
	vec3 share = pow(abs(normal), vec3(6.0));
	return share / max(share.x + share.y + share.z, 1e-4);
}
]]

-- Ice, clear or milky, and every cut stone. Cracks, sheets and bubbles hang at four depths under a skin with waves and
-- scratches; edges and thin places light up; frost grips it from above.
Shaders.Crystal = [[
#include "IceThroneCommon"
#pragma parameter float metre = 1
#pragma parameter vec3 body = 0.05, 0.20, 0.42  // looking straight in
#pragma parameter vec3 glow = 0.30, 0.72, 1.0   // what lights up inside
#pragma parameter float inner = 1               // how strongly
#pragma parameter float tiles = 0.5             // of the pictures, for each metre
#pragma parameter float deep = 0.35             // how far the eye reaches in, metres
#pragma parameter float frost = 0.35
#pragma parameter float mirror = 0.2            // how much of a mirror it is past plain ice
#pragma parameter float still = 0               // 1 takes the pattern from the world, for things that never move; 2 also lays the light in pools; below 0 it calms the pattern by as much, for wide walls (a look has room for 16 numbers and no more)
#pragma parameter float clear = 0               // how much shows through, where the part has some Transparency
#pragma parameter float rim = 1
#pragma parameter float sparkle = 0.5
#pragma texture insideMap
#pragma texture skinMap

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, metre);
	bool world = still > 0.5;
	bool seen = inColour.a < 0.995;
	if (seen && dot(i.Normal, i.View) < 0.0) discard;
	vec3 p = world ? i.WorldPosition / max(metre, 1e-3) : k.P;
	vec3 n = world ? i.Normal : k.N;
	vec3 v = world ? i.View : k.V;
	if (dot(n, v) < 0.0) n = -n;
	vec3 px = dFdx(p) * tiles, py = dFdy(p) * tiles;
	vec3 into = refract(-v, n, 1.0 / 1.31);
	vec3 travel = into / max(-dot(into, n), 0.35);

	vec3 share = AxisShares(n);
	vec3 slope = vec3(0.0);
	float rough = 0.0, grip = 0.0;
	float sheets = 0.0, bubbles = 0.0, cloud = 0.0, lines = 0.0, near = 0.0;
	// From afar the two deepest pictures are a blur that costs as much as the rest: they fade, and the others make up
	// for their light.
	float pixel = length(dFdx(p)) + length(dFdy(p));
	float close = smoothstep(0.022, 0.009, pixel);
	int layers = close > 0.0 ? 4 : 2;
	float sheetGain = 1.51 / (0.88 + 0.63 * close), cloudGain = 0.5 / (0.5 + 0.5 * close);
	for (int axis = 0; axis < 3; axis++) {
		if (share[axis] < 0.03) continue;
		vec2 dx = Flat(px, axis), dy = Flat(py, axis);
		vec2 uv = Flat(p, axis) * tiles + float(axis) * vec2(0.37, 0.61);
		vec4 skin = textureGrad(skinMap, uv * 1.3, dx * 1.3, dy * 1.3);
		slope += Lifted(skin.rg * 2.0 - 1.0, axis) * share[axis];
		rough += skin.b * share[axis];
		grip += skin.a * share[axis];
		for (int layer = 0; layer < layers; layer++) {
			// Each depth is turned its own way, so the picture's repeats never line up.
			float t = float(layer) / 3.0, turn = 0.5 + float(layer) * 2.1;
			mat2 way = mat2(cos(turn), sin(turn), -sin(turn), cos(turn)) * (1.0 - 0.13 * t);
			vec2 at = way * Flat(p + travel * deep * t * t, axis) * tiles + float(axis) * vec2(0.37, 0.61) + t * vec2(0.31, 0.17);
			vec4 held = textureGrad(insideMap, at, way * dx, way * dy);
			float shown = share[axis] * (layer < 2 ? 1.0 : close), fade = exp(-1.3 * t) * shown;
			sheets += held.r * fade * sheetGain * (layer == 0 ? 0.3 : 0.9);
			bubbles += held.g * fade * sheetGain * 0.7;
			lines += held.a * shown * (layer == 0 ? 0.9 : layer == 1 ? 0.45 : 0.12);
			cloud += held.b * shown * cloudGain * 0.5;
			if (layer == 0) near += held.a * share[axis];
		}
	}

	// The middle values are those of the picture, so a calmer body is as bright as a lively one.
	float calm = max(-still, 0.0);
	sheets = mix(sheets, 0.13, calm);
	lines = mix(lines, 0.02, calm);
	cloud = mix(cloud, 0.27, calm);
	slope *= 1.0 - 0.6 * calm;

	vec3 bumped = normalize(n + slope * 0.55);
	float facing = clamp(dot(bumped, v), 0.0, 1.0);
	vec3 worldNormal = world ? bumped : LookToWorld(k, bumped);

	// Frost lies on what looks up and in the rough patches of the skin.
	float upward = smoothstep(0.35, 0.95, i.Normal.y);
	float white = frost * (0.35 + 0.65 * (world ? 0.5 : upward));
	grip = clamp(grip * (0.35 + 1.1 * LookNoise(p * 0.9 + 3.0)) + 0.12 * (LookNoise(p * 7.0) - 0.5), 0.0, 1.0);
	float iced = smoothstep(1.0 - white, 1.30 - white, grip) * step(0.001, frost);

	// A line of light finer than a pixel breaks into dashes. So a curve fades as its radius nears the size of one, and
	// the rim of flat bevels, which are some 3 cm wide, as they do.
	float edge = pow(1.0 - facing, 3.0) * (world ? 1.0 : mix(0.25, 1.0, smoothstep(0.06, 0.025, pixel)));
	// A tight curve is a thin place: a bevel, a ridge, a tip.
	float thin = clamp(k.Bend * 0.05, 0.0, 1.0) * smoothstep(0.4, 1.4, 1.0 / max(k.Bend * pixel, 1e-3)) * (world ? 0.0 : 1.0);

	float milk = 0.30 + 0.70 * cloud;
	float held = sheets * 0.9 + lines * 0.8 + bubbles * 0.7;
	vec3 colour = i.Tint.rgb;
	vec3 albedo = body * colour * milk * 1.5 + glow * colour * held * 0.30;
	// Bluer than snow is: under teal lamps a neutral white turns grey-green.
	albedo = mix(albedo, vec3(0.56, 0.69, 1.0), iced * 0.85);

	float roughness = clamp(mix(0.05 + rough * 0.45, 0.75, iced), 0.045, 1.0);
	Lamps l = ReadLamps(i.WorldPosition, worldNormal, i.Normal, i.View, roughness, metre);
	vec3 air = Air();
	vec3 arrives = air * 0.9 + l.Reach * 0.13;

	// What the eye sees of the room off the skin, and off the far walls of the body.
	vec3 off = Room(reflect(-i.View, worldNormal));
	vec3 back = n.yzx * vec3(1.0, -1.0, 1.0);
	vec3 bent = reflect(into, normalize(back + n * 0.35 + slope * 0.4));
	vec3 inside = Room(world ? bent : LookToWorld(k, bent));

	float shine = Schlick(facing, 0.045 + 0.12 * mirror);
	vec3 light = off * air * shine * (1.0 - iced) * (world ? 0.8 : 1.8);
	light += inside * glow * air * (0.22 + 0.45 * mirror) * inner * (1.0 - iced) * (1.0 - 0.6 * edge);
	// Soft at the top, so a lamp close to a floor stays a glint and never a white patch. A flat face that stands turns
	// whole into the lamp, which is a grey smear on dark ice: there it is lower and takes the colour of the ice.
	vec3 glint = l.Shine * (shine * (world ? 1.6 : 3.0) + 0.04) * (1.0 - 0.8 * iced);
	glint *= world ? vec3(1.0) : mix(glow, vec3(1.0), 0.35);
	light += glint / (1.0 + (world ? 0.55 : 1.1) * max(glint.r, max(glint.g, glint.b)));
	light += glow * (held * 0.65 + milk * 0.10) * arrives * inner * (1.0 - 0.7 * iced);
	light += glow * (edge * 0.75 * rim + thin * 0.8 * rim) * arrives * inner;
	light += glow * l.Through * (0.25 + 0.75 * cloud + held) * inner * 0.8;
	light += vec3(0.8, 0.93, 1.0) * Glints(p, v, 0.0035, 0.35) * sparkle * (0.25 + 1.6 * iced + near) * (air * 6.0 + l.Reach * 0.9);

	// The part's own glow comes from within: stronger along sheets, cracks and edges.
	vec3 own = o.Emissive * (0.16 + 0.9 * held + 0.30 * cloud + 0.8 * edge + 0.5 * dot(inside, vec3(0.25)));

	// Light far under a floor lies in pools with dark between.
	if (still > 1.5) {
		float pool = 0.42 + 0.9 * smoothstep(0.30, 0.75, LookNoise(p * 0.55 + 7.0));
		own *= pool;
		light *= 0.45 + 0.55 * pool;
	}

	o.Albedo = albedo;
	o.Normal = worldNormal;
	// The lamps are done above. What the engine adds is the moon, which burns white on a skin as smooth as this one.
	o.Roughness = world ? roughness : max(roughness, 0.42);
	o.Metalness = mirror * 0.45 * (1.0 - iced);
	o.Emissive = light + own + albedo * l.Lit * (1.0 - o.Metalness);
	if (seen) o.Alpha = clamp(1.0 - clear * (1.0 - edge) * (1.0 - 0.75 * clamp(held + iced + thin, 0.0, 1.0)), 0.0, 1.0);
}
]]

-- The large crystals of the roof, seen from 10 m and more: broad sides light and dark by turns, a pale line along every
-- edge, and light that stands at the root and fades to the tip. crystal_hanging.py lays all three into the UV: U is how
-- far a point is from the edge of its side, in metres; V is the shade of the side, 0 to 7, plus how far it is from the
-- root, 0 to 1. The part's EmissiveStrength is the light at the root.
Shaders.Hanging = [[
#include "IceThroneCommon"
#pragma parameter float metre = 1
#pragma parameter vec3 body = 0.015, 0.10, 0.22
#pragma parameter float edge = 0.014   // half as wide as the pale line, metres
#pragma texture insideMap

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, metre);
	float shade = floor(i.MeshUV.y) / 7.0, down = fract(i.MeshUV.y);
	// Never finer than a pixel, and as much paler as it is wider then.
	float pixel = max(fwidth(i.MeshUV.x), 1e-4), wide = max(edge, pixel);
	float line = smoothstep(wide + pixel, wide, i.MeshUV.x) * min(edge / pixel, 1.0);
	float root = exp(-down * down * 6.0);
	vec3 share = AxisShares(k.N);
	int axis = share.x > share.y && share.x > share.z ? 0 : share.y > share.z ? 1 : 2;
	vec4 held = texture(insideMap, Flat(k.P, axis) * 0.4);
	float cloud = 0.65 + 0.5 * held.b + 0.35 * held.a;
	Lamps l = ReadLamps(i.WorldPosition, i.Normal, i.Normal, i.View, 0.35, metre);
	vec3 air = Air();
	float facing = clamp(dot(i.Normal, i.View), 0.0, 1.0);
	o.Albedo = i.Tint.rgb * body * (0.5 + shade) * cloud + vec3(0.02, 0.07, 0.10) * line;
	o.Roughness = 0.45;
	o.Emissive *= ((0.22 + 0.62 * shade) * root + 0.10 * shade * shade) * cloud + line * (0.06 + 0.30 * root);
	o.Emissive += Room(reflect(-i.View, i.Normal)) * air * Schlick(facing, 0.08) * 1.4;
	o.Emissive += l.Shine * Schlick(facing, 0.05) + o.Albedo * (l.Lit + l.Through * 0.8);
}
]]

-- Hoar frost and packed snow: feathers in relief, blue where light sinks in, specks on top.
Shaders.Frost = [[
#include "IceThroneCommon"
#pragma parameter float metre = 1
#pragma parameter vec3 shade = 0.32, 0.58, 0.90
#pragma parameter float tiles = 1.1
#pragma parameter float relief = 0.8
#pragma parameter float sparkle = 1
#pragma parameter float still = 0
#pragma texture frostMap

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, metre);
	bool world = still > 0.5;
	vec3 p = world ? i.WorldPosition / max(metre, 1e-3) : k.P;
	vec3 n = world ? i.Normal : k.N;
	vec3 v = world ? i.View : k.V;
	vec3 share = AxisShares(n), slope = vec3(0.0);
	vec3 px = dFdx(p) * tiles, py = dFdy(p) * tiles;
	float thick = 0.0;
	for (int axis = 0; axis < 3; axis++) {
		if (share[axis] < 0.03) continue;
		vec4 held = textureGrad(frostMap, Flat(p, axis) * tiles + float(axis) * vec2(0.37, 0.61), Flat(px, axis), Flat(py, axis));
		slope += Lifted(held.rg * 2.0 - 1.0, axis) * share[axis];
		thick += held.b * share[axis];
	}
	vec3 bumped = normalize(n + slope * relief);
	vec3 worldNormal = world ? bumped : LookToWorld(k, bumped);
	float edge = pow(1.0 - clamp(dot(bumped, v), 0.0, 1.0), 2.5);
	Lamps l = ReadLamps(i.WorldPosition, worldNormal, i.Normal, i.View, 0.6, metre);
	vec3 air = Air();
	o.Albedo = i.Tint.rgb * mix(shade, vec3(1.0), 0.35 + 0.65 * smoothstep(0.1, 0.75, thick));
	o.Normal = worldNormal;
	o.Roughness = 0.85;
	o.Specular = 0.5;
	o.Emissive += o.Albedo * l.Lit;
	o.Emissive += shade * (l.Soft * 0.35 + l.Through * 0.45 + (air + l.Reach * 0.12) * edge * 0.9);
	o.Emissive += vec3(0.85, 0.95, 1.0) * Glints(p, v, 0.003, 0.4) * sparkle * (air * 9.0 + l.Reach * 1.3);
}
]]

-- Signs that breathe: a slow swell that travels over the hall, a white heart and a coloured rim. The part's
-- EmissiveStrength is the light, so the scene can still dim a sign.
Shaders.Rune = [[
#include "IceThroneCommon"
#pragma parameter float metre = 1
#pragma parameter float breath = 0.30 // the share that comes and goes
#pragma parameter float core = 0.55   // how white it is, looked at straight

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 p = i.WorldPosition / max(metre, 1e-3);
	// Whole turns in the clock's thousand seconds, so it never jumps.
	float swell = 0.5 + 0.5 * sin(i.Time * 6.2831853 * 0.18 - dot(p, vec3(0.31, 0.22, 0.47)));
	float veil = LookNoise(p * 2.2 + vec3(0.0, i.Time * 0.12, 0.0));
	float facing = abs(dot(i.Normal, i.View));
	float power = 1.0 - breath + breath * swell * (0.55 + 0.9 * veil);
	float top = max(o.Emissive.r, max(o.Emissive.g, o.Emissive.b));
	o.Emissive = mix(o.Emissive, vec3(top), core * facing * facing * 0.35) * power * (0.55 + 0.45 * facing);
	o.Albedo *= 0.25;
	o.Roughness = 0.25;
}
]]

-- Stone and metal from two pictures: a skin (slope, roughness, wear) and, for stone, a colour.
Shaders.Stone = [[
#include "IceThroneCommon"
#pragma parameter float metre = 1
#pragma parameter float tiles = 0.4
#pragma parameter float relief = 0.6
#pragma parameter float metal = 0
#pragma parameter vec3 worn = 0.30, 0.42, 0.60 // the colour in the hollows of a metal
#pragma parameter float polish = 1
#pragma parameter float still = 0
#pragma parameter float inner = 0.4  // light in the stone itself
#pragma texture stoneMap
#pragma texture veinMap

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, metre);
	bool world = still > 0.5;
	vec3 p = world ? i.WorldPosition / max(metre, 1e-3) : k.P;
	vec3 n = world ? i.Normal : k.N;
	vec3 v = world ? i.View : k.V;
	vec3 share = AxisShares(n), slope = vec3(0.0), painted = vec3(0.0);
	vec3 px = dFdx(p) * tiles, py = dFdy(p) * tiles;
	float rough = 0.0, wear = 0.0;
	for (int axis = 0; axis < 3; axis++) {
		if (share[axis] < 0.03) continue;
		vec2 uv = Flat(p, axis) * tiles + float(axis) * vec2(0.37, 0.61);
		vec4 held = textureGrad(stoneMap, uv, Flat(px, axis), Flat(py, axis));
		slope += Lifted(held.rg * 2.0 - 1.0, axis) * share[axis];
		rough += held.b * share[axis];
		wear += held.a * share[axis];
		painted += (metal > 0.5 ? vec3(1.0) : textureGrad(veinMap, uv, Flat(px, axis), Flat(py, axis)).rgb) * share[axis];
	}
	vec3 bumped = normalize(n + slope * relief);
	vec3 worldNormal = world ? bumped : LookToWorld(k, bumped);
	float facing = clamp(dot(bumped, v), 0.0, 1.0);
	float edge = pow(1.0 - facing, 3.0);
	float roughness = clamp(rough / max(polish, 0.05), 0.08, 1.0);
	Lamps l = ReadLamps(i.WorldPosition, worldNormal, i.Normal, i.View, roughness, metre);
	vec3 air = Air();
	vec3 colour = i.Tint.rgb * painted;
	if (metal > 0.5) colour = mix(colour, colour * worn, wear * 0.8);
	vec3 base = mix(vec3(0.05), colour, metal);
	vec3 response = base + (1.0 - base) * pow(1.0 - facing, 5.0) * (1.0 - roughness);
	vec3 off = Room(reflect(-i.View, worldNormal));
	off = mix(off, vec3(0.13, 0.28, 0.40), clamp(roughness * 1.4, 0.0, 1.0));
	o.Albedo = colour;
	o.Normal = worldNormal;
	// For the moon, as on the crystals.
	o.Roughness = world ? roughness : max(roughness, 0.3);
	o.Metalness = metal * 0.85;
	o.Occlusion = metal > 0.5 ? 1.0 : 0.4 + 0.6 * wear;
	o.Emissive += off * air * response * mix(1.0, 2.4, metal) * (world ? 0.8 : 1.0);
	o.Emissive += l.Shine * response * mix(2.0, 1.6, metal);
	o.Emissive += colour * l.Lit * (1.0 - o.Metalness);
	o.Emissive += metal * colour * l.Reach * 0.05;
	o.Emissive += (1.0 - metal) * colour * inner * (l.Soft * 0.5 + l.Through * 0.4 + (air * 1.2 + l.Reach * 0.15) * edge);
}
]]

-- Leaded glass lit from behind. The night outside lies some metres past the pane, so it moves as the eye does.
-- The part's EmissiveStrength is that night. UVs in metres; the picture's alpha is the lead.
Shaders.Glass = [[
#include "IceThroneCommon"
#pragma parameter float metre = 1
#pragma parameter float tiles = 0.7
#pragma parameter float far = 5
#pragma texture paneMap

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 pane = texture(paneMap, i.MeshUV * tiles);
	float light = dot(pane.rgb, vec3(0.3, 0.5, 0.2));
	vec2 tilt = vec2(dFdx(light), dFdy(light));
	vec3 n = normalize(i.Normal + (dFdx(i.WorldPosition) * tilt.x + dFdy(i.WorldPosition) * tilt.y) * 6.0);
	vec3 p = i.WorldPosition / max(metre, 1e-3);
	vec3 past = p - i.View / max(abs(dot(i.View, i.Normal)), 0.25) * far;
	float cloud = LookFbm(past * 0.22 + vec3(i.Time * 0.01, 0.0, 0.0));
	float moon = 0.45 + 0.9 * smoothstep(0.35, 0.75, cloud);
	float lead = pane.a;
	float facing = abs(dot(n, i.View));
	Lamps l = ReadLamps(i.WorldPosition, n, i.Normal, i.View, 0.18, metre);
	vec3 through = pow(max(pane.rgb, vec3(0.0)), vec3(1.25)) * moon * (0.55 + 0.45 * facing);
	// Mostly one colour, the part's, so that a window is teal from afar and its cells differ from near.
	through = mix(through, vec3(dot(through, vec3(0.2, 0.5, 0.3))), 0.6);
	o.Emissive = through * o.Emissive * (1.0 - lead);
	o.Emissive += Room(reflect(-i.View, n)) * Air() * Schlick(facing, 0.05) * 1.4 * (1.0 - 0.6 * lead);
	// Soft at the top, or a lamp mirrored in a pane is a white hole in it.
	vec3 glint = l.Shine * mix(0.12, 0.35, lead);
	o.Emissive += glint / (1.0 + 4.0 * max(glint.r, max(glint.g, glint.b)));
	o.Albedo = mix(pane.rgb * i.Tint.rgb * 0.35, vec3(0.10, 0.14, 0.20), lead);
	o.Normal = n;
	o.Roughness = mix(0.10, 0.45, lead);
	o.Metalness = lead * 0.7;
}
]]

-- Cloth: the pile of a carpet, silk, and sheer cloth where the part has some Transparency. It keeps the material's own
-- maps. UVs in metres, but `across` threads stay right at any size. Silver thread is the colour map's alpha.
Shaders.Cloth = [[
#include "IceThroneCommon"
#pragma parameter float weave = 40     // tiles of the thread for each unit of UV along V
#pragma parameter float stretch = 1    // times that along U
#pragma parameter float relief = 0.5
#pragma parameter float fuzz = 1       // light on the edge of the pile
#pragma parameter vec3 shade = 0.25, 0.45, 0.95 // the colour folds glow with
#pragma parameter float silk = 0       // 1 is satin with long highlights
#pragma parameter float thread = 0     // 1 reads silver thread from the colour map's alpha
#pragma parameter float cover = 1      // how much a sheer cloth hides, looked at straight
#pragma parameter float metre = 1
#pragma texture weaveMap

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 geometric = dot(i.Normal, i.View) < 0.0 ? -i.Normal : i.Normal;
	i.Normal = geometric;
	o.Normal = geometric;
	DefaultSurface(i, o);
	vec4 held = texture(weaveMap, i.MeshUV * vec2(stretch, 1.0) * weave);
	mat3 frame = CotangentFrame(geometric, i.WorldPosition, i.MeshUV);
	// Where threads are finer than a pixel their slopes are only noise.
	float near = smoothstep(1.2, 0.25, length(fwidth(i.MeshUV * vec2(stretch, 1.0) * weave)) * 16.0);
	vec3 n = normalize(o.Normal + frame * vec3(held.rg * 2.0 - 1.0, 0.0) * relief * near);
	float silver = thread > 0.5 ? smoothstep(0.35, 0.8, texture(colourMap, i.MeshUV).a) : 0.0;
	if (thread > 0.5) o.Albedo = i.Tint.rgb * texture(colourMap, i.MeshUV).rgb;
	float facing = clamp(dot(n, i.View), 0.0, 1.0);
	float edge = pow(1.0 - facing, 2.5);
	Lamps l = ReadLamps(i.WorldPosition, n, geometric, i.View, mix(0.55, 0.34, max(silk, silver)), metre);
	vec3 air = Air();
	vec3 along = normalize(frame[1]);
	float satin = 0.0;
	if (silk > 0.0) {
		// Bent rather than round highlights, from the threads that run down the cloth.
		vec3 up = normalize(i.View + vec3(0.0, 0.9, 0.0));
		satin = pow(sqrt(max(1.0 - pow(dot(along, up), 2.0), 0.0)), 24.0) * pow(facing, 1.5);
	}
	o.Albedo *= mix(1.0, 0.72 + 0.45 * held.b, near) * (0.92 + 0.16 * held.a);
	o.Normal = n;
	o.Roughness = mix(mix(0.92, 0.42, silk), 0.32, silver);
	o.Metalness = silver * 0.6;
	o.Specular = 0.6;
	o.Emissive += mix(o.Albedo, vec3(1.0), 0.15) * shade * edge * fuzz * (air * 2.2 + l.Reach * 0.30);
	o.Emissive += o.Albedo * shade * (l.Soft * 0.4 + l.Through * 0.9) * max(silk, 1.0 - cover);
	o.Emissive += o.Albedo * l.Lit;
	o.Emissive += o.Albedo * satin * silk * (air * 2.6 + l.Reach * 0.4);
	o.Emissive += l.Shine * mix(0.04 + 0.16 * silk, 0.65, silver);
	o.Emissive += silver * o.Albedo * Room(reflect(-i.View, n)) * air * 1.4;
	if (inColour.a < 0.995) o.Alpha = clamp(mix(cover, 1.0, edge) * (0.80 + 0.35 * held.b * near), 0.0, 1.0);
}
]]

-- Skin that light goes a little way into: soft at the edge of shade, warm where it is thin, a sheen and no plastic.
Shaders.Skin = [[
#include "IceThroneCommon"
#pragma parameter vec3 blood = 0.95, 0.36, 0.30
#pragma parameter float metre = 1
#pragma parameter vec3 cold = 0.45, 0.72, 1.0

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	o.Roughness = 0.46;
	DefaultSurface(i, o);
	float facing = clamp(dot(o.Normal, i.View), 0.0, 1.0);
	float edge = pow(1.0 - facing, 3.0);
	Lamps wide = ReadLamps(i.WorldPosition, o.Normal, i.Normal, i.View, o.Roughness, metre);
	Lamps tight = ReadLamps(i.WorldPosition, o.Normal, i.Normal, i.View, 0.28, metre);
	vec3 air = Air();
	float curve = clamp(SurfaceCurvature() * metre * 0.02, 0.0, 1.0);
	o.Emissive += o.Albedo * mix(vec3(0.9), blood, 0.65) * wide.Soft * (0.55 + 0.5 * curve);
	o.Emissive += o.Albedo * blood * wide.Through * 0.25 * curve;
	o.Emissive += wide.Shine * 0.050 + tight.Shine * 0.022;
	o.Emissive += cold * edge * (air * 0.9 + wide.Reach * 0.10);
	// The air of the hall is blue; skin gives back its warm part, so she looks alive beside the ice.
	o.Emissive += o.Albedo * vec3(2.6, 1.35, 0.80) * dot(air, vec3(0.33)) * 0.75;
	o.Specular = 0.5;
}
]]

-- A wet eye: its own maps, a tight lamp point and the windows of the hall on top.
Shaders.Eye = [[
#include "IceThroneCommon"
#pragma parameter float metre = 1

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	DefaultSurface(i, o);
	Lamps l = ReadLamps(i.WorldPosition, i.Normal, i.Normal, i.View, 0.07, metre);
	float facing = clamp(dot(i.Normal, i.View), 0.0, 1.0);
	vec3 air = Air();
	o.Roughness = 0.08;
	o.Emissive += min(l.Shine * 0.05, vec3(1.5));
	o.Emissive += Room(reflect(-i.View, i.Normal)) * air * Schlick(facing, 0.05) * 1.5;
	o.Emissive += o.Albedo * (air * 0.9 + l.Reach * 0.08);
}
]]

-- Hair along V: two bands of shine that sit apart, strands and gaps between locks.
Shaders.Hair = [[
#include "IceThroneCommon"
#pragma parameter vec3 deepTint = 0.60, 0.70, 0.90 // between the locks
#pragma parameter float metre = 1
#pragma parameter vec2 tiles = 3, 0.6
#pragma parameter float shine = 1
#pragma texture strandMap

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 geometric = dot(i.Normal, i.View) < 0.0 ? -i.Normal : i.Normal;
	i.Normal = geometric;
	o.Normal = geometric;
	DefaultSurface(i, o);
	vec4 held = texture(strandMap, i.MeshUV * tiles);
	mat3 frame = CotangentFrame(geometric, i.WorldPosition, i.MeshUV);
	vec3 along = normalize(frame[1]);
	float facing = clamp(dot(geometric, i.View), 0.0, 1.0);
	float edge = pow(1.0 - facing, 2.5);
	vec3 low = normalize(along + geometric * (held.g - 0.5) * 0.45 - geometric * 0.10);
	vec3 high = normalize(along + geometric * (held.g - 0.5) * 0.45 + geometric * 0.12);
	vec3 first = vec3(0.0), second = vec3(0.0);
	for (int index = 0; index < MAX_LIGHTS; index++) {
		if (index >= int(lights.Count.x)) break;
		vec3 offset = lights.Position[index].xyz - i.WorldPosition;
		float distance = length(offset), range = lights.Position[index].w;
		if (range <= 0.0 || distance > range) continue;
		float window = max(1.0 - distance * distance / (range * range), 0.0);
		vec3 toLight = offset / max(distance, 1e-4);
		vec3 colour = lights.Colour[index].rgb * window * window / (1.0 + distance * distance) * smoothstep(-0.3, 0.4, dot(geometric, toLight));
		first += colour * BrdfStrand(low, i.View, toLight, 90.0);
		second += colour * BrdfStrand(high, i.View, toLight, 26.0);
	}
	Lamps l = ReadLamps(i.WorldPosition, geometric, geometric, i.View, 0.5, metre);
	vec3 air = Air();
	// The windows of the hall make the same two bands when no lamp is near.
	vec3 above = normalize(vec3(0.25, 0.85, 0.45));
	first += air * 1.6 * BrdfStrand(low, i.View, above, 90.0);
	second += air * 1.4 * BrdfStrand(high, i.View, above, 26.0);
	o.Albedo *= mix(deepTint, vec3(1.0), clamp(held.b * 0.7 + held.r * 0.45, 0.0, 1.0));
	o.Normal = normalize(geometric + frame[0] * (held.r - 0.5) * 0.5);
	o.Roughness = 0.55;
	o.Emissive += (first * 0.55 + second * o.Albedo * 0.35) * shine * (0.35 + 0.9 * held.r);
	o.Emissive += o.Albedo * vec3(1.9, 1.35, 0.85) * dot(air, vec3(0.33)) * 0.75;
	o.Emissive += o.Albedo * deepTint * (l.Soft * 0.35 + l.Through * 0.8 + (air * 1.4 + l.Reach * 0.15) * edge);
}
]]

return Shaders
