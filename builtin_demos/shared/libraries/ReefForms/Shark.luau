--!native
--!strict
--!optimize 2
-- Sharks: a grey reef shark or a blacktip, which share one mesh, and a scalloped hammerhead. One shader paints
-- them, and swims them with a wave that grows towards the tail.

local Loft = require(script.Parent.Loft)
local Look = require(script.Parent.Parent.ReefKit.Look)
local Mesh = require(script.Parent.Parent.ReefKit.Mesh)

local Shark = {}

local function Smooth(t: number): number
	return t * t * (3 - 2 * t)
end

-- How far behind the nose the middle of a shark is, in lengths. It turns about there.
local NOSE = 0.42

-- Free rows: how far back 0 to 1, tone from belly -1 to back 1, what it is (0 skin, 1 fin,
-- 2 eye) and how far out on a fin; then which fin, how far back on it, shade, and an eye's distance from its
-- middle; then the place at rest and how much a fin gives.
local SHADER = [[
#include "engine/look"
#pragma parameter float phase = 0
#pragma parameter float drive = 1 // how hard it swims
#pragma parameter float turn = 0  // its way's bend, a length to the right
#pragma parameter float climb = 0
#pragma parameter float size = 2
#pragma parameter float kind = 0  // 0 grey reef shark, 1 blacktip, 2 hammerhead
#pragma parameter float seed = 0
void Vertex(inout VertexInput v) {
	vec3 p = v.Attribute[2].xyz;
	float give = v.Attribute[2].w;
	// The skin's light turns with it: the point and three steps from it all swim the same way.
	vec3 n = normalize(TurnToWorld(vec4(-v.Rotation.xyz, v.Rotation.w), v.Normal));
	vec3 a = normalize(cross(n, abs(n.y) < 0.9 ? vec3(0, 1, 0) : vec3(1, 0, 0))), b = cross(n, a);
	vec3 from[4] = vec3[4](p, p + a * 0.002, p + b * 0.002, p + vec3(0, 0, 0.004)), to[4];
	for (int k = 0; k < 4; k++) {
		vec3 q = from[k];
		float s = q.z + 0.42, late = 6.0 * s + 2.2 * give;
		float wide = (0.017 - 0.075 * s + 0.158 * s * s) * drive, slope = (-0.075 + 0.316 * s) * drive;
		float side = wide * sin(phase - late) + 0.5 * turn * q.z * q.z;
		float lean = slope * sin(phase - late) - 6.0 * wide * cos(phase - late) + turn * q.z;
		float up = 0.5 * climb * q.z * q.z, share = 1.0 / sqrt(1.0 + lean * lean);
		to[k] = vec3(side + q.x * share, q.y + up, q.z - q.x * lean * share);
	}
	v.Position += TurnToWorld(v.Rotation, (to[0] - p) * size);
	v.Normal = TurnToWorld(v.Rotation, normalize(cross(to[1] - to[0], to[2] - to[0])));
	v.Attribute[3] = vec4(TurnToWorld(v.Rotation, normalize(to[3] - to[0])), 0.0);
}
float Line(float at, float wide) { return 1.0 - smoothstep(wide * 0.4, wide, abs(at)); }
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 a = i.Attributes[0], b = i.Attributes[1];
	vec3 p = i.Attributes[2].xyz, back = normalize(i.Attributes[3].xyz);
	vec3 n = normalize(i.Normal);
	float s = a.x, tone = a.y, what = a.z, out_ = a.w;
	bool hammer = kind > 1.5;
	if (what > 1.5 && what < 2.5) {
		// An upright pupil in a ring of dull silver, and a dark rim where the lids are.
		float far = b.w;
		vec2 at = vec2(cos(b.y), sin(b.y)) * far;
		float pupil = length(at / vec2(0.24, 0.40));
		vec3 ring = mix(vec3(0.20, 0.19, 0.13), vec3(0.075, 0.070, 0.048), smoothstep(0.32, 0.66, far));
		ring *= 0.7 + 0.6 * LookNoise(vec3(b.y * 14.0, far * 5.0, 3.0));
		o.Albedo = mix(vec3(0.002), ring, smoothstep(0.9, 1.08, pupil)) * (1.0 - 0.93 * smoothstep(0.60, 0.74, far));
		o.Roughness = 0.12;
		o.Specular = 0.8;
		o.Occlusion = 1.0 - 0.6 * smoothstep(0.6, 0.9, far);
		return;
	}
	vec3 q = p + seed * 3.7;
	float broad = LookNoise(q * 9.0), blots = LookFbm(q * vec3(34.0, 34.0, 26.0)), grain = LookNoise(q * 460.0), fine = LookNoise(q * 1100.0);
	// Dark above and white below, with an edge that wavers along the side.
	vec3 dark = hammer ? vec3(0.115, 0.103, 0.076) : mix(vec3(0.070, 0.078, 0.080), vec3(0.115, 0.095, 0.066), step(0.5, kind));
	vec3 pale = vec3(0.74, 0.75, 0.72);
	float edge = tone + (broad - 0.5) * 0.26 + (LookNoise(q * 46.0) - 0.5) * 0.12 + (blots - 0.5) * 0.05;
	float upper = smoothstep(-0.46, 0.04, edge);
	vec3 colour = mix(pale, dark * 1.5, upper);
	colour = mix(colour, dark, smoothstep(0.0, 0.75, edge));
	// A pale wedge runs forward along the flank from the hips, as requiem sharks have.
	float wedge = smoothstep(0.34, 0.62, s) * (1.0 - smoothstep(0.66, 0.74, s)) * Line(tone + 0.02 - 0.32 * (s - 0.45), 0.13);
	if (what < 0.5) colour = mix(colour, pale * 0.8, wedge * 0.55);
	colour *= 0.74 + 0.42 * blots + 0.12 * grain;
	float slope = 0.0, shade = b.z;
	if (what < 0.5) {
		// Five gill slits: skin that rises to an edge, and a dark slot behind it.
		float high = p.y + 0.004;
		for (int k = 0; k < 5; k++) {
			float at = -0.2275 + 0.0118 * float(k) + 3.2 * high * high - 0.05 * high;
			float tall = 0.030 - 0.0022 * float(k);
			float own = smoothstep(tall, tall * 0.7, abs(high)) * smoothstep(0.02, 0.035, abs(p.x));
			float d = p.z - at;
			slope += own * 0.55 * smoothstep(-0.0095, -0.001, d) * (1.0 - smoothstep(-0.001, 0.0006, d));
			float slot = own * (1.0 - smoothstep(0.0004, 0.0016, abs(d - 0.0004)));
			colour = mix(colour, vec3(0.03, 0.02, 0.018), slot * 0.78);
			shade *= 1.0 - 0.35 * own * (1.0 - smoothstep(0.0, 0.005, abs(d)));
		}
		// The line along the side it feels the water with.
		float line = Line(p.y - 0.022 + 0.02 * s, 0.0016) * smoothstep(0.22, 0.26, s) * (1.0 - smoothstep(0.68, 0.74, s));
		colour *= 1.0 - 0.2 * line;
		if (!hammer && s < 0.16) {
			// The mouth: a dark crease from corner to corner, with a lip that rolls into it.
			float x2 = p.x * p.x, d = s - (0.0585 + 16.0 * x2 + 3600.0 * x2 * x2);
			float own = smoothstep(0.0475, 0.0445, abs(p.x)) * step(p.y, 0.0);
			float gap = own * (1.0 - smoothstep(0.0009, 0.0021, abs(d)));
			colour = mix(colour, vec3(0.022, 0.012, 0.011), gap * 0.95);
			colour = mix(colour, pale * 0.9, own * smoothstep(0.0016, 0.003, d) * smoothstep(0.011, 0.005, d) * 0.5);
			shade *= 1.0 - 0.45 * own * (1.0 - smoothstep(0.0, 0.007, abs(d)));
			slope += own * 0.5 * smoothstep(-0.006, -0.001, d) * (1.0 - smoothstep(-0.001, 0.0, d));
			// Folds of the lids round the eye.
			float lid = length((p.zy - vec2(-0.3465, 0.0085)) / vec2(1.12, 1.0));
			colour *= 1.0 - 0.75 * smoothstep(0.0128, 0.0085, lid) * step(0.02, abs(p.x));
		}
		// Pores under the snout, and the nostrils.
		if (!hammer) {
			vec2 grid = p.xz * 330.0;
			vec2 cell = floor(grid);
			float hole = 1.0 - smoothstep(0.12, 0.3, length(fract(grid) - 0.3 - 0.4 * vec2(LookHash3(vec3(cell, 1.0)).xy)));
			colour *= 1.0 - 0.45 * hole * smoothstep(0.075, 0.05, s) * smoothstep(0.35, -0.2, tone) * step(0.45, LookHash3(vec3(cell, 4.0)).x);
			vec2 nose = vec2(abs(p.x) - 0.0235, p.z + 0.3865);
			nose = vec2(nose.x * 0.8 + nose.y * 0.6, nose.y * 0.8 - nose.x * 0.6);
			float nostril = (1.0 - smoothstep(0.7, 1.1, length(nose / vec2(0.0062, 0.0021)))) * step(p.y, 0.0);
			colour = mix(colour, vec3(0.015), nostril);
		}
		// Old bites and scrapes.
		for (int k = 0; k < 4; k++) {
			vec3 h = LookHash3(vec3(seed, float(k), 3.0)), h2 = LookHash3(vec3(seed, float(k), 8.0));
			vec2 at = vec2(p.z - mix(-0.22, 0.2, h.x), p.y - mix(-0.02, 0.05, h.y));
			float lean = (h.z - 0.5) * 2.2;
			at = vec2(at.x * cos(lean) + at.y * sin(lean), at.y * cos(lean) - at.x * sin(lean));
			at.y += at.x * at.x * 6.0 * (h2.x - 0.5);
			float mark = Line(at.y, 0.0011 + 0.0009 * h2.y) * (1.0 - smoothstep(0.012, 0.018 + 0.016 * h2.z, abs(at.x))) * step(0.0, (h2.y - 0.5) * p.x);
			colour = mix(colour, pale * 0.62, mark * (0.15 + 0.35 * blots));
		}
	} else {
		// 1 first dorsal, 2 second dorsal, 3 pectoral, 4 pelvic, 5 anal, 6 tail above, 7 tail below.
		float which = b.x, depth = b.y, black = 0.0;
		float ragged = 0.05 * (blots - 0.5);
		if (hammer) {
			black = which == 3.0 && tone < 0.0 ? smoothstep(0.86, 0.95, out_ + ragged) : 0.0;
		} else if (kind > 0.5) {
			// Ink on every tip, and white under it on the back fin.
			float from = which == 1.0 ? 0.62 : which == 3.0 ? 0.84 : which > 5.5 ? 0.6 : 0.66;
			black = smoothstep(from - 0.03, from + 0.05, out_ + ragged * 1.6);
			if (which == 6.0) black = max(black * 0.6, smoothstep(0.80, 0.93, depth + ragged) * smoothstep(0.1, 0.3, out_));
			float white = which == 1.0 ? smoothstep(0.36, 0.56, out_) : which == 7.0 ? smoothstep(0.25, 0.5, out_) * 0.7 : 0.0;
			colour = mix(colour, pale * 0.85, white * (1.0 - black));
		} else {
			// A broad black edge on the tail, dusky tips below, and a thin white edge on the back fin.
			if (which > 5.5) black = smoothstep(0.66, 0.84, depth + ragged * 1.5 + 0.12 * out_);
			else if (which > 1.5) black = smoothstep(0.70, 0.95, out_ + ragged * 2.0 + 0.12 * depth) * (which == 3.0 && tone > 0.0 ? 0.55 : 0.92);
			else colour = mix(colour, pale * 0.8, smoothstep(0.90, 0.96, depth + ragged * 0.5) * smoothstep(0.25, 0.5, out_));
		}
		colour = mix(colour, vec3(0.016, 0.016, 0.018), black);
		// Rays of horn under the skin, and an edge the sea has frayed.
		slope += 0.05 * sin(out_ * 70.0 + depth * 9.0) * smoothstep(0.35, 0.9, depth);
	}
	o.Albedo = colour;
	// Teeth of the skin: too small to see, they break the shine into silk along the body.
	// Finer than a pixel they are gone.
	float seen = 1.0 - smoothstep(0.25, 0.8, max(length(dFdx(p)), length(dFdy(p))) * 700.0);
	vec3 rough = seen * vec3(grain, fine, LookNoise(q * 700.0 + 9.0)) - 0.5 * seen;
	o.Normal = normalize(n - back * slope + (rough - n * dot(rough, n)) * 0.09);
	o.Roughness = mix(0.50, 0.66, blots);
	o.Specular = 0.36;
	o.Occlusion = shade;
	// The sand and the lit water throw light back up at what turns away from the sun.
	o.Emissive = colour * lighting.OutdoorAmbient.rgb * vec3(0.20, 0.27, 0.27) * (0.55 - 0.5 * n.y) * shade;
	// Light comes through the thin back of a fin.
	if (what > 0.5 && what < 1.5) o.Emissive += colour * lighting.Direct.rgb * 0.06 * smoothstep(0.3, 0.9, b.y);
}
]]

