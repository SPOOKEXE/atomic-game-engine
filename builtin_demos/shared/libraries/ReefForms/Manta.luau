--!native
--!strict
--!optimize 2
-- A reef manta: one wing from tip to tip with a mouth between two rolled fins, that beats slowly and bends most
-- near its ends. And a ribbontail ray with blue spots, which lies on the sand or ripples over it.

local Loft = require(script.Parent.Loft)
local Look = require(script.Parent.Parent.ReefKit.Look)
local Mesh = require(script.Parent.Parent.ReefKit.Mesh)

local Manta = {}

-- One from wing tip to wing tip. Free rows: what it is (0 wing, 1 fin beside the mouth, 2 back fin, 3 tail, 4 eye),
-- how far back on its section, 1 above to -1 below, and shade; then how deep in the mouth, how far out on a fin,
-- and an eye's angle; then the place at rest.
local SHADER = [[
#include "engine/look"
#pragma parameter float size = 4
#pragma parameter float kind = 0 // 0 manta, 1 ribbontail ray
#pragma parameter float phase = 0
#pragma parameter float beat = 0.13 // how far the tips go up and down
#pragma parameter float hold = 0.03 // how far they hang above the body between
#pragma parameter float turn = 0
#pragma parameter float seed = 0
void Vertex(inout VertexInput v) {
	vec3 p = v.Attribute[2].xyz;
	vec3 n = normalize(TurnToWorld(vec4(-v.Rotation.xyz, v.Rotation.w), v.Normal));
	vec3 a = normalize(cross(n, abs(n.y) < 0.9 ? vec3(0, 1, 0) : vec3(1, 0, 0))), b = cross(n, a);
	vec3 from[3] = vec3[3](p, p + a * 0.002, p + b * 0.002), to[3];
	for (int k = 0; k < 3; k++) {
		vec3 q = from[k];
		float side = q.x < 0.0 ? -1.0 : 1.0, r = abs(q.x) * 2.0, lift, lean;
		if (kind < 0.5) {
			// The wing bends about its root. The tip follows late, and the back edge later than the front one.
			float late = 1.35 * r + 1.1 * q.z, up = r * r * (0.35 + 0.65 * r);
			float wave = sin(phase - late), rise = 2.0 * (0.7 * r + 1.95 * r * r);
			lift = up * (beat * wave + hold) - 0.012 * wave;
			lean = rise * (beat * wave + hold) - 2.0 * 1.35 * up * beat * cos(phase - late);
			lift += turn * side * up * 0.05;
		} else {
			// A ripple runs back along the sides of its disc. Snout, back and tail stay calm.
			float edge = v.Attribute[0].x > 2.5 ? 0.0 : smoothstep(0.12, 0.5, abs(q.x)) + 0.12 * smoothstep(0.0, 0.5, q.z);
			lift = beat * edge * sin(phase - 10.0 * q.z);
			lean = 0.0;
		}
		// What goes up comes in, so the wing keeps its length.
		float share = 1.0 / sqrt(1.0 + lean * lean);
		float in_ = abs(q.x) * (1.0 - mix(1.0, share, 0.55));
		float tail = max(q.z - 0.26, 0.0);
		q = vec3(q.x - side * in_ - lean * side * share * q.y, q.y * share + lift, q.z);
		q.x += turn * tail * tail * 1.4 + 0.10 * tail * sin(phase * 0.5 - 5.0 * tail);
		q.y += 0.12 * tail * sin(phase - 1.5 - 4.0 * tail);
		to[k] = q;
	}
	v.Position += TurnToWorld(v.Rotation, (to[0] - p) * size);
	v.Normal = TurnToWorld(v.Rotation, normalize(cross(to[1] - to[0], to[2] - to[0])));
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 a = i.Attributes[0], b = i.Attributes[1];
	vec3 p = i.Attributes[2].xyz, n = normalize(i.Normal);
	float what = a.x, deep = b.x;
	if (what > 3.5) {
		float far = b.y;
		o.Albedo = mix(vec3(0.002), kind < 0.5 ? vec3(0.07, 0.06, 0.05) : vec3(0.55, 0.42, 0.12), smoothstep(0.42, 0.5, far)) * (1.0 - 0.9 * smoothstep(0.75, 0.9, far));
		o.Roughness = 0.1;
		o.Specular = 0.8;
		return;
	}
	vec3 q = p + seed * 2.3;
	float side = p.x < 0.0 ? -1.0 : 1.0, x = abs(p.x);
	float broad = LookNoise(q * 11.0), blots = LookFbm(q * 26.0), fine = LookNoise(q * 420.0);
	float above = smoothstep(-0.12, 0.12, a.z);
	vec3 colour;
	float shade = a.w;
	if (kind < 0.5) {
		// The back: nearly black, with a pale mark on each shoulder that fades towards the tail.
		vec3 back = vec3(0.026, 0.027, 0.032) * (0.7 + 0.7 * blots);
		float front = -0.085 + 0.20 * (x - 0.05) + 0.02 * (broad - 0.5);
		float mark = smoothstep(front - 0.012, front + 0.006, p.z) * (1.0 - smoothstep(front + 0.012, front + 0.10, p.z + 0.03 * (blots - 0.5)));
		mark *= smoothstep(0.035, 0.075, x) * (1.0 - smoothstep(0.16, 0.255, x + 0.03 * (broad - 0.5)));
		back = mix(back, vec3(0.42, 0.43, 0.43), mark * 0.85);
		back = mix(back, vec3(0.17, 0.17, 0.17), smoothstep(0.45, 0.495, x) * 0.4);
		// The belly: white, dusky along the back of the wing, with dark spots that tell one manta from another.
		vec3 white = vec3(0.80, 0.80, 0.77) * (0.88 + 0.2 * blots);
		float dusk = smoothstep(0.60, 0.94, a.y + 0.22 * (broad - 0.5) + 0.10 * (blots - 0.5)) * smoothstep(0.10, 0.22, x);
		vec3 belly = mix(white, vec3(0.085, 0.09, 0.10), dusk * 0.9);
		vec2 grid = p.xz * 21.0 + seed;
		for (int k = 0; k < 9; k++) {
			vec2 cell = floor(grid) + vec2(k % 3 - 1, k / 3 - 1);
			vec3 h = LookHash3(vec3(cell, 6.0 + seed));
			vec2 to = grid - cell - 0.2 - 0.6 * h.xy;
			vec2 middle = (cell + 0.2 + 0.6 * h.xy - seed) / 21.0;
			// They lie between the gills and behind them, few towards the wings.
			float room = smoothstep(0.17, 0.09, abs(middle.x)) * smoothstep(0.02, 0.09, middle.y) * smoothstep(0.24, 0.19, middle.y);
			room = max(room, 0.55 * smoothstep(0.035, 0.015, abs(middle.x)) * smoothstep(-0.08, -0.05, middle.y));
			float wide = 0.13 + 0.26 * h.z * h.z;
			float spot = 1.0 - smoothstep(wide * 0.75, wide, length(to * vec2(1.0, 0.8)) + 0.12 * (blots - 0.5));
			belly = mix(belly, vec3(0.035, 0.037, 0.042), spot * step(1.0 - room * 0.75, LookHash3(vec3(cell, 2.0)).x));
		}
		// Five gills on each side, that lie closer together towards the tail.
		float slope = 0.0;
		for (int k = 0; k < 5; k++) {
			float f = float(k), at = -0.060 + 0.0245 * f, inner = 0.040 + 0.004 * f, outer = 0.112 - 0.010 * f;
			float t = clamp((x - inner) / (outer - inner), 0.0, 1.0);
			float d = p.z - (at - 0.020 * t * t + 0.012 * t);
			float own = smoothstep(inner - 0.004, inner + 0.006, x) * (1.0 - smoothstep(outer - 0.008, outer + 0.002, x));
			float slot = own * (1.0 - smoothstep(0.0014, 0.0034, abs(d)));
			belly = mix(belly, vec3(0.045, 0.035, 0.038), slot * 0.92);
			belly *= 1.0 - 0.22 * own * smoothstep(-0.016, -0.002, d) * (1.0 - smoothstep(-0.002, 0.0, d));
			slope += own * 0.35 * smoothstep(-0.016, -0.003, d) * (1.0 - smoothstep(-0.003, 0.0, d)) * (1.0 - above);
		}
		colour = mix(belly, back, above);
		if (what > 0.5 && what < 1.5) colour = mix(vec3(0.030, 0.031, 0.036), white * 0.8, smoothstep(0.15, 0.0, a.z) * smoothstep(0.5, 0.15, b.y) * 0.8);
		if (what > 1.5) colour = back;
		// The mouth: dark inside, with pale plates that sieve the water.
		colour = mix(colour, vec3(0.055, 0.045, 0.05), smoothstep(0.02, 0.3, deep));
		shade *= 1.0 - 0.85 * smoothstep(0.0, 0.7, deep);
		o.Normal = normalize(n + (vec3(fine, LookNoise(q * 390.0 + 5.0), LookNoise(q * 400.0 + 9.0)) - 0.5) * 0.05);
		o.Normal = normalize(o.Normal + vec3(dFdx(slope), 0.0, dFdy(slope)) * 0.4);
		o.Roughness = mix(0.62, 0.46, above);
	} else {
		// Sand yellow, with round spots of a blue that seems to shine, and two blue lines down the tail.
		colour = mix(vec3(0.125, 0.092, 0.038), vec3(0.245, 0.185, 0.080), blots) * (0.92 + 0.12 * fine);
		vec2 grid = p.xz * 25.0 + (vec2(broad, blots) - 0.5) * 0.7;
		float spots = 0.0, ring = 0.0;
		for (int k = 0; k < 9; k++) {
			vec2 cell = floor(grid) + vec2(k % 3 - 1, k / 3 - 1);
			vec3 h = LookHash3(vec3(cell, 5.0));
			float d = length(grid - cell - 0.25 - 0.5 * h.xy), wide = 0.09 + 0.24 * h.z * smoothstep(0.52, 0.30, length(p.xz)) + 0.06 * h.x;
			spots = max(spots, 1.0 - smoothstep(wide * 0.6, wide, d));
			ring = max(ring, 1.0 - smoothstep(wide, wide + 0.12, d));
		}
		if (what > 2.5) { spots = 1.0 - smoothstep(0.3, 0.45, abs(abs(a.z) - 0.4) * 2.0); ring = 0.0; }
		colour = mix(colour, vec3(0.055, 0.042, 0.022), ring * above * 0.7);
		colour = mix(colour, vec3(0.040, 0.155, 0.36) * (0.8 + 0.4 * blots), spots * above);
		colour = mix(vec3(0.72, 0.68, 0.58), colour, above);
		o.Normal = normalize(n + (vec3(fine, LookNoise(q * 390.0 + 5.0), LookNoise(q * 400.0 + 9.0)) - 0.5) * 0.08);
		o.Roughness = 0.5;
	}
	o.Albedo = colour;
	o.Specular = 0.42;
	o.Occlusion = shade;
	// The sand and the lit water throw light back up at what turns away from the sun.
	o.Emissive = colour * lighting.OutdoorAmbient.rgb * vec3(0.20, 0.27, 0.27) * (0.55 - 0.5 * n.y) * shade;
	// The thin ends of the wings let some of the sun through.
	if (what < 1.5) o.Emissive += colour * lighting.Direct.rgb * 0.05 * smoothstep(0.24, 0.48, x) * (1.0 - above);
}
]]

