--!native
--!strict
--!optimize 2
-- A green turtle: a shell with its thirteen plates and the ring round them, a scaled head that looks about, and
-- flippers that fly through the water and then hold still for a glide.

local Loft = require(script.Parent.Loft)
local Look = require(script.Parent.Parent.ReefKit.Look)
local Mesh = require(script.Parent.Parent.ReefKit.Mesh)

local Turtle = {}

-- The shell is one long. Free rows: what it is (0 shell, 1 front flipper, 2 back flipper, 3 head and neck, 4 eye),
-- how far to the shell's rim or out on a flipper, how far round the rim or back on a flipper, and shade; then the
-- way out of the skin at rest, and an eye's angle; then the place at rest.
local SHADER = [[
#include "engine/look"
#pragma parameter float size = 1
#pragma parameter vec4 stroke = 0.1, 0.5, 0.0, 0.1 // up, back, twist, and how far up the tip is
#pragma parameter vec4 head = 0.0, 0.0, 0.0, 0.0   // to the right, up, back flippers' beat, their spread
#pragma texture relief
]] .. Look.Relief .. [[
void Vertex(inout VertexInput v) {
	vec3 p = v.Attribute[2].xyz, n = v.Attribute[1].xyz;
	float what = v.Attribute[0].x, out_ = v.Attribute[0].y;
	vec3 a = normalize(cross(n, abs(n.y) < 0.9 ? vec3(0, 1, 0) : vec3(1, 0, 0))), b = cross(n, a);
	vec3 from[3] = vec3[3](p, p + a * 0.002, p + b * 0.002), to[3];
	float side = p.x < 0.0 ? -1.0 : 1.0;
	for (int k = 0; k < 3; k++) {
		vec3 q = from[k];
		if (what > 0.5 && what < 1.5) {
			vec3 root = vec3(0.27, -0.035, -0.33), d = vec3(q.x * side, q.yz) - root;
			float s = clamp(out_, 0.0, 1.0), loose = smoothstep(0.0, 0.12, s);
			float c = stroke.z * mix(0.45, 1.0, s) * loose;
			d.yz = vec2(d.y * cos(c) - d.z * sin(c), d.z * cos(c) + d.y * sin(c));
			c = stroke.y * mix(0.7, 1.15, s) * loose;
			d.xz = vec2(d.x * cos(c) - d.z * sin(c), d.z * cos(c) + d.x * sin(c));
			c = mix(stroke.x, stroke.w, s * s) * loose;
			d.xy = vec2(d.x * cos(c) - d.y * sin(c), d.y * cos(c) + d.x * sin(c));
			q = root + d;
			q.x *= side;
		} else if (what > 1.5 && what < 2.5) {
			vec3 root = vec3(0.17, -0.05, 0.36), d = vec3(q.x * side, q.yz) - root;
			float c = head.z * out_;
			d.yz = vec2(d.y * cos(c) - d.z * sin(c), d.z * cos(c) + d.y * sin(c));
			c = head.w * side;
			d.xz = vec2(d.x * cos(c) - d.z * sin(c), d.z * cos(c) + d.x * sin(c));
			q = root + d;
			q.x *= side;
		} else if (what > 2.5) {
			vec3 root = vec3(0.0, 0.0, -0.5), d = q - root;
			float s = smoothstep(-0.44, -0.62, q.z), c = head.x * s;
			d.xz = vec2(d.x * cos(c) - d.z * sin(c), d.z * cos(c) + d.x * sin(c));
			c = head.y * s;
			d.yz = vec2(d.y * cos(c) - d.z * sin(c), d.z * cos(c) + d.y * sin(c));
			q = root + d;
		}
		to[k] = q;
	}
	v.Position += TurnToWorld(v.Rotation, (to[0] - p) * size);
	v.Normal = TurnToWorld(v.Rotation, normalize(cross(to[1] - to[0], to[2] - to[0])));
	v.Attribute[3] = v.Rotation;
}
vec3 Turned(vec4 turn, vec3 d) { vec3 t = 2.0 * cross(turn.xyz, d); return d + turn.w * t + cross(turn.xyz, t); }
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 a = i.Attributes[0];
	vec3 p = i.Attributes[2].xyz, rest = normalize(i.Attributes[1].xyz), n = normalize(i.Normal);
	float what = a.x;
	vec4 turn = normalize(i.Attributes[3]);
	if (what > 3.5) {
		// Nearly black, with a brown ring that shows only near by, and heavy lids.
		float far = a.y;
		vec3 ring = vec3(0.10, 0.062, 0.028) * (0.7 + 0.6 * LookNoise(vec3(a.z * 3.0, far * 6.0, 1.0)));
		o.Albedo = mix(vec3(0.002), ring, smoothstep(0.30, 0.42, far) * (1.0 - smoothstep(0.66, 0.8, far)));
		o.Roughness = 0.08;
		o.Specular = 0.8;
		return;
	}
	vec3 bump = vec3(0.0), colour;
	float shade = a.w, broad = LookNoise(p * 7.0), grain = LookFbm(p * 60.0);
	if (what < 0.5) {
		float under = smoothstep(0.0, -0.25, rest.y);
		// Five plates along the middle and four pairs beside them: each place belongs to the nearest of these.
		vec2 at = p.xz + (vec2(LookNoise(p * 24.0), LookNoise(p * 24.0 + 7.0)) - 0.5) * 0.012;
		vec2 hearts[13] = vec2[13](vec2(0.0, -0.415), vec2(0.0, -0.245), vec2(0.0, -0.045), vec2(0.0, 0.165), vec2(0.0, 0.345),
			vec2(0.215, -0.325), vec2(0.265, -0.12), vec2(0.25, 0.09), vec2(0.18, 0.27),
			vec2(-0.215, -0.325), vec2(-0.265, -0.12), vec2(-0.25, 0.09), vec2(-0.18, 0.27));
		float near = 9.0, next = 9.0, own = 0.0;
		vec2 heart = vec2(0.0), other = vec2(0.0);
		for (int k = 0; k < 13; k++) {
			float d = length((at - hearts[k]) * (k < 5 ? vec2(1.12, 1.0) : vec2(0.92, 1.0)));
			if (d < near) { next = near; other = heart; near = d; heart = hearts[k]; own = float(k); }
			else if (d < next) { next = d; other = hearts[k]; }
		}
		float edge = (next - near) * 0.5;
		// The ring of small plates along the rim.
		float rim = a.y, cell = a.z * 25.0, wide = 0.062 + 0.012 * broad;
		vec2 way = normalize(heart - other + 1e-5);
		if (rim < wide) {
			own = 20.0 + floor(cell);
			edge = min(wide - rim, min(fract(cell), 1.0 - fract(cell)) * 0.1);
			way = vec2(0.0);
			heart = at - normalize(at) * (0.10 - rim);
		} else edge = min(edge, rim - wide);
		float seam = 1.0 - smoothstep(0.0012, 0.0042, edge);
		// Rays run out from the back of a plate, where it began to grow, and rings lie across them.
		vec2 grown = at - heart - vec2(-0.12 * heart.x, rim < wide ? 0.0 : 0.062);
		float far = length(grown);
		vec2 to_ = grown / max(far, 1e-4);
		vec3 h = LookHash3(vec3(own, 4.0, 1.0));
		float rays = LookNoise(vec3(to_ * 2.4 + own * 3.1, far * 9.0)) * 0.34 + LookNoise(vec3(to_ * 7.0 + own, far * 13.0)) * 0.28
			+ LookNoise(vec3(to_ * 19.0 + own, far * 16.0)) * 0.24 + LookNoise(vec3(p.xz * 60.0, own)) * 0.14;
		// Near where they start the rays run together.
		rays = mix(0.45, rays, smoothstep(0.004, 0.05, far));
		float rings = sin(edge * 520.0 + 5.0 * broad) * 0.5 + 0.5;
		colour = mix(vec3(0.034, 0.022, 0.010), vec3(0.215, 0.122, 0.038), smoothstep(0.42, 0.56, rays));
		colour = mix(colour, vec3(0.38, 0.255, 0.085), smoothstep(0.56, 0.66, rays) * 0.7);
		colour *= 0.84 + 0.28 * h.x;
		colour *= 0.88 + 0.16 * rings * smoothstep(0.03, 0.0, edge);
		colour = mix(colour, vec3(0.33, 0.25, 0.12), seam * 0.65);
		// A film of green and grey dust from sleeping under ledges, and a few scrapes.
		float film = smoothstep(0.45, 0.75, LookFbm(p * 9.0 + 3.0));
		colour = mix(colour, vec3(0.115, 0.125, 0.052), film * 0.55);
		colour *= 0.62 + 0.76 * grain * (0.75 + 0.5 * LookNoise(p * 210.0));
		float scrape = 1.0 - smoothstep(0.0, 0.05, abs(LookNoise(vec3(p.x * 9.0 + p.z * 5.0, 2.0, p.z * 1.6 - p.x * 2.0)) - 0.5));
		colour = mix(colour, vec3(0.34, 0.29, 0.18), scrape * smoothstep(0.55, 0.8, broad) * 0.35);
		bump += (vec3(LookNoise(p * 130.0), 0.0, LookNoise(p * 130.0 + 9.0)) - vec3(0.5, 0.0, 0.5)) * 0.35;
		bump += vec3(way.x, 0.0, way.y) * -0.75 * smoothstep(0.010, 0.0, edge);
		bump += vec3(grown.x, 0.0, grown.y) / max(far, 0.01) * cos(edge * 520.0 + 5.0 * broad) * 0.07 * smoothstep(0.035, 0.0, edge);
		// Barnacles sit on it here and there.
		for (int k = 0; k < 7; k++) {
			vec3 r = LookHash3(vec3(float(k), 9.0, 2.0));
			vec2 to = p.xz - (r.xy - 0.5) * vec2(0.62, 0.8);
			float d = length(to) / (0.007 + 0.007 * r.z);
			float cone = smoothstep(1.0, 0.8, d);
			colour = mix(colour, vec3(0.50, 0.46, 0.37) * (0.75 + 0.25 * sin(atan(to.y, to.x) * 12.0)), cone * (1.0 - under));
			colour = mix(colour, vec3(0.05), smoothstep(0.36, 0.22, d) * (1.0 - under));
			bump += vec3(to.x, 0.0, to.y) / max(length(to), 1e-4) * smoothstep(0.3, 0.5, d) * smoothstep(1.1, 0.9, d) * 0.8 * (1.0 - under);
		}
		// Below it is pale horn, with one seam along the middle and a few across.
		float across = min(abs(p.x), abs(fract(p.z * 6.0 + 0.3) - 0.5) / 6.0);
		vec3 belly = vec3(0.62, 0.53, 0.33) * (0.8 + 0.3 * broad) * (0.85 + 0.3 * grain);
		belly = mix(belly, vec3(0.30, 0.22, 0.12), (1.0 - smoothstep(0.001, 0.004, across)) * 0.6);
		colour = mix(colour, belly, under);
		bump *= 1.0 - under;
		shade *= 1.0 - 0.35 * seam * (1.0 - under);
		o.Roughness = mix(0.52, 0.8, clamp(film * 0.7 + seam * 0.5 + 0.3 * (grain - 0.3), 0.0, 1.0));
		o.Specular = 0.34;
	} else {
		// Scales with pale skin between them: large on the head, small on the neck, longest on a flipper's front edge.
		float neck = what > 2.5 ? smoothstep(-0.60, -0.54, p.z) : 0.0;
		// Two sizes laid over each other would blur both, so the change is a line.
		float scale = what > 2.5 ? (p.z < -0.565 ? 5.6 : 13.0) : (a.z < 0.26 ? 5.0 : 9.0);
		vec2 held = RELIEF(relief, p * scale, rest, bump);
		float seam = smoothstep(0.25, 0.6, held.y), under = smoothstep(0.15, -0.45, rest.y);
		vec3 dark = mix(vec3(0.052, 0.038, 0.020), vec3(0.135, 0.095, 0.045), smoothstep(0.3, 0.7, LookNoise(p * scale * 5.0)));
		vec3 cream = vec3(0.50, 0.42, 0.24);
		colour = mix(dark * (0.75 + 0.5 * held.x), cream, seam * mix(0.85, 0.35, neck));
		// Pale below and dusky towards the tips.
		vec3 pale = mix(vec3(0.60, 0.52, 0.33), vec3(0.42, 0.34, 0.20), seam);
		colour = mix(colour, pale, under * (what > 2.5 ? 0.9 : 0.85));
		if (what < 2.5) colour = mix(colour, dark * 0.8, under * smoothstep(0.45, 0.95, a.y + 0.2 * (grain - 0.5)) * 0.7);
		float folds = neck * (0.5 + 0.5 * sin(p.z * 260.0 + 7.0 * LookNoise(p * 30.0)));
		colour = mix(colour, vec3(0.28, 0.24, 0.15), neck * 0.45) * (1.0 - 0.35 * folds);
		bump += vec3(0.0, 0.0, cos(p.z * 260.0 + 7.0 * LookNoise(p * 30.0))) * 0.35 * neck;
		if (what > 2.5) {
			// The beak is smooth horn with a line where it shuts.
			float beak = smoothstep(-0.752, -0.772, p.z);
			colour = mix(colour, vec3(0.34, 0.26, 0.13) * (0.7 + 0.5 * grain), beak * 0.85);
			bump *= 1.0 - 0.9 * beak;
			float line = p.y + 0.012 + 0.9 * (p.z + 0.735) * (p.z + 0.735) * 4.0 - 0.10 * (p.z + 0.79);
			float shut = (1.0 - smoothstep(0.0008, 0.0024, abs(line))) * smoothstep(-0.688, -0.696, p.z);
			colour = mix(colour, vec3(0.018, 0.012, 0.008), shut * 0.9);
			colour = mix(colour, cream * 0.95, smoothstep(0.0, 0.002, -line) * smoothstep(0.016, 0.006, -line) * smoothstep(-0.69, -0.70, p.z) * 0.5);
			vec2 nose = vec2(abs(p.x) - 0.009, p.y - 0.019);
			colour = mix(colour, vec3(0.012), (1.0 - smoothstep(0.0022, 0.0034, length(nose))) * step(p.z, -0.77));
			float lid = length((p.zy - vec2(-0.728, 0.016)) / vec2(1.15, 1.0));
			colour *= 1.0 - 0.72 * smoothstep(0.0245, 0.018, lid);
			bump *= smoothstep(0.018, 0.03, lid);
		}
		colour *= 0.85 + 0.3 * grain;
		shade *= mix(1.0, 0.75, smoothstep(0.5, 0.1, held.x));
		o.Roughness = mix(0.42, 0.62, seam);
		o.Specular = 0.42;
	}
	vec3 worked = Turned(turn, bump);
	o.Normal = normalize(n + (worked - n * dot(worked, n)) * 0.8);
	o.Albedo = colour;
	o.Occlusion = shade;
	// The sand and the lit water throw light back up at what turns away from the sun.
	o.Emissive = colour * lighting.OutdoorAmbient.rgb * vec3(0.20, 0.27, 0.27) * (0.55 - 0.5 * n.y) * shade;
}
]]
local SHELL = {
	{ 0.00, -0.500, -0.030, 0.000, 0.000, 0.000, 1.75, 2.3 },
	{ 0.04, -0.494, -0.030, 0.095, 0.022, 0.016, 1.75, 2.3 },
	{ 0.09, -0.474, -0.030, 0.180, 0.046, 0.032, 1.75, 2.3 },
	{ 0.16, -0.425, -0.030, 0.272, 0.086, 0.052, 1.75, 2.3 },
	{ 0.25, -0.335, -0.030, 0.355, 0.133, 0.070, 1.75, 2.3 },
	{ 0.35, -0.220, -0.030, 0.408, 0.170, 0.080, 1.75, 2.3 },
	{ 0.46, -0.090, -0.030, 0.426, 0.190, 0.084, 1.75, 2.3 },
	{ 0.57, 0.045, -0.030, 0.410, 0.186, 0.082, 1.75, 2.3 },
	{ 0.68, 0.175, -0.030, 0.362, 0.162, 0.074, 1.75, 2.3 },
	{ 0.78, 0.290, -0.030, 0.290, 0.126, 0.062, 1.75, 2.3 },
	{ 0.87, 0.388, -0.030, 0.202, 0.084, 0.046, 1.75, 2.3 },
	{ 0.94, 0.455, -0.030, 0.118, 0.046, 0.028, 1.75, 2.3 },
	{ 1.00, 0.500, -0.032, 0.000, 0.000, 0.000, 1.75, 2.3 },
}