-- Sections of a reef shark: place, z, height of the middle, half width, up, down, squareness above and below.
local REEF = {
	{ 0.000, 0.0000, 0.0020, 0.0000, 0.0000, 0.0000, 2.0, 2.0 },
	{ 0.030, 0.0025, 0.0018, 0.0125, 0.0070, 0.0065, 2.0, 2.1 },
	{ 0.070, 0.0110, 0.0012, 0.0255, 0.0150, 0.0120, 2.0, 2.2 },
	{ 0.120, 0.0280, 0.0002, 0.0385, 0.0245, 0.0175, 2.0, 2.4 },
	{ 0.170, 0.0480, 0.0000, 0.0465, 0.0330, 0.0235, 2.0, 2.4 },
	{ 0.220, 0.0720, 0.0000, 0.0515, 0.0415, 0.0310, 2.0, 2.3 },
	{ 0.280, 0.1050, 0.0000, 0.0545, 0.0500, 0.0400, 2.0, 2.2 },
	{ 0.350, 0.1500, 0.0000, 0.0580, 0.0590, 0.0490, 2.0, 2.1 },
	{ 0.430, 0.2100, 0.0000, 0.0610, 0.0675, 0.0570, 1.95, 2.1 },
	{ 0.510, 0.2800, 0.0000, 0.0620, 0.0745, 0.0640, 1.9, 2.1 },
	{ 0.590, 0.3600, 0.0000, 0.0595, 0.0730, 0.0665, 1.9, 2.1 },
	{ 0.670, 0.4500, 0.0010, 0.0525, 0.0640, 0.0620, 1.9, 2.0 },
	{ 0.750, 0.5400, 0.0025, 0.0415, 0.0515, 0.0520, 1.95, 2.0 },
	{ 0.830, 0.6200, 0.0040, 0.0300, 0.0395, 0.0405, 2.0, 2.0 },
	{ 0.890, 0.6850, 0.0055, 0.0205, 0.0290, 0.0305, 2.0, 2.0 },
	{ 0.940, 0.7350, 0.0080, 0.0150, 0.0225, 0.0235, 2.0, 2.0 },
	{ 0.970, 0.7650, 0.0110, 0.0098, 0.0180, 0.0190, 1.9, 1.9 },
	{ 0.985, 0.7850, 0.0140, 0.0050, 0.0130, 0.0140, 1.8, 1.8 },
	{ 1.000, 0.8000, 0.0160, 0.0006, 0.0060, 0.0060, 1.7, 1.7 },
}