type Shape = {
	-- By the distance from the middle: front edge, back edge, how thick above and below, and height.
	Wing: Loft.Keys,
	Mouth: number,
}

local MANTA: Shape = {
	Wing = Loft.Keys({
		{ 0.000, -0.172, 0.252, 0.050, 0.034, 0.000 },
		{ 0.045, -0.173, 0.249, 0.049, 0.034, 0.000 },
		{ 0.085, -0.170, 0.238, 0.044, 0.031, 0.000 },
		{ 0.110, -0.146, 0.224, 0.038, 0.027, 0.000 },
		{ 0.140, -0.122, 0.202, 0.030, 0.021, 0.000 },
		{ 0.190, -0.104, 0.168, 0.021, 0.014, 0.001 },
		{ 0.250, -0.082, 0.140, 0.0145, 0.009, 0.002 },
		{ 0.320, -0.046, 0.124, 0.0100, 0.006, 0.003 },
		{ 0.390, 0.006, 0.122, 0.0070, 0.004, 0.003 },
		{ 0.450, 0.066, 0.134, 0.0042, 0.0026, 0.002 },
		{ 0.485, 0.112, 0.150, 0.0022, 0.0016, 0.001 },
		{ 0.500, 0.152, 0.158, 0.0008, 0.0006, 0.000 },
	}),
	Mouth = 0.082,
}