local HEAD = {
	{ 0.00, -0.800, -0.004, 0.000, 0.000, 0.000, 2.0, 2.0 },
	{ 0.05, -0.797, -0.003, 0.015, 0.021, 0.023, 2.0, 2.0 },
	{ 0.12, -0.782, -0.001, 0.032, 0.040, 0.037, 2.0, 2.0 },
	{ 0.22, -0.750, 0.000, 0.050, 0.057, 0.048, 2.1, 2.2 },
	{ 0.33, -0.708, 0.000, 0.064, 0.068, 0.055, 2.2, 2.3 },
	{ 0.44, -0.655, 0.000, 0.073, 0.070, 0.060, 2.1, 2.3 },
	{ 0.54, -0.605, -0.001, 0.073, 0.065, 0.061, 2.0, 2.1 },
	{ 0.62, -0.565, -0.004, 0.071, 0.058, 0.062, 2.0, 2.0 },
	{ 0.72, -0.520, -0.010, 0.085, 0.056, 0.066, 2.0, 2.0 },
	{ 0.82, -0.475, -0.020, 0.125, 0.054, 0.070, 2.0, 2.0 },
	{ 0.91, -0.420, -0.030, 0.185, 0.050, 0.070, 2.0, 2.0 },
	{ 1.00, -0.330, -0.035, 0.200, 0.030, 0.050, 2.0, 2.0 },
}
local EYE = Vector3.new(0.0580, 0.016, -0.728)