local EYE = Vector3.new(0.0478, 0.0085, 0.0735)
local EYE_WIDE = 0.0098

-- How far the skin of a reef shark is moved in or out: a brow over the eye, a hollow for it, the crease of the
-- mouth from corner to corner, and a chin that is narrower than the snout.
local function Face(z: number, x: number, y: number, _angle: number): number
	if z > 0.16 then
		return 0
	end
	local move = 0
	local far = math.sqrt(((z - EYE.Z) / 1.1) ^ 2 + (y - EYE.Y) ^ 2)
	if math.abs(x) > 0.02 then
		move += 0.0011 * math.exp(-((far - 0.0130) / 0.0040) ^ 2) - 0.0022 * math.exp(-(far / 0.009) ^ 2)
	end
	if y < 0.002 then
		local lip = Shark.Lip(x)
		local d = z - lip
		local own = math.clamp((0.048 - math.abs(x)) / 0.010, 0, 1)
		move -= own * (0.0026 * math.exp(-(d / 0.0042) ^ 2) + 0.0030 * math.exp(-((d - 0.010) / 0.012) ^ 2))
		move += own * 0.0012 * math.exp(-((d + 0.008) / 0.004) ^ 2)
	end
	return move
end

-- How far back the crease of the mouth is at `x` from the middle.
function Shark.Lip(x: number): number
	return 0.0585 + 16 * x * x + 3600 * x * x * x * x