local RAY: Shape = {
	Wing = Loft.Keys({
		{ 0.000, -0.520, 0.480, 0.105, 0.030, 0.000 },
		{ 0.080, -0.512, 0.470, 0.100, 0.028, 0.000 },
		{ 0.160, -0.478, 0.440, 0.080, 0.022, 0.000 },
		{ 0.250, -0.415, 0.375, 0.050, 0.014, 0.000 },
		{ 0.340, -0.315, 0.280, 0.028, 0.008, 0.000 },
		{ 0.420, -0.190, 0.165, 0.014, 0.004, 0.000 },
		{ 0.470, -0.080, 0.060, 0.007, 0.002, 0.000 },
		{ 0.500, -0.012, -0.004, 0.002, 0.001, 0.000 },
	}),
	Mouth = 0,
}

local function Rows(b: Mesh.Builder, what: number, back: number, top: number, shade: number, deep: number, out: number, place: Vector3)
	Mesh.Row(b, 0, what, back, top, shade)
	Mesh.Row(b, 1, deep, out, 0, 0)
	Mesh.Row(b, 2, place.X, place.Y, place.Z, 0)
end

local function Wing(b: Mesh.Builder, shape: Shape, eyes: number)
	local ROW = 97
	-- The mouth is a slot in the front edge that goes in from lip to lip.
	local function inside(x: number, turn: number): number
		if shape.Mouth == 0 then
			return 0
		end
		local far = math.min(turn, 2 * math.pi - turn) / 0.62
		local wide = 1 - Loft.Smooth(shape.Mouth * 0.90, shape.Mouth * 1.02, x)
		return if far < 1 then math.sqrt(1 - far * far) * wide else 0
	end
	Loft.Lay(b, {
		Rows = 193,
		Row = ROW,
		Closed = true,
		At = function(u: number, v: number): Vector3
			-- Sections lie closest at the tips, where the outline is round.
			local across = math.sin((u - 0.5) * math.pi) * 0.35 + (u - 0.5) * 0.65
			local x = math.abs(across)
			x = math.min(x / 0.675 * 0.5, 0.5)
			local turn = v * 2 * math.pi
			local depth = 0.5 - 0.5 * math.cos(turn)
			local top = turn <= math.pi
			local front, back = shape.Wing(x, 2), shape.Wing(x, 3)
			local thick = shape.Wing(x, if top then 4 else 5) * Loft.Foil(depth)
			local deep = inside(x, turn)
			local z = front + (back - front) * depth
			local y = shape.Wing(x, 6) + (if top then thick else -thick)
			if shape.Mouth > 0 then
				-- The body stands up between the wings, and the lips are pushed apart in front.
				local middle = math.exp(-(x / 0.075) ^ 2)
				y += (if top then 1 else -0.5) * middle * 0.014 * math.sin(math.min(depth, 1) * math.pi) ^ 0.7
				local lips = (1 - Loft.Smooth(0.06, 0.09, x)) * math.exp(-(depth / 0.05) ^ 2)
				y += (if top then 0.012 else -0.016) * lips * (1 - deep) * math.min(math.abs(math.sin(turn)) * 4, 1)
				z += deep * 0.075 + (if top then 0 else 0.012 * lips)
			else
				-- Two bumps for the eyes of a ray that lies on the sand.
				local bump = math.exp(-(((x - 0.088) / 0.038) ^ 2 + ((z + 0.27) / 0.055) ^ 2))
				y += if top then bump * eyes else 0
			end
			return Vector3.new(if across < 0 then -x else x, y, z)
		end,
		Data = function(_, _u: number, v: number, place: Vector3, normal: Vector3)
			local turn = v * 2 * math.pi
			local depth = 0.5 - 0.5 * math.cos(turn)
			local top = math.clamp(math.sin(turn) * 6, -1, 1)
			Rows(b, 0, depth, top, 0.93 + 0.07 * normal.Y, inside(math.abs(place.X), turn), 0, place)
		end,
	})