local function Build(): Mesh.Shape
	local b = Mesh.New(24000)
	local function rows(what: number, y: number, z: number, shade: number, place: Vector3, normal: Vector3, last: number)
		Mesh.Row(b, 0, what, y, z, shade)
		Mesh.Row(b, 1, normal.X, normal.Y, normal.Z, last)
		Mesh.Row(b, 2, place.X, place.Y, place.Z, y)
	end
	-- The shell. Its rim is a lip that the plates round it notch.
	local shell = Loft.Body(SHELL, function(z: number, x: number, y: number, _angle: number): number
		local near = math.exp(-(y / 0.02) ^ 2)
		local rear = math.clamp((z + 0.1) / 0.5, 0, 1)
		return near * (0.012 + 0.006 * rear * math.sin(math.atan2(math.abs(x), z) * 27))
	end)
	-- The outline from above, to know how far the rim is and how far round.
	local outline: { Vector3 } = {}
	for step = 0, 120 do
		local edge = shell.At(step / 120, 0)
		outline[step + 1] = Vector3.new(edge.X, 0, edge.Z)
	end
	Loft.Lay(b, {
		Rows = 120,
		Row = 105,
		Closed = true,
		At = function(u: number, v: number): Vector3
			return shell.At(u, v * 2 * math.pi)
		end,
		Data = function(_, _u: number, v: number, place: Vector3, normal: Vector3)
			local here = Vector3.new(math.abs(place.X), 0, place.Z)
			local best, edge = math.huge, outline[1]
			for step = 1, #outline - 1 do
				local from, to = outline[step], outline[step + 1]
				local way = to - from
				local on = from + way * math.clamp((here - from):Dot(way) / math.max(way:Dot(way), 1e-9), 0, 1)
				local d = (here - on).Magnitude
				if d < best then
					best, edge = d, on
				end
			end
			-- The rim's plates are as long as each other, so the way round goes by length and not by section.
			local round = math.atan2(edge.X * 1.17, edge.Z) / math.pi / 2
			rows(0, best, if place.X < 0 then 1 - round else round, 0.9 + 0.1 * math.sin(v * 2 * math.pi), place, normal, 0)
		end,
	})
	-- Head and neck. Lids stand out round the eye.
	local head = Loft.Body(HEAD, function(z: number, x: number, y: number, _angle: number): number
		if math.abs(x) < 0.025 or z > -0.62 then
			return 0
		end
		local far = math.sqrt(((z - EYE.Z) / 1.15) ^ 2 + (y - EYE.Y) ^ 2)
		return 0.0036 * math.exp(-((far - 0.0225) / 0.0055) ^ 2) - 0.004 * math.exp(-(far / 0.014) ^ 2)
	end)
	Loft.Lay(b, {
		Rows = 96,
		Row = 65,
		Closed = true,
		At = function(u: number, v: number): Vector3
			return head.At(u, v * 2 * math.pi)
		end,
		Data = function(_, _u: number, v: number, place: Vector3, normal: Vector3)
			-- The shell's front hangs over the neck.
			local over = math.clamp((-0.46 - place.Z) / 0.08, 0, 1)
			rows(3, 0, 0, (0.45 + 0.55 * over) * (0.9 + 0.1 * math.sin(v * 2 * math.pi)), place, normal, 0)
		end,
	})
	for _, side in { 1, -1 } do
		Loft.Ball(b, Vector3.new(EYE.X * side - side * 0.007, EYE.Y, EYE.Z), Vector3.new(side, 0.08, -0.3).Unit, 0.0175, 0.72, function(_, far, turn, place, normal)
			rows(4, far, turn, 1, place, normal, 0)
		end)
		-- Front flippers, stretched out to the side at rest.
		Loft.Fin(b, {
			Rows = 44, Row = 41,
			Front = { { -0.085, -0.07 }, { -0.108, 0.10 }, { -0.120, 0.20 }, { -0.085, 0.32 }, { -0.005, 0.43 }, { 0.085, 0.51 }, { 0.155, 0.55 } },
			Back = { { 0.095, -0.07 }, { 0.072, 0.10 }, { 0.068, 0.20 }, { 0.090, 0.30 }, { 0.128, 0.40 }, { 0.158, 0.49 }, { 0.155, 0.55 } },
			Chord = Vector3.zAxis, Span = Vector3.xAxis * side, Root = Vector3.new(0.27 * side, -0.035, -0.33),
			Thick = 0.135, Thin = 0.04,
			Data = function(_, out, depth, _side, place, normal)
				rows(1, math.clamp(out * 1.12 - 0.12, 0, 1), depth, 0.5 + 0.5 * math.clamp(out * 5, 0, 1), place, normal, 0)
			end,
		})
		Loft.Fin(b, {
			Rows = 24, Row = 29,
			Front = { { -0.035, -0.06 }, { -0.055, 0.06 }, { -0.075, 0.15 }, { -0.070, 0.23 }, { -0.010, 0.285 } },
			Back = { { 0.040, -0.06 }, { 0.045, 0.06 }, { 0.055, 0.15 }, { 0.045, 0.23 }, { -0.010, 0.285 } },
			Chord = Vector3.new(-0.86 * side, 0, 0.5), Span = Vector3.new(0.5 * side, -0.12, 0.86),
			Root = Vector3.new(0.17 * side, -0.05, 0.36), Thick = 0.13, Thin = 0.05,
			Data = function(_, out, depth, _side, place, normal)
				rows(2, out, depth, 0.5 + 0.5 * math.clamp(out * 4, 0, 1), place, normal, 0)
			end,
		})
	end
	return Mesh.Finish(b, "ReefTurtleMesh", false, 0.4)