end

type Data = (b: Mesh.Builder, out: number, depth: number, side: number, place: Vector3, normal: Vector3) -> ()

-- The free rows of a fin's points. `tone` gives how dark it is by its side; `give` how much its tip lags.
local function FinData(which: number, tone: (side: number, normal: Vector3) -> number, give: (out: number, place: Vector3) -> number): Data
	return function(b, out, depth, side, place, normal)
		Mesh.Row(b, 0, place.Z + NOSE, tone(side, normal), 1, out)
		Mesh.Row(b, 1, which, depth, math.clamp(0.72 + out * 3, 0, 1), 0)
		Mesh.Row(b, 2, place.X, place.Y, place.Z, give(out, place))
	end
end

local function Dark(): number
	return 0.7
end
local function Both(_side: number, normal: Vector3): number
	return math.clamp(normal.Y * 2.2, -1, 1)
end

-- Everything behind the head: body, fins and tail. `fins` changes the shapes between the kinds.
type Fins = {
	Dorsal: { Front: { { number } }, Back: { { number } }, At: number },
	Second: { Front: { { number } }, Back: { { number } }, At: number },
	Pectoral: { Front: { { number } }, Back: { { number } }, At: number },
	Tail: { Front: { { number } }, Back: { { number } } },
}

local function Move(z: number): Vector3
	return Vector3.new(0, 0, z - NOSE)
end