end

-- A whip along the middle, from the back of the body.
local function Tail(b: Mesh.Builder, from: Vector3, long: number, wide: number)
	Loft.Lay(b, {
		Rows = 40,
		Row = 13,
		Closed = true,
		At = function(u: number, v: number): Vector3
			local turn = v * 2 * math.pi
			local thick = wide * (1 - u) ^ 1.1 + 0.0004
			return from + Vector3.new(math.cos(turn) * thick, math.sin(turn) * thick * 0.8, u * long)
		end,
		Data = function(_, u: number, v: number, place: Vector3, _normal: Vector3)
			Rows(b, 3, u, math.sin(v * 2 * math.pi), 1, 0, u, place)
		end,
	})
end

local function Eye(b: Mesh.Builder, at: Vector3, way: Vector3, wide: number)
	for _, side in { 1, -1 } do
		Loft.Ball(b, Vector3.new(at.X * side, at.Y, at.Z), Vector3.new(way.X * side, way.Y, way.Z).Unit, wide, 0.7, function(_, far, _turn, place, _normal)
			Rows(b, 4, 0, 1, 1, 0, far, place)
		end)
	end
end

local function BuildManta(): Mesh.Shape
	local b = Mesh.New(24000)
	Wing(b, MANTA, 0)
	for _, side in { 1, -1 } do
		-- The fins beside the mouth: broad paddles that hang forward and curl in at their ends.
		Loft.Lay(b, {
			Rows = 30,
			Row = 33,
			Closed = true,
			At = function(u: number, v: number): Vector3
				local turn = v * 2 * math.pi
				local depth = 0.5 - 0.5 * math.cos(turn)
				local face = if turn <= math.pi then 1 else -1
				local round = math.sqrt(math.max(1 - math.max((u - 0.62) / 0.38, 0) ^ 2, 0))
				local wide = (0.030 + 0.013 * math.sin(u * math.pi * 0.8)) * round + 0.0006
				local thick = (0.0085 * (1 - u) + 0.0028) * Loft.Foil(depth) * round
				-- The paddle rolls from flat against the head to a scoop that opens inward.
				local roll = 0.25 + 0.75 * u
				local up = (0.5 - depth) * 2
				local curl = 0.030 * (up * up) * u * round * round
				local x = 0.092 + 0.012 * math.sin(u * 2.2) - 0.030 * u * u - curl - face * thick
				local y = -0.004 - 0.020 * u + up * wide * math.cos(roll * 0.5) - 0.010 * u * u
				local z = -0.118 - 0.142 * u + up * wide * 0.32 * (1 - u)
				return Vector3.new(x * side, y, z)
			end,
			Flip = side > 0,
			Data = function(_, u: number, v: number, place: Vector3, _normal: Vector3)
				Rows(b, 1, v, if v < 0.5 then 1 else -1, 0.7 + 0.3 * u, 0, u, place)
			end,
		})
	end
	-- A small fin where the tail begins.
	Loft.Fin(b, {
		Rows = 12, Row = 21,
		Front = { { 0, -0.012 }, { 0.016, 0.010 }, { 0.034, 0.021 } },
		Back = { { 0.040, -0.012 }, { 0.044, 0.008 }, { 0.036, 0.021 } },
		Chord = Vector3.zAxis, Span = Vector3.yAxis, Root = Vector3.new(0, 0.006, 0.205), Thick = 0.07, Thin = 0.04,
		Data = function(_, out, depth, _side, place, _normal)
			Rows(b, 2, depth, 1, 1, 0, out, place)
		end,
	})
	Tail(b, Vector3.new(0, 0, 0.225), 0.42, 0.0065)
	Eye(b, Vector3.new(0.099, 0.004, -0.133), Vector3.new(1, 0.1, -0.45), 0.0062)
	return Mesh.Finish(b, "ReefMantaMesh", false, 0.2)