end

-- One stroke of the front flippers: when, how far up, how far back, how much the front edge dips. First it glides,
-- then lifts them quickly, and pulls them down and back in the lower half of a flat eight.
local STROKE = Loft.Keys({
	{ 0.00, 0.06, 0.52, 0.00 },
	{ 0.26, 0.10, 0.46, 0.00 },
	{ 0.44, 0.78, 0.10, -0.34 },
	{ 0.53, 0.80, -0.02, 0.18 },
	{ 0.74, -0.52, 0.22, 0.52 },
	{ 0.85, -0.58, 0.60, 0.10 },
	{ 1.00, 0.06, 0.52, 0.00 },
})

-- Seconds from one stroke to the next.
local BEAT = 3.1

-- What a stroke does to the whole animal: the pull drives it on and lifts the nose, and it sinks back in the glide.
function Turtle.Heave(clock: number, size: number): CFrame
	local beat = (clock / BEAT - 0.72) * 2 * math.pi
	return CFrame.new(0, -0.025 * size * math.cos(beat), -0.04 * size * math.sin(beat)) * CFrame.Angles(0.07 * math.sin(beat), 0, 0)
end

function Turtle.Swim(part: MeshPart, clock: number, right: number, up: number)
	local beat = clock / BEAT % 1
	local late = (beat - 0.07) % 1
	part:SetMaterialParameter("stroke", Rect.new(STROKE(beat, 2), STROKE(beat, 3), STROKE(beat, 4), STROKE(late, 2)))
	part:SetMaterialParameter("head", Rect.new(right, up, 0.16 * math.sin(beat * 2 * math.pi + 1), 0.08 * math.sin(clock * 0.7)))
end

local shader: string?
local shape: Mesh.Shape?

-- `size` is the length of its shell in metres.
function Turtle.New(name: string, _kind: string, size: number, _seed: number, parent: Instance): MeshPart
	shader = shader or Look.Shader("ReefTurtleLook", SHADER)
	local built = shape or Build()
	shape = built
	local material = Look.Material(`Reef{name}Skin`, shader :: string, { Values = { size = size }, Pictures = { relief = "shell" } })
	local part = Mesh.Part(name, built, material, CFrame.identity, parent, Vector3.one * size)
	part:SetAttribute("OnCut", true)
	part:SetAttribute("Middle", (built.High + built.Low) / 2 * size)
	return part
end

-- For looking at it still: `phase` is a second of its stroke.
function Turtle.View(part: MeshPart, phase: number, turn: number)
	Turtle.Swim(part, phase, turn, 0)
end

return Turtle