local function Skin(b: Mesh.Builder, body: Loft.Body, rows: number, row: number)
	Loft.Lay(b, {
		Rows = rows,
		Row = row,
		Closed = true,
		At = function(u: number, v: number): Vector3
			-- Twice as many sections on the head as behind it.
			local q = if u < 0.52 then u / 0.52 * 0.38 else 0.38 + (u - 0.52) / 0.48 * 0.62
			return body.At(q, v * 2 * math.pi) + Move(0)
		end,
		Data = function(builder: Mesh.Builder, _u: number, v: number, place: Vector3, normal: Vector3)
			local z = place.Z + NOSE
			local q = body.Find(z)
			local high = (place.Y - body.Keys(q, 3)) / math.max(body.Keys(q, 5), 0.004)
			-- The belly is lit by the sand alone, and the side by half the sea.
			local open = 0.86 + 0.14 * math.sin(v * 2 * math.pi)
			Mesh.Row(builder, 0, z, math.clamp(high * 0.75 + normal.Y * 0.25, -1, 1), 0, 0)
			Mesh.Row(builder, 1, 0, 0, open, 0)
			Mesh.Row(builder, 2, place.X, place.Y, place.Z, 0)
		end,
	})
end

-- Fins grow from the body where it is before it is moved to its middle.
local function Moved(body: Loft.Body): Loft.Body
	return {
		Keys = body.Keys,
		Find = body.Find,
		Out = body.Out,
		At = function(q: number, angle: number): Vector3
			return body.At(q, angle) + Move(0)
		end,
		Near = function(place: Vector3): (number, number)
			return body.Near(place - Move(0))
		end,
	}
end

-- `fine` is the share of points a fin gets, for a shark that is only seen from far off.
local function AddFins(b: Mesh.Builder, raw: Loft.Body, fins: Fins, fine: number)
	local function few(count: number): number
		return math.round(count * fine / 2) * 2 + 1
	end
	local body = Moved(raw)
	local up, down, back = Vector3.yAxis, -Vector3.yAxis, Vector3.zAxis
	local function none(): number
		return 0
	end
	-- Along the middle of the back or the belly.
	local function middle(which: number, set: { Front: { { number } }, Back: { { number } }, At: number }, way: Vector3, rows: number)
		local q = raw.Find(set.At)
		local root = raw.At(q, if way.Y > 0 then math.pi / 2 else -math.pi / 2)
		local base = set.Back[1][1]
		local after = raw.At(raw.Find(set.At + base), if way.Y > 0 then math.pi / 2 else -math.pi / 2)
		-- The root lies along the skin, which falls away behind.
		local chord = (after - root).Unit
		Loft.Fin(b, {
			Rows = few(rows), Row = few(32), Front = set.Front, Back = set.Back, Chord = chord, Span = way,
			Root = root + Move(0), Thick = 0.062, Thin = 0.03, From = body, Fillet = 0.2, Flare = 0.0045,
			Data = FinData(which, if way.Y > 0 then Dark else function() return -0.35 end, none),
		})
	end
	middle(1, fins.Dorsal, up, 26)
	middle(2, fins.Second, up, 18)
	middle(5, {
		At = 0.612,
		Front = { { 0, -0.004 }, { 0.016, 0.014 }, { 0.036, 0.027 }, { 0.049, 0.032 } },
		Back = { { 0.040, -0.004 }, { 0.058, 0.004 }, { 0.046, 0.019 }, { 0.050, 0.032 } },
	}, down, 16)
	for _, side in { 1, -1 } do
		-- The breast fins stand out like wings, their tips a little down.
		local pectoral = fins.Pectoral
		local q = raw.Find(pectoral.At)
		local angle = if side > 0 then -0.62 else math.pi + 0.62
		local root = raw.At(q, angle)
		Loft.Fin(b, {
			Rows = few(32), Row = few(36), Front = pectoral.Front, Back = pectoral.Back,
			Chord = Vector3.new(-side * 0.10, -0.10, 1), Span = Vector3.new(side * 0.955, -0.30, 0),
			Arch = Vector3.new(0, -0.75, 0), Root = root + Move(0), Thick = 0.066, Thin = 0.03,
			From = body, Fillet = 0.17, Flare = 0.006,
			Data = FinData(3, Both, function(out: number): number return out * out * 0.12 end),
		})
		local hip = raw.At(raw.Find(0.487), if side > 0 then -1.12 else math.pi + 1.12)
		Loft.Fin(b, {
			Rows = few(16), Row = few(26),
			Front = { { 0, -0.004 }, { 0.018, 0.018 }, { 0.036, 0.034 }, { 0.048, 0.040 } },
			Back = { { 0.047, -0.004 }, { 0.066, 0.004 }, { 0.056, 0.024 }, { 0.050, 0.040 } },
			Chord = Vector3.new(0, 0.06, 1), Span = Vector3.new(side * 0.80, -0.60, 0),
			Root = hip + Move(0), Thick = 0.05, Thin = 0.03, From = body, Fillet = 0.22, Flare = 0.0035,
			Data = FinData(4, Both, none),
		})
	end
	-- The tail: the spine runs up into the long upper lobe.
	Loft.Lay(b, {
		Rows = few(60),
		Row = few(40),
		Closed = true,
		At = function(u: number, v: number): Vector3
			local front, rear = fins.Tail.Front, fins.Tail.Back
			local place = Shark.Tail(front, rear, u, v)
			return place + Move(0)
		end,
		Data = function(builder: Mesh.Builder, u: number, v: number, place: Vector3, _normal: Vector3)
			local depth = 0.5 - 0.5 * math.cos(v * 2 * math.pi)
			local out = (u - 0.42) / (if u > 0.42 then 0.58 else 0.42)
			local z = place.Z + NOSE
			Mesh.Row(builder, 0, z, if out > 0 then 0.65 else 0.65 + 1.3 * out * Smooth(depth), 1, math.abs(out))
			Mesh.Row(builder, 1, if out > 0 then 6 else 7, depth, 0.95, 0)
			Mesh.Row(builder, 2, place.X, place.Y, place.Z, math.abs(out) ^ 1.5 * (0.12 + 0.18 * depth))
		end,
	})