end

local function BuildRay(): Mesh.Shape
	local b = Mesh.New(22000)
	Wing(b, RAY, 0.050)
	Tail(b, Vector3.new(0, 0.012, 0.40), 1.15, 0.030)
	Eye(b, Vector3.new(0.106, 0.112, -0.275), Vector3.new(0.85, 0.5, -0.3), 0.024)
	return Mesh.Finish(b, "ReefRayMesh", false, 0.2)
end

local shader: string?
local shapes: { [string]: Mesh.Shape } = {}

-- `kind` is "Manta" or "Ray". `size` is from wing tip to wing tip in metres.
function Manta.New(name: string, kind: string, size: number, seed: number, parent: Instance): MeshPart
	shader = shader or Look.Shader("ReefMantaLook", SHADER)
	local shape = shapes[kind] or (if kind == "Ray" then BuildRay() else BuildManta())
	shapes[kind] = shape
	local material = Look.Material(`Reef{name}Skin`, shader :: string, { Values = { size = size, seed = seed, kind = if kind == "Ray" then 1 else 0 } })
	local part = Mesh.Part(name, shape, material, CFrame.identity, parent, Vector3.one * size)
	part:SetAttribute("OnCut", true)
	part:SetAttribute("Middle", (shape.High + shape.Low) / 2 * size)
	return part
end

-- `beat` is how hard it swims, 0 to 1. A manta beats once in four seconds, and glides on some of its beats.
function Manta.Swim(part: MeshPart, kind: string, clock: number, beat: number, turn: number)
	if kind == "Ray" then
		part:SetMaterialParameter("phase", clock * 5.5)
		part:SetMaterialParameter("beat", 0.05 * beat)
	else
		part:SetMaterialParameter("phase", clock / 3.9 * 2 * math.pi)
		part:SetMaterialParameter("beat", 0.15 * beat)
		part:SetMaterialParameter("hold", 0.035)
		part:SetMaterialParameter("turn", math.clamp(turn, -0.8, 0.8))
	end
end

function Manta.View(part: MeshPart, phase: number, turn: number)
	Manta.Swim(part, if part.Size.Y > part.Size.X * 0.9 then "Ray" else "Manta", phase, 1, turn)
end

return Manta