end

local tails: { [any]: Loft.Keys } = {}
-- A place on the tail: `u` from the tip of the lower lobe to that of the upper one, `v` round the section.
function Shark.Tail(front: { { number } }, rear: { { number } }, u: number, v: number): Vector3
	local function keys(list: { { number } }): Loft.Keys
		local found = tails[list]
		if found == nil then
			found = Loft.Keys(list)
			tails[list] = found
		end
		return found
	end
	local f, r = keys(front), keys(rear)
	local s = u - 0.035 * math.sin(u * 2 * math.pi)
	local turn = v * 2 * math.pi
	local depth = 0.5 - 0.5 * math.cos(turn)
	local side = if turn <= math.pi then -1 else 1
	local from = Vector3.new(0, f(s, 3), f(s, 2))
	local to = Vector3.new(0, r(s, 3), r(s, 2))
	local deep = (to - from).Magnitude
	-- The spine is a thick rope along the front edge of the upper lobe. At the root it is as thick as the body.
	local spine = math.exp(-((s - 0.42) / 0.10) ^ 2)
	local upper = math.clamp((s - 0.40) / 0.1, 0, 1)
	local thick = Loft.Foil(depth) * deep * (0.03 + 0.012 * upper)
	thick += spine * 0.0085 * math.max(1 - depth / 0.75, 0) ^ 1.2 * math.sin(math.min(depth * 6, math.pi / 2))
	thick += upper * 0.005 * math.exp(-((depth - 0.24) / 0.16) ^ 2) * (1 - s) / 0.58
	return from + (to - from) * depth + Vector3.new(side * thick, 0, 0)
end

local REEF_FINS: Fins = {
	Dorsal = {
		At = 0.292,
		Front = { { 0, -0.006 }, { 0.026, 0.034 }, { 0.053, 0.068 }, { 0.080, 0.093 }, { 0.104, 0.104 } },
		Back = { { 0.096, -0.006 }, { 0.131, 0.006 }, { 0.099, 0.034 }, { 0.095, 0.070 }, { 0.106, 0.104 } },
	},
	Second = {
		At = 0.612,
		Front = { { 0, -0.004 }, { 0.012, 0.014 }, { 0.027, 0.026 }, { 0.038, 0.030 } },
		Back = { { 0.036, -0.004 }, { 0.060, 0.004 }, { 0.040, 0.016 }, { 0.040, 0.030 } },
	},
	Pectoral = {
		At = 0.222,
		Front = { { 0, -0.010 }, { 0.020, 0.052 }, { 0.050, 0.108 }, { 0.090, 0.156 }, { 0.128, 0.178 } },
		Back = { { 0.062, -0.010 }, { 0.088, 0.024 }, { 0.084, 0.070 }, { 0.104, 0.130 }, { 0.134, 0.178 } },
	},
	Tail = {
		-- Along the lobes: z and height of the front edge, then of the back edge, with the notch near the upper tip.
		Front = {
			{ 0.00, 0.852, -0.108 }, { 0.08, 0.823, -0.092 }, { 0.20, 0.785, -0.056 }, { 0.32, 0.755, -0.022 },
			{ 0.42, 0.738, 0.006 }, { 0.52, 0.757, 0.037 }, { 0.66, 0.830, 0.082 }, { 0.82, 0.912, 0.130 },
			{ 0.93, 0.968, 0.163 }, { 1.00, 0.996, 0.176 },
		},
		Back = {
			{ 0.00, 0.852, -0.108 }, { 0.08, 0.849, -0.086 }, { 0.20, 0.834, -0.050 }, { 0.32, 0.829, -0.012 },
			{ 0.42, 0.836, 0.018 }, { 0.52, 0.858, 0.043 }, { 0.66, 0.902, 0.079 }, { 0.82, 0.951, 0.119 },
			{ 0.90, 0.969, 0.136 }, { 1.00, 0.996, 0.176 },
		},
	},
}

local function Eyes(b: Mesh.Builder, at: Vector3, out: Vector3, wide: number)
	for _, side in { 1, -1 } do
		local middle = Vector3.new(at.X * side, at.Y, at.Z)
		local way = Vector3.new(out.X * side, out.Y, out.Z).Unit
		Loft.Ball(b, middle + Move(0), way, wide, 0.62, function(builder, far, turn, place, _normal)
			Mesh.Row(builder, 0, place.Z + NOSE, 0, 2, 0)
			Mesh.Row(builder, 1, 0, turn, 1, far)
			Mesh.Row(builder, 2, place.X, place.Y, place.Z, 0)
		end)
	end
end

-- A scalloped hammerhead behind its head: slimmer in front, with a tall back fin.
local HAMMER = {
	{ 0.000, 0.0300, 0.0000, 0.0000, 0.0000, 0.0000, 2.0, 2.0 },
	{ 0.060, 0.0420, 0.0000, 0.0300, 0.0140, 0.0140, 2.0, 2.0 },
	{ 0.130, 0.0700, 0.0000, 0.0440, 0.0230, 0.0210, 2.0, 2.1 },
	{ 0.200, 0.1050, 0.0000, 0.0450, 0.0350, 0.0290, 2.0, 2.1 },
	{ 0.280, 0.1500, 0.0000, 0.0480, 0.0500, 0.0400, 2.0, 2.1 },
	{ 0.370, 0.2100, 0.0000, 0.0530, 0.0640, 0.0510, 1.9, 2.1 },
	{ 0.470, 0.2900, 0.0000, 0.0560, 0.0740, 0.0590, 1.85, 2.1 },
	{ 0.560, 0.3700, 0.0000, 0.0530, 0.0710, 0.0600, 1.85, 2.0 },
	{ 0.650, 0.4500, 0.0010, 0.0460, 0.0600, 0.0560, 1.9, 2.0 },
	{ 0.740, 0.5400, 0.0025, 0.0360, 0.0480, 0.0470, 1.95, 2.0 },
	{ 0.820, 0.6200, 0.0040, 0.0265, 0.0370, 0.0370, 2.0, 2.0 },
	{ 0.880, 0.6850, 0.0055, 0.0190, 0.0280, 0.0290, 2.0, 2.0 },
	{ 0.940, 0.7350, 0.0080, 0.0145, 0.0220, 0.0230, 2.0, 2.0 },
	{ 0.970, 0.7650, 0.0110, 0.0098, 0.0180, 0.0190, 1.9, 1.9 },
	{ 0.985, 0.7850, 0.0140, 0.0050, 0.0130, 0.0140, 1.8, 1.8 },
	{ 1.000, 0.8000, 0.0160, 0.0006, 0.0060, 0.0060, 1.7, 1.7 },
}

-- Its head from above, by the distance from the middle: front edge with its notches, back edge, half thickness.
local FOIL = Loft.Keys({
	{ 0.000, 0.0140, 0.1080, 0.0190 },
	{ 0.022, 0.0070, 0.1060, 0.0188 },
	{ 0.046, 0.0060, 0.0980, 0.0172 },
	{ 0.062, 0.0125, 0.0920, 0.0155 },
	{ 0.084, 0.0135, 0.0860, 0.0132 },
	{ 0.108, 0.0260, 0.0830, 0.0115 },
	{ 0.126, 0.0400, 0.0810, 0.0105 },
	{ 0.138, 0.0570, 0.0740, 0.0060 },
	{ 0.140, 0.0650, 0.0670, 0.0010 },
})

local HAMMER_FINS: Fins = {
	Dorsal = {
		At = 0.272,
		Front = { { 0, -0.006 }, { 0.024, 0.046 }, { 0.052, 0.094 }, { 0.082, 0.126 }, { 0.106, 0.138 } },
		Back = { { 0.092, -0.006 }, { 0.118, 0.006 }, { 0.088, 0.044 }, { 0.090, 0.094 }, { 0.106, 0.138 } },
	},
	Second = {
		At = 0.628,
		Front = { { 0, -0.004 }, { 0.010, 0.012 }, { 0.022, 0.021 }, { 0.034, 0.024 } },
		Back = { { 0.030, -0.004 }, { 0.072, 0.004 }, { 0.046, 0.013 }, { 0.036, 0.024 } },
	},
	Pectoral = {
		At = 0.215,
		Front = { { 0, -0.010 }, { 0.016, 0.042 }, { 0.040, 0.086 }, { 0.070, 0.122 }, { 0.096, 0.138 } },
		Back = { { 0.058, -0.010 }, { 0.080, 0.020 }, { 0.078, 0.060 }, { 0.088, 0.104 }, { 0.098, 0.138 } },
	},
	Tail = REEF_FINS.Tail,
}

local shader: string?
local shapes: { [string]: Mesh.Shape } = {}

local function Reef(far: boolean): Mesh.Shape
	local b = Mesh.New(26000)
	local body = Loft.Body(REEF, Face)
	Skin(b, body, if far then 90 else 190, if far then 37 else 73)
	AddFins(b, body, REEF_FINS, if far then 0.5 else 1)
	Eyes(b, EYE - Vector3.new(0.0042, 0, 0), Vector3.new(1, 0.10, -0.22), EYE_WIDE)
	return Mesh.Finish(b, if far then "ReefSharkFarMesh" else "ReefSharkMesh", false, 0.12)
end

local function Hammer(): Mesh.Shape
	local b = Mesh.New(24000)
	local body = Loft.Body(HAMMER)
	Skin(b, body, 130, 61)
	-- The head is a wing across the front, thickest in the middle where the body grows out of it.
	Loft.Lay(b, {
		Rows = 97,
		Row = 41,
		Closed = true,
		At = function(u: number, v: number): Vector3
			local x = math.sin((u - 0.5) * math.pi) * 0.140
			local far, turn = math.abs(x), v * 2 * math.pi
			local depth = 0.5 - 0.5 * math.cos(turn)
			local front, back = FOIL(far, 2), FOIL(far, 3)
			local thick = FOIL(far, 4) * Loft.Foil(depth) * (if turn <= math.pi then 1 else 0.85)
			return Vector3.new(x, if turn <= math.pi then thick else -thick, front + (back - front) * depth) + Move(0)
		end,
		Data = function(_, _u: number, v: number, place: Vector3, normal: Vector3)
			Mesh.Row(b, 0, place.Z + NOSE, math.clamp(math.sin(v * 2 * math.pi) * 1.5, -1, 1), 0, 0)
			Mesh.Row(b, 1, 0, 0, 0.93 + 0.07 * normal.Y, 0)
			Mesh.Row(b, 2, place.X, place.Y, place.Z, 0)
		end,
	})
	AddFins(b, body, HAMMER_FINS, 0.8)
	Eyes(b, Vector3.new(0.1345, 0.0005, 0.0600), Vector3.new(1, 0.05, -0.35), 0.0085)
	return Mesh.Finish(b, "ReefHammerMesh", false, 0.12)
end

-- `kind` is "Reef", "Far" for a reef shark that never comes near, "Blacktip" or "Hammer". `size` is its length in metres.
function Shark.New(name: string, kind: string, size: number, seed: number, parent: Instance): MeshPart
	local look = shader or Look.Shader("ReefSharkLook", SHADER)
	shader = look
	local body = if kind == "Blacktip" then "Reef" else kind
	local shape = shapes[body] or (if kind == "Hammer" then Hammer() else Reef(kind == "Far"))
	shapes[body] = shape
	local material = Look.Material(`Reef{name}Skin`, look, {
		Values = { size = size, seed = seed, kind = if kind == "Hammer" then 2 elseif kind == "Blacktip" then 1 else 0 },
	})
	local part = Mesh.Part(name, shape, material, CFrame.identity, parent, Vector3.one * size)
	part:SetAttribute("OnCut", true)
	part:SetAttribute("Middle", (shape.High + shape.Low) / 2 * size)
	return part
end

-- Moves the body of a shark that has swum so many metres. `turn` and `climb` are how its way bends, a metre.
function Shark.Swim(part: MeshPart, way: { Size: number, Speed: number }, clock: number, metres: number, turn: number, climb: number)
	-- One beat takes it seven tenths of its length on. It rests on some and works on others.
	local size = way.Size
	local phase = metres / (0.7 * size) * 2 * math.pi
	part:SetMaterialParameter("phase", phase)
	part:SetMaterialParameter("drive", 0.8 + 0.22 * math.sin(clock * 0.9 + size * 5))
	part:SetMaterialParameter("turn", math.clamp(turn * size, -0.7, 0.7))
	part:SetMaterialParameter("climb", math.clamp(climb * size, -0.4, 0.4))
end

return Shark
