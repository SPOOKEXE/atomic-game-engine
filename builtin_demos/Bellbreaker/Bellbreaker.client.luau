--!strict
--!native
-- The player's half of Bellbreaker.luau, which is the film itself.
--
-- Poses, cameras and the numbers of the screen follow from the film's second alone, so any moment can be shown by
-- itself. Only what hangs (braid, scarf) and bursts of particles need the moments before.

local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")
local Lighting = game:GetService("Lighting")
local Players = game:GetService("Players")

local LENGTH = 48
local V, RGB = Vector3.new, Color3.fromRGB
local ZERO = Vector3.zero

-- ---- numbers ------------------------------------------------------------------------------------------------------

-- 0 before `a`, 1 after `b`, smooth between.
local function Ramp(t: number, a: number, b: number): number
	local x = math.clamp((t - a) / (b - a), 0, 1)
	return x * x * (3 - 2 * x)
end

-- 1 at `at`, gone after `long` seconds, 0 before.
local function Fade(t: number, at: number, long: number): number
	return if t < at then 0 else math.clamp(1 - (t - at) / long, 0, 1) ^ 2
end

local function Mix(a: number, b: number, x: number): number
	return a + (b - a) * x
end

-- A frame whose Y runs from `a` to `b`, in the middle between them.
local function Along(a: Vector3, b: Vector3, hint: Vector3?): CFrame
	local way = b - a
	local up = if way.Magnitude > 1e-4 then way.Unit else Vector3.yAxis
	local side = up:Cross(hint or Vector3.zAxis)
	if side.Magnitude < 1e-3 then
		side = up:Cross(Vector3.xAxis)
	end
	side = side.Unit
	return CFrame.fromMatrix((a + b) / 2, side, up, side:Cross(up))
end

-- Elbow and hand of an arm from `a` that wants to reach `c`; the elbow bends towards `pole`.
local function Bend(a: Vector3, c: Vector3, upper: number, lower: number, pole: Vector3): (Vector3, Vector3)
	local way = c - a
	local far = math.clamp(way.Magnitude, math.abs(upper - lower) + 0.01, (upper + lower) * 0.999)
	local ahead = if way.Magnitude > 1e-4 then way.Unit else -Vector3.yAxis
	local x = (upper * upper - lower * lower + far * far) / (2 * far)
	local side = pole - ahead * pole:Dot(ahead)
	side = if side.Magnitude > 1e-3 then side.Unit else Vector3.xAxis
	return a + ahead * x + side * math.sqrt(math.max(upper * upper - x * x, 0)), a + ahead * far
end

-- ---- meshes -------------------------------------------------------------------------------------------------------

-- Turns a profile of { radius, height } round Y. Every mesh fills a box of one metre, so a part's Size is its size.
-- `rough` knocks it out of round, `inside` turns it to face inwards.
local function Lathe(name: string, profile: { { number } }, sides: number, rough: number?, inside: boolean?): string
	local points: { { Vector3 } } = {}
	local low: Vector3, high: Vector3 = Vector3.one * math.huge, Vector3.one * -math.huge
	for row, ring in profile do
		points[row] = {}
		for side = 0, sides do
			local turn = side % sides / sides * 2 * math.pi
			local out = 1
			if rough then
				out += rough * math.noise(math.cos(turn) * 1.7 + 3, ring[2] * 2.3 + 1.3, math.sin(turn) * 1.7 + 8) * 2
			end
			local point = V(math.cos(turn) * ring[1] * out, ring[2], math.sin(turn) * ring[1] * out)
			points[row][side + 1] = point
			low, high = low:Min(point) :: Vector3, high:Max(point) :: Vector3
		end
	end
	local middle: Vector3, size: Vector3 = (low + high) / 2, high - low
	for _, ring in points do
		for index, point in ring do
			ring[index] = (point - middle) / size
		end
	end
	local vertices: { any }, indices: { number } = {}, {}
	local face = if inside then -1 else 1
	for row, ring in points do
		for side, point in ring do
			local before, after = ring[(side - 2) % sides + 1], ring[side % sides + 1]
			local under, over = points[math.max(row - 1, 1)][side], points[math.min(row + 1, #points)][side]
			local normal = (over - under):Cross(after - before)
			if normal.Magnitude < 1e-6 then
				normal = V(0, if row > #points / 2 then 1 else -1, 0)
			end
			table.insert(vertices, {
				Position = point,
				Normal = normal.Unit * face,
				UV = Vector2.new((side - 1) / sides, (row - 1) / (#points - 1)),
			})
		end
	end
	local wide = sides + 1
	for row = 0, #points - 2 do
		for side = 0, sides - 1 do
			local a, b = row * wide + side, row * wide + side + 1
			local c, d = a + wide, b + wide
			for _, corner in if inside then { a, b, c, b, d, c } else { a, c, b, b, c, d } do
				table.insert(indices, corner)
			end
		end
	end
	local mesh = Instance.new("EditableMesh")
	mesh.Name = name
	mesh.Parent = ReplicatedStorage
	assert(mesh:SetGeometry(vertices, indices), `{name} was refused`)
	return mesh.ContentId
end

-- A ball's profile, its poles drawn in by `blunt` below 1 towards a box with round edges.
local function Round(rows: number, blunt: number): { { number } }
	local profile = {}
	for row = 0, rows do
		local turn = -math.pi / 2 + row / rows * math.pi
		table.insert(profile, { math.max(math.cos(turn), 0) ^ blunt, math.sin(turn) })
	end
	return profile
end

local MESH = {
	Ball = Lathe("BellBall", Round(16, 1), 28),
	Bean = Lathe("BellBean", Round(12, 0.45), 20),
	Lump = Lathe("BellLump", Round(12, 0.5), 20, 0.22),
	Limb = Lathe("BellLimb", { { 0, 0 }, { 0.62, 0.01 }, { 0.78, 0.1 }, { 1, 0.42 }, { 0.92, 0.7 }, { 0.7, 0.95 }, { 0.5, 1 }, { 0, 1 } }, 16),
	Clay = Lathe("BellClay", { { 0, 0 }, { 0.72, 0 }, { 0.84, 0.08 }, { 0.8, 0.2 }, { 1, 0.3 }, { 1, 0.55 }, { 0.86, 0.68 }, { 0.92, 0.8 }, { 0.78, 1 }, { 0, 1 } }, 14, 0.14),
	Cone = Lathe("BellCone", { { 0, 0 }, { 1, 0 }, { 0.72, 0.35 }, { 0.34, 0.72 }, { 0, 1 } }, 12),
	Coat = Lathe("BellCoat", { { 0.98, 0 }, { 1, 0.02 }, { 0.82, 0.35 }, { 0.62, 0.72 }, { 0.55, 1 }, { 0, 1 } }, 24),
	Chest = Lathe("BellChest", { { 0, 0 }, { 0.74, 0 }, { 0.78, 0.25 }, { 1, 0.66 }, { 0.92, 0.84 }, { 0.4, 1 }, { 0, 1 } }, 20),
	Bell = Lathe("BellBell", { { 0, 0.16 }, { 0.84, 0.1 }, { 0.92, 0 }, { 1, 0.02 }, { 0.96, 0.12 }, { 0.78, 0.26 }, { 0.66, 0.5 }, { 0.6, 0.76 }, { 0.46, 0.9 }, { 0.16, 0.96 }, { 0.12, 1 }, { 0, 1 } }, 32),
	Dome = Lathe("BellDome", { { 0, 0 }, { 0.9, 0 }, { 1, 0.06 }, { 0.98, 0.3 }, { 0.86, 0.58 }, { 0.6, 0.82 }, { 0.3, 0.92 }, { 0.26, 1 }, { 0, 1 } }, 24, 0.05),
	Stack = Lathe("BellStack", { { 0, 0 }, { 1, 0 }, { 0.72, 0.5 }, { 0.62, 0.86 }, { 0.8, 0.88 }, { 0.8, 1 }, { 0.5, 1 }, { 0.45, 0.8 }, { 0, 0.8 } }, 16, 0.08),
	Pillar = Lathe("BellPillar", { { 0, 0 }, { 1, 0 }, { 1, 0.06 }, { 0.8, 0.08 }, { 0.7, 0.5 }, { 0.72, 0.92 }, { 0.92, 0.94 }, { 0.92, 1 }, { 0, 1 } }, 8, 0.06),
	Stone = Lathe("BellStone", { { 0, 0 }, { 0.7, 0.1 }, { 1, 0.45 }, { 0.72, 0.85 }, { 0, 1 } }, 6, 0.35),
	Hoop = Lathe("BellHoop", { { 0.80, 0 }, { 1, 0 }, { 1, 1 }, { 0.80, 1 }, { 0.80, 0 } }, 64),
	Sky = Lathe("BellSky", Round(24, 1), 48, nil, true),
}

-- ---- looks --------------------------------------------------------------------------------------------------------

-- Light falls in two flat steps, as paint on film does, and the edge against the light is bright.
local STEPS = [[
#include "engine/look"
void Vertex(inout VertexInput v) { PassObjectSpace(v); }
vec3 Air() { return 0.55 * lighting.Ambient.rgb + 0.75 * lighting.OutdoorAmbient.rgb; }
vec3 Haze(vec3 colour, vec3 at) {
	float far = 1.0 - exp(-max(length(at - lighting.Eye.xyz) - 30.0, 0.0) / 210.0);
	return mix(colour, vec3(0.86, 0.42, 0.34), far * 0.75);
}
vec3 Light(SurfaceOutput s, LightSample l) {
	float bare = dot(s.Normal, l.Direction);
	float lit = l.IsSun ? smoothstep(0.02, 0.07, bare) * smoothstep(0.3, 0.6, l.Shadow) : smoothstep(-0.1, 0.5, bare);
	return s.Albedo * l.Colour * lit * (1.0 - s.Custom[0].x);
}
]]

local SHADERS: { [string]: string } = {
	-- Cloth, skin, hair, wood and metal. `gloss` cuts a hard highlight.
	BellPaint = STEPS .. [[
#pragma parameter float gloss = 0.0
#pragma parameter float rim = 1.0
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	DefaultSurface(i, o);
	float edge = smoothstep(0.62, 0.70, 1.0 - clamp(dot(i.Normal, i.View), 0.0, 1.0));
	float shine = smoothstep(0.86, 0.89, dot(i.Normal, normalize(i.View + vec3(0.35, 0.75, 0.15))));
	o.Emissive = o.Albedo * Air() + (o.Albedo * 0.5 + 0.05) * edge * step(0.0, i.Normal.y + 0.35) * vec3(1.0, 0.72, 0.55) * 0.55 * rim
		+ mix(o.Albedo, vec3(1.0, 0.9, 0.7), 0.5) * shine * gloss;
	o.Custom[0].x = 0.0;
	o.Roughness = 1.0;
	o.Specular = 0.0;
}
]],
	-- Fired clay: bands of a potter's wheel, soot, and cracks the furnace is seen through.
	BellClay = STEPS .. [[
#pragma parameter float heat = 0.3
#pragma parameter float crack = 0.1
#pragma parameter float pale = 0.0
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	DefaultSurface(i, o);
	Look k = ReadLook(i, 1.0);
	vec3 toward;
	vec3 cell = LookCells(k.P * 0.62 + LookNoise(k.P * 1.7) * 0.3, toward);
	float gap = cell.y - cell.x;
	float seam = 1.0 - smoothstep(crack * 0.35, crack * 0.35 + 0.02, gap);
	float soot = smoothstep(0.52, 0.60, LookFbm(k.P * 0.7 + 4.0));
	float band = smoothstep(0.80, 0.86, sin(k.P.y * 9.0 + LookNoise(k.P) * 2.0));
	o.Albedo *= mix(1.0, 0.55, soot) * mix(1.0, 0.78, band) * mix(0.9, 1.1, step(0.5, cell.z));
	float edge = smoothstep(0.66, 0.72, 1.0 - clamp(dot(i.Normal, i.View), 0.0, 1.0));
	vec3 fire = mix(mix(vec3(0.9, 0.10, 0.02), vec3(1.0, 0.55, 0.12), smoothstep(0.02, 0.0, gap - crack * 0.2)), vec3(1.0, 0.95, 0.8), pale);
	o.Emissive = Haze(o.Albedo * Air() + o.Albedo * edge * vec3(1.0, 0.6, 0.4) * 0.8, i.WorldPosition) * (1.0 - seam)
		+ fire * seam * heat * mix(2.2, 1.1, pale);
	o.Custom[0].x = seam;
	o.Roughness = 1.0;
	o.Specular = 0.0;
}
]],
	-- Light of its own, no shade.
	BellGlow = [[
#include "engine/look"
#pragma parameter float power = 3.0
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	DefaultSurface(i, o);
	float facing = clamp(dot(i.Normal, i.View), 0.0, 1.0);
	LookUnlit(o, o.Albedo * power * (0.6 + 0.6 * facing));
}
]],
	-- A wave in the air: bright at its rim. Its opacity is the part's.
	BellWave = [[
#include "engine/look"
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	DefaultSurface(i, o);
	float edge = 1.0 - abs(dot(i.Normal, i.View));
	LookUnlit(o, o.Albedo * 2.2);
	o.Alpha = inColour.a * (0.15 + 0.85 * smoothstep(0.35, 0.75, edge));
}
]],
	-- Molten glass that cools: orange to green sea glass.
	BellGlass = STEPS .. [[
#pragma parameter float warm = 1.0
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	float facing = clamp(dot(i.Normal, i.View), 0.0, 1.0);
	float shine = smoothstep(0.80, 0.84, dot(i.Normal, normalize(i.View + vec3(0.3, 0.8, 0.1))));
	vec3 cool = mix(vec3(0.30, 0.85, 0.75), vec3(0.03, 0.22, 0.25), smoothstep(0.25, 0.6, facing)) + shine;
	vec3 hot = mix(vec3(0.75, 0.05, 0.01), vec3(1.0, 0.36, 0.06), smoothstep(0.25, 0.3, facing)) + vec3(0.9, 0.7, 0.35) * smoothstep(0.72, 0.76, facing);
	LookUnlit(o, mix(cool, hot, warm));
	o.Custom[0].x = 1.0;
	o.Alpha = 1.0;
}
]],
	-- The flat: plates of salt with raised rims, pools that hold the sky, and up to two places where it was struck.
	BellSalt = STEPS .. [[
#pragma parameter vec3 first = 0, 0, 0
#pragma parameter vec3 second = 0, 0, 0
float Struck(vec3 hit, vec2 at) {
	if (hit.z <= 0.0) return 0.0;
	vec2 off = at - hit.xy;
	float far = length(off) / hit.z, turn = atan(off.y, off.x);
	float ray = abs(fract(turn * 2.07 + LookNoise(vec3(off * 0.5, 2.0)) * 0.7) - 0.5) * 2.0;
	float ring = abs(fract(far * 4.0 + LookNoise(vec3(off * 0.7, 5.0)) * 0.9) - 0.5) * 2.0;
	return step(far, 1.0) * max(1.0 - smoothstep(0.05, 0.09, ray * (0.25 + far) + far * 0.05), (1.0 - smoothstep(0.05, 0.10, ring)) * step(far, 0.8));
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec2 at = i.WorldPosition.xz;
	float away = length(i.WorldPosition - lighting.Eye.xyz);
	vec3 toward;
	vec3 cell = LookCells(vec3(at * 0.42 + LookNoise(vec3(at * 0.8, 0.0)) * 0.25, 0.5), toward);
	float rim = (1.0 - smoothstep(0.05, 0.10, cell.y - cell.x)) * (1.0 - smoothstep(40.0, 110.0, away));
	float pool = smoothstep(0.55, 0.57, LookFbm(vec3(at * 0.018, 3.0))) * (1.0 - rim);
	float struck = max(Struck(first, at), Struck(second, at));
	float low = pow(1.0 - clamp(i.View.y, 0.0, 1.0), 3.0);
	vec3 salt = mix(vec3(0.74, 0.66, 0.68), vec3(0.92, 0.88, 0.86), rim) * mix(0.94, 1.03, step(0.5, cell.z));
	o.Albedo = mix(salt, vec3(0.20, 0.18, 0.30), pool * 0.8) * (1.0 - struck * 0.8);
	o.Emissive = Haze(o.Albedo * Air() + pool * mix(vec3(0.10, 0.12, 0.26), vec3(0.95, 0.46, 0.34), low) * 0.55, i.WorldPosition);
	o.Custom[0].x = 0.5 * (1.0 - exp(-away / 300.0));
	o.Roughness = 1.0;
	o.Specular = 0.0;
}
]],
	-- A painted evening: bands of colour, a low sun, long flat clouds cut from paper.
	BellSky = [[
#include "engine/look"
#pragma parameter float dawn = 0.0
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 way = -i.View;
	float up = way.y;
	vec3 sky = mix(vec3(0.98, 0.50, 0.33), vec3(0.62, 0.26, 0.38), smoothstep(0.0, 0.16, up));
	sky = mix(sky, vec3(0.13, 0.13, 0.34), smoothstep(0.10, 0.42, up));
	sky = mix(sky, vec3(0.04, 0.06, 0.20), smoothstep(0.4, 0.9, up));
	vec3 clear = mix(vec3(1.0, 0.62, 0.30), vec3(0.13, 0.40, 0.62), smoothstep(0.0, 0.34, up));
	sky = mix(sky, clear, dawn);
	vec3 sun = normalize(vec3(-0.42, 0.10 + dawn * 0.06, -1.0));
	float near = dot(way, sun);
	sky += vec3(1.0, 0.45, 0.2) * pow(max(near, 0.0), 12.0) * 0.35;
	sky = mix(sky, vec3(2.6, 1.7, 0.9), smoothstep(0.9965, 0.9970, near));
	vec2 roof = way.xz / max(up + 0.07, 0.02);
	float cloud = LookFbm(vec3(roof * vec2(0.20, 0.75) + vec2(i.Time * 0.004, 0.0), 1.5));
	float lower = LookFbm(vec3(roof * vec2(0.20, 0.75) + vec2(i.Time * 0.004, -0.14), 1.5));
	float body = smoothstep(0.535, 0.545, cloud) * smoothstep(0.02, 0.07, up);
	vec3 paper = mix(vec3(0.36, 0.16, 0.34), vec3(1.0, 0.56, 0.40), step(lower, 0.545));
	sky = mix(sky, mix(paper, vec3(1.0, 0.82, 0.66), dawn), body * 0.85);
	LookUnlit(o, sky);
}
]],
	-- The ink: lines where depth or surface breaks. Drawn before smoke and light, which cover it.
	BellInk = [[
vec4 Pass(PassInput i) {
	// Ink, as wide as the picture is high, gone in the distance.
	float wide = max(lighting.Target.y / 900.0, 0.75);
	vec2 a = vec2(i.Texel.x, 0.0) * wide, b = vec2(0.0, i.Texel.y) * wide;
	float here = i.Depth, l = Depth(i.UV - a), r = Depth(i.UV + a), u = Depth(i.UV - b), d = Depth(i.UV + b);
	float bend = abs(l + r - 2.0 * here) + abs(u + d - 2.0 * here);
	float line = smoothstep(0.012, 0.03, bend / max(here, 0.1));
	float fold = 2.0 - dot(Normal(i.UV - a), Normal(i.UV + a)) - dot(Normal(i.UV - b), Normal(i.UV + b));
	line = max(line, smoothstep(0.55, 0.9, fold) * 0.7) * (1.0 - smoothstep(45.0, 220.0, here));
	return vec4(0.022, 0.010, 0.035, line * 0.9);
}
]],
	-- The screen: rushing strokes, and the frames of a blow in two colours.
	BellScreen = [[
#pragma parameter float rush = 0.0
#pragma parameter vec3 heart = 0.5, 0.5, 0.0
#pragma parameter float blow = 0.0
#pragma parameter float flash = 0.0
#pragma parameter float dark = 0.0
#pragma parameter float warp = 0.0
float Hash(float n) { return fract(sin(n * 127.1) * 43758.5453); }
vec4 Pass(PassInput i) {
	vec2 uv = i.UV;
	float shape = lighting.Target.x * lighting.Target.w;
	vec2 off = (uv - heart.xy) * vec2(shape, 1.0);
	float far = length(off);
	vec3 colour = Colour(uv).rgb;
	if (warp > 0.0) {
		vec3 sum = colour;
		for (int k = 1; k < 7; ++k) sum += Colour(mix(uv, heart.xy, warp * 0.02 * float(k) * smoothstep(0.1, 0.7, far))).rgb;
		colour = sum / 7.0;
	}
	// Strokes that rush in from the edge, new ones twelve times a second.
	float beat = floor(i.Time * 12.0);
	float turn = (atan(off.y, off.x) / 6.28318 + 0.5) * 150.0;
	float stroke = Hash(floor(turn) + beat * 17.0);
	float blade = 1.0 - abs(fract(turn) - 0.5) * 2.0;
	float start = mix(0.95, 0.36, rush) + stroke * 0.5;
	float drawn = step(0.45, stroke) * smoothstep(0.0, 0.5, blade - 0.25) * smoothstep(start, start + 0.25, far) * step(0.01, rush);
	colour = mix(colour, vec3(1.25, 1.15, 1.05), drawn * 0.85 * min(rush * 2.0, 1.0));
	if (blow != 0.0) {
		float light = dot(colour, vec3(0.3, 0.55, 0.15));
		float cut = smoothstep(0.20, 0.23, light + drawn);
		float burst = step(0.62, Hash(floor(turn * 0.6) + beat * 5.0)) * step(0.22 + 0.3 * Hash(floor(turn * 0.6) + 3.0), far);
		cut = abs(cut - burst * 0.9);
		if (blow < 0.0) cut = 1.0 - cut;
		colour = mix(vec3(0.02, 0.01, 0.05), vec3(1.5, 1.32, 1.05), cut);
	}
	else {
		// The tone map takes colour away: this gives it back, and firms up the shade.
		float grey = dot(colour, vec3(0.2126, 0.7152, 0.0722));
		colour = max(mix(vec3(grey), colour, mix(1.5, 1.0, smoothstep(0.6, 1.6, grey))), 0.0) * mix(0.62, 1.0, smoothstep(0.02, 0.55, grey));
	}
	colour = mix(colour, vec3(1.8, 1.55, 1.25), flash);
	colour *= 1.0 - 0.45 * smoothstep(0.55, 1.1, length((uv - 0.5) * vec2(shape, 1.0))) * (blow == 0.0 ? 1.0 : 0.0);
	return vec4(colour * (1.0 - dark), 1.0);
}
]],
}

for name, source in SHADERS do
	local held = Instance.new("ShaderScript")
	held.Name = name
	held.Source = source
	held.Parent = ReplicatedStorage
end

local function Look(shader: string, values: { [string]: any }?): Material
	local material = Instance.new("Material")
	material.Name = shader
	material.Shader = shader
	material.Parent = ReplicatedStorage
	for name, value in values or {} :: { [string]: any } do
		material:SetMaterialParameter(name, value)
	end
	return material
end

local PAINT, FLESH = Look("BellPaint"), Look("BellPaint", { rim = 0 })
local SHINY, CLAY = Look("BellPaint", { gloss = 1 }), Look("BellClay")
local GLOW, FURNACE, WAVE = Look("BellGlow"), Look("BellGlow"), Look("BellWave")
local GLASS, SALT, SKY = Look("BellGlass"), Look("BellSalt"), Look("BellSky")

local function Pass(shader: string, stage: Enum_PassStage): RenderPass
	local pass = Instance.new("RenderPass")
	pass.Name = shader
	pass.Shader = shader
	pass.Stage = stage
	pass.Parent = Lighting
	return pass
end
Pass("BellInk", Enum.PassStage.Lighting)
local screen = Pass("BellScreen", Enum.PassStage.Transparent)

local bloom = Instance.new("BloomEffect")
bloom.Intensity = 0.35
bloom.Threshold = 1.4
bloom.Radius = 20
bloom.Parent = Lighting

-- ---- parts --------------------------------------------------------------------------------------------------------

local world = Instance.new("Folder")
world.Name = "Bellbreaker"
world.Parent = workspace

local function New(mesh: string, colour: Color3, look: Material, size: Vector3, at: CFrame?): MeshPart
	local part = Instance.new("MeshPart")
	part.MeshId = mesh
	part.Anchored = true
	part.CanCollide = false
	part.CanQuery = false
	part.CanTouch = false
	part.AutoLodEnabled = false
	part.Color = colour
	part.MaterialInstance = look
	part.Size = size
	part.CFrame = at or CFrame.new(0, -50, 0)
	part.Parent = world
	return part
end

-- Lays a part between two places; its thickness stays.
local function Span(part: BasePart, a: Vector3, b: Vector3, more: number?, hint: Vector3?)
	local size = part.Size
	part.Size = V(size.X, math.max((b - a).Magnitude + (more or 0), 0.01), size.Z)
	part.CFrame = Along(a, b, hint)
end

-- ---- the flat -----------------------------------------------------------------------------------------------------

local sky = New(MESH.Sky, Color3.new(1, 1, 1), SKY, Vector3.one * 940, CFrame.new())
sky.CastShadow = false
-- The camera sees 500 metres: sky and hills stand inside of that.
New("engine.Cube", Color3.new(1, 1, 1), SALT, V(900, 1, 900), CFrame.new(0, -0.5, 0)).CastShadow = false

local STONE, BRONZE, BRASS = RGB(150, 128, 134), RGB(104, 140, 122), RGB(226, 158, 66)
type Tower = { Parts: { { Part: MeshPart, Off: CFrame } }, Home: CFrame, Bell: MeshPart, Arm: MeshPart }
local towers: { Tower } = {}

-- A frame of two pillars and a lintel with a bell in it, `tall` metres high.
local function MakeTower(home: CFrame, tall: number): Tower
	local made: Tower = { Parts = {}, Home = home, Bell = nil :: any, Arm = nil :: any }
	local function Put(mesh: string, colour: Color3, size: Vector3, off: CFrame, look: Material?): MeshPart
		local part = New(mesh, colour, look or PAINT, size * tall / 12, home)
		local placed = CFrame.new(off.Position * tall / 12) * off.Rotation
		table.insert(made.Parts, { Part = part, Off = placed })
		part.CFrame = home * placed
		return part
	end
	for side = -1, 1, 2 do
		Put(MESH.Pillar, STONE, V(2, 10.4, 2), CFrame.new(side * 2.5, 5.2, 0))
	end
	Put("engine.Cube", STONE, V(8, 1.1, 2), CFrame.new(0, 10.8, 0))
	Put("engine.Cube", RGB(122, 100, 112), V(6.2, 0.8, 1.6), CFrame.new(0, 11.7, 0))
	made.Arm = Put(MESH.Bean, RGB(70, 48, 50), V(0.3, 1.4, 0.3), CFrame.new(0, 9.7, 0))
	made.Bell = Put(MESH.Bell, BRONZE, V(2.3, 2.3, 2.3), CFrame.new(0, 8.1, 0), SHINY)
	table.insert(towers, made)
	return made
end

local TORN = MakeTower(CFrame.new(11, 0, -20) * CFrame.Angles(0, 0.5, 0.04), 12)
for _, at in {
	{ -19, -16, 0.4, 13 }, { -31, -52, -0.3, 15 }, { 30, -50, 0.2, 14 }, { 24, 12, 1.2, 12 }, { -25, 20, -0.9, 13 },
	{ -62, -95, 0.5, 18 }, { 58, -110, -0.4, 19 }, { 8, 42, 0.1, 13 }, { -9, -150, 0.3, 20 }, { 95, -60, 0.9, 17 },
} do
	MakeTower(CFrame.new(at[1], 0, at[2]) * CFrame.Angles(0, at[3], math.noise(at[1], 1.5) * 0.16), at[4])
end
-- Hills at the edge of the world.
for index = 1, 26 do
	local turn = index / 26 * 2 * math.pi
	local tall = 26 + 30 * (math.noise(index * 1.37, 2.2) + 0.5)
	New(MESH.Lump, RGB(142, 92, 116), PAINT, V(130, tall * 1.5, 70), CFrame.new(math.cos(turn) * 380, -4, math.sin(turn) * 380) * CFrame.Angles(0, -turn + math.pi / 2, 0)).CastShadow = false
end
-- The bell that fell long ago, which she sits on.
New(MESH.Bell, BRONZE, SHINY, V(1.5, 1.4, 1.5), CFrame.new(0.05, 0.36, 0.75) * CFrame.Angles(0.25, 0, math.pi / 2 - 0.12))

-- ---- Ione ---------------------------------------------------------------------------------------------------------

local SKIN, HAIR, COAT = RGB(142, 88, 62), RGB(206, 84, 38), RGB(232, 172, 44)
local SCARF, DARK, WRAP = RGB(28, 132, 138), RGB(52, 42, 66), RGB(232, 216, 196)

local ione = {
	Chest = New(MESH.Chest, COAT, PAINT, V(0.46, 0.50, 0.32)),
	Skirt = New(MESH.Coat, COAT, PAINT, V(0.66, 0.48, 0.58)),
	Belt = New(MESH.Bean, DARK, PAINT, V(0.37, 0.09, 0.31)),
	Scarf = New(MESH.Bean, SCARF, PAINT, V(0.31, 0.14, 0.30)),
	Neck = New(MESH.Bean, SKIN, PAINT, V(0.12, 0.2, 0.12)),
	Upper = {} :: { MeshPart }, Lower = {} :: { MeshPart }, Hand = {} :: { MeshPart },
	Thigh = {} :: { MeshPart }, Shin = {} :: { MeshPart }, Boot = {} :: { MeshPart },
	Shaft = New(MESH.Bean, RGB(120, 76, 48), PAINT, V(0.055, 1.75, 0.055)),
	Maul = New(MESH.Bell, BRASS, SHINY, V(0.52, 0.56, 0.52)),
	Back = New(MESH.Bell, BRASS, SHINY, V(0.40, 0.36, 0.40)),
	Collar = New(MESH.Bean, DARK, PAINT, V(0.24, 0.22, 0.24)),
}
for side = 1, 2 do
	ione.Upper[side] = New(MESH.Limb, COAT, PAINT, V(0.17, 0.3, 0.17))
	ione.Lower[side] = New(MESH.Limb, WRAP, PAINT, V(0.115, 0.27, 0.115))
	ione.Hand[side] = New(MESH.Bean, SKIN, PAINT, V(0.10, 0.12, 0.11))
	ione.Thigh[side] = New(MESH.Limb, DARK, PAINT, V(0.20, 0.44, 0.20))
	ione.Shin[side] = New(MESH.Limb, DARK, PAINT, V(0.16, 0.43, 0.16))
	ione.Boot[side] = New(MESH.Bean, RGB(110, 58, 44), PAINT, V(0.155, 0.15, 0.30))
end

-- What sits on her head, in the head's own space: its middle is the origin and she looks along -Z.
local face: { { Part: MeshPart, Off: CFrame, Lid: number?, Size: Vector3 } } = {}
local function OnHead(mesh: string, colour: Color3, size: Vector3, off: CFrame, lid: number?, look: Material?)
	table.insert(face, { Part = New(mesh, colour, look or PAINT, size), Off = off, Lid = lid, Size = size })
end
OnHead(MESH.Ball, SKIN, V(0.27, 0.31, 0.28), CFrame.new(), nil, FLESH)
OnHead(MESH.Ball, SKIN, V(0.205, 0.19, 0.20), CFrame.new(0, -0.080, -0.028), nil, FLESH)
OnHead(MESH.Cone, SKIN, V(0.032, 0.05, 0.04), CFrame.new(0, -0.030, -0.143) * CFrame.Angles(-0.5, 0, 0), nil, FLESH)
OnHead(MESH.Ball, HAIR, V(0.315, 0.31, 0.31), CFrame.new(0, 0.045, 0.028))
for side = -1, 1, 2 do
	local turn = CFrame.Angles(0, -side * 0.38, 0)
	OnHead(MESH.Ball, RGB(250, 244, 236), V(0.064, 0.064, 0.02), CFrame.new(side * 0.056, 0.006, -0.1265) * turn, 1)
	OnHead(MESH.Ball, RGB(20, 104, 104), V(0.040, 0.052, 0.014), CFrame.new(side * 0.053, 0.004, -0.1345) * turn, 1)
	OnHead(MESH.Ball, RGB(14, 12, 24), V(0.020, 0.032, 0.010), CFrame.new(side * 0.052, 0.004, -0.1390) * turn, 1)
	OnHead(MESH.Ball, RGB(255, 255, 255), V(0.012, 0.013, 0.008), CFrame.new(side * 0.052 + 0.009, 0.016, -0.1425) * turn, 1, GLOW)
	OnHead(MESH.Bean, RGB(60, 24, 24), V(0.074, 0.011, 0.016), CFrame.new(side * 0.058, 0.040, -0.1300) * turn * CFrame.Angles(0, 0, side * 0.08))
	OnHead(MESH.Bean, RGB(132, 48, 24), V(0.080, 0.017, 0.018), CFrame.new(side * 0.060, 0.068, -0.1290) * turn * CFrame.Angles(0, 0, side * 0.24))
	OnHead(MESH.Ball, SKIN, V(0.04, 0.075, 0.05), CFrame.new(side * 0.138, -0.01, 0.01))
	OnHead(MESH.Ball, BRASS, V(0.024, 0.03, 0.024), CFrame.new(side * 0.146, -0.058, 0.0), nil, SHINY)
	-- Locks before the ears.
	OnHead(MESH.Cone, HAIR, V(0.06, 0.22, 0.07), CFrame.new(side * 0.132, -0.03, -0.055) * CFrame.Angles(math.pi, 0, side * 0.12))
end
OnHead(MESH.Bean, RGB(96, 36, 34), V(0.055, 0.008, 0.012), CFrame.new(0.004, -0.098, -0.1235) * CFrame.Angles(0, 0, 0.07))
-- The fringe is swept to one side.
for index = 1, 6 do
	local x = -0.125 + index * 0.036
	OnHead(MESH.Cone, HAIR, V(0.085, 0.15 + 0.03 * math.sin(index * 2.1), 0.06), CFrame.new(x, 0.108, -0.118 + 2.2 * x * x) * CFrame.Angles(math.pi - 0.35, 0, -0.55 + index * 0.05))
end
for index = 1, 5 do
	OnHead(MESH.Cone, HAIR, V(0.08, 0.17, 0.08), CFrame.new(-0.11 + index * 0.037, 0.17, 0.05) * CFrame.Angles(0.9 - index * 0.08, 0, 0.5 - index * 0.17))
end

-- Hanging things: beads on a string that follow where they are tied. Each step moves them by what the film moved.
type Chain = { Parts: { BasePart }, At: { Vector3 }, Was: { Vector3 }, Long: number, Drag: number, Lift: number }
local function MakeChain(count: number, long: number, drag: number, lift: number, make: (number) -> BasePart): Chain
	local chain: Chain = { Parts = {}, At = {}, Was = {}, Long = long, Drag = drag, Lift = lift }
	for index = 1, count do
		chain.Parts[index] = make(index)
	end
	return chain
end
local braid = MakeChain(9, 0.095, 0.06, 0, function(index)
	local last = index == 9
	return New(if last then MESH.Cone else MESH.Bean, HAIR, PAINT, V(1, 1, 1) * (if last then 0.1 else 0.125 - index * 0.005))
end)
local tails = { MakeChain(8, 0.13, 0.10, 3.5, function()
	return New(MESH.Bean, SCARF, PAINT, V(0.13, 0.15, 0.03))
end), MakeChain(6, 0.13, 0.11, 2.5, function()
	return New(MESH.Bean, SCARF, PAINT, V(0.11, 0.15, 0.03))
end) }

local function Hang(chain: Chain, tie: Vector3, behind: Vector3, t: number, passed: number)
	local at, was = chain.At, chain.Was
	if #at == 0 or passed <= 0 or passed > 0.2 or (at[1] - tie).Magnitude > 3 then
		for index = 1, #chain.Parts do
			at[index] = tie + (behind * 0.5 - Vector3.yAxis).Unit * chain.Long * index
			was[index] = at[index]
		end
	else
		local steps = math.max(math.ceil(passed * 120), 1)
		local step = passed / steps
		for _ = 1, steps do
			local before = tie
			for index = 1, #at do
				local speed = (at[index] - was[index]) * (1 - chain.Drag)
				local wind = V(2.2 + math.sin(t * 5 + index * 0.7), chain.Lift + math.sin(t * 7 - index) * 1.6, 1.4)
				was[index] = at[index]
				at[index] += speed + (V(0, -9, 0) + wind) * step * step
				local off = at[index] - before
				at[index] = before + off.Unit * chain.Long
				if at[index].Y < 0.05 then
					at[index] = V(at[index].X, 0.05, at[index].Z)
				end
				before = at[index]
			end
		end
	end
	local before = tie
	for index, part in chain.Parts do
		local middle = Along(before, at[index])
		part.CFrame = if index == #chain.Parts and chain == braid then middle * CFrame.Angles(math.pi, 0, 0) else middle
		before = at[index]
	end
end

-- A pose in her own space: the origin is the ground below her, she looks along -Z. `Grip` is where the right hand holds
-- the hammer and `Way` where its head points; the left hand holds further up unless `Left` says where it is.
type Pose = { Hip: Vector3, Tilt: Vector3, FootL: Vector3, FootR: Vector3, Grip: Vector3, Way: Vector3, Left: Vector3?, Head: Vector3, Up: number? }
local POSES: { [string]: Pose } = {
	Sit = { Hip = V(0, 0.98, 0.45), Tilt = V(-0.25, 0, 0), FootL = V(-0.2, 0, -0.15), FootR = V(0.2, 0, -0.05), Grip = V(0.32, 0.95, -0.02), Way = V(0.25, -1, -0.35), Left = V(-0.18, 0.98, 0.05), Head = V(-0.25, 0, 0) },
	Stand = { Hip = V(0, 0.90, 0), Tilt = V(0, 0.1, 0), FootL = V(-0.17, 0, -0.06), FootR = V(0.17, 0, 0.1), Grip = V(0.26, 1.12, -0.24), Way = V(0.12, 0.55, 0.9), Left = V(-0.33, 0.88, 0), Head = V(0.25, 0, 0) },
	Guard = { Hip = V(0, 0.66, 0), Tilt = V(0.12, 0, 0), FootL = V(-0.34, 0, -0.26), FootR = V(0.34, 0, 0.3), Grip = V(0.30, 1.52, -0.22), Way = V(-1, 0.05, 0), Head = V(0.4, 0, 0) },
	Press = { Hip = V(0, 0.50, 0.04), Tilt = V(0.02, 0, 0), FootL = V(-0.38, 0, -0.28), FootR = V(0.38, 0, 0.32), Grip = V(0.30, 1.28, -0.22), Way = V(-1, 0.02, 0), Head = V(0.3, 0, 0) },
	Heave = { Hip = V(0, 0.90, 0), Tilt = V(0.18, 0, 0), FootL = V(-0.3, 0, -0.26), FootR = V(0.3, 0, 0.26), Grip = V(0.32, 1.86, -0.2), Way = V(-0.9, 0.5, -0.2), Head = V(0.4, 0, 0) },
	Low = { Hip = V(0, 0.60, 0.1), Tilt = V(-0.55, -0.55, 0), FootL = V(-0.2, 0, -0.5), FootR = V(0.22, 0, 0.48), Grip = V(0.34, 0.82, 0.16), Way = V(0.35, 0.05, 1), Head = V(0.45, 0.5, 0) },
	Wind = { Hip = V(0, 0.86, 0), Tilt = V(0.2, -0.6, 0), FootL = V(-0.2, 0.2, -0.3), FootR = V(0.2, 0.1, 0.4), Grip = V(0.3, 1.5, 0.12), Way = V(0.3, 0.6, 1), Head = V(0, 0.5, 0) },
	Over = { Hip = V(0, 0.86, 0), Tilt = V(0.1, 0, 0), FootL = V(-0.2, 0.25, -0.2), FootR = V(0.2, 0.3, 0.4), Grip = V(0.1, 1.72, -0.2), Way = V(0, 1, 0.1), Head = V(0, 0, 0) },
	Strike = { Hip = V(0, 0.84, 0), Tilt = V(-0.5, 0.35, 0), FootL = V(-0.2, 0.15, 0.3), FootR = V(0.2, 0.3, 0.6), Grip = V(0.08, 1.14, -0.52), Way = V(-0.05, 0.25, -1), Head = V(0.3, -0.2, 0) },
	Side = { Hip = V(0, 0.84, 0), Tilt = V(-0.2, 0.75, 0.1), FootL = V(-0.3, 0.2, 0), FootR = V(0.3, 0.35, 0.4), Grip = V(-0.1, 1.2, -0.44), Way = V(-1, 0.1, -0.45), Head = V(0.1, -0.5, 0) },
	Spin = { Hip = V(0, 0.74, 0), Tilt = V(-0.1, 0, 0), FootL = V(-0.3, 0, -0.3), FootR = V(0.3, 0, 0.35), Grip = V(0.05, 1.22, -0.48), Way = V(0, 1, 0), Head = V(0.1, 0, 0) },
	Knock = { Hip = V(0, 0.90, 0), Tilt = V(-0.08, 0.3, 0), FootL = V(-0.15, 0, -0.12), FootR = V(0.16, 0, 0.1), Grip = V(0.26, 1.12, -0.22), Way = V(0.12, 0.55, 0.9), Left = V(-0.12, 1.25, -0.5), Head = V(0.1, 0, 0) },
}

-- { second, pose, x, y, z, yaw, ease }: where she is and how. Between two rows she moves smoothly; "hit" starts slowly
-- and arrives at full speed, "out" the other way round, "jump" holds the line between them up in an arc.
local ACTS: { { any } } = {
	{ 0, "Sit", 0, 0, 0, 0 }, { 8.9, "Sit", 0, 0, 0, 0 }, { 9.9, "Stand", 0, 0, -0.25, 0 }, { 13.2, "Stand", 0, 0, -0.25, 0 },
	{ 13.5, "Guard", 0, 0, -0.25, 0 }, { 13.7, "Guard", 0, 0, -0.25, 0 }, { 13.82, "Press", 0, -0.12, -0.25, 0, "out" }, { 15.1, "Press", 0, -0.12, -0.25, 0 },
	{ 15.35, "Heave", 0, 0, -0.25, 0, "hit" }, { 15.8, "Stand", 0, 0, -0.25, 0 }, { 17.5, "Low", 0, 0, 0, 0 },
	-- She runs at the thrown tower, and on it.
	{ 18.2, "Low", 0, 0, -3.2, 0, "hit" }, { 18.65, "Low", 0, 0, 0, 0, "jump" }, { 19.35, "Low", 0, 0, 0, 0 }, { 19.95, "Wind", 1, 10.2, -11.6, -0.3, "jump" },
	{ 20.2, "Side", 2.6, 9.4, -13.2, -0.5, "hit" }, { 20.45, "Wind", -1.5, 8.6, -12.2, 0.4 }, { 20.7, "Strike", -2.8, 7.4, -13.2, 0.5, "hit" },
	{ 20.9, "Over", 0, 9.0, -11.6, 0 }, { 21.1, "Strike", 1.9, 6.6, -12.8, -0.3, "hit" }, { 21.28, "Wind", 3.4, 7, -12.4, 0.4 }, { 21.45, "Side", 3.6, 8.8, -13.4, 0.3, "hit" },
	{ 21.6, "Wind", 0, 10.4, -12, 0 }, { 21.75, "Strike", -2.4, 9.4, -13.0, 0.4, "hit" }, { 21.87, "Wind", -3.4, 7.4, -12.2, 0.2 }, { 22, "Side", -3.2, 6.6, -13.4, 0.2, "hit" },
	{ 22.1, "Over", -2.8, 9.8, -12.4, 0.2 }, { 22.45, "Over", -3.0, 11, -12.6, 0.2, "out" }, { 22.65, "Strike", -3.4, 7.2, -13.4, 0.2, "hit" }, { 22.9, "Strike", -3.4, 7.1, -13.4, 0.2 },
	{ 23.7, "Low", 0, 0, -3.5, 0, "jump" }, { 24.6, "Stand", 0, 0, -3.5, 0 }, { 24.95, "Spin", 0, 0, -3.5, 0 }, { 27.3, "Spin", 0, 0, -3.2, 0 },
	{ 27.8, "Stand", 0, 0, -3.2, 0 }, { 28.15, "Over", 0, 0, -3.2, 0 }, { 28.32, "Side", 0, 0, -3.2, 0, "hit" }, { 29.1, "Stand", 0, 0, -3.2, 0 }, { 30.2, "Low", 0, 0, -3.2, 0 },
	{ 32.3, "Low", 0, -0.04, -3.1, 0 }, { 32.62, "Wind", 0, 5.2, -8, 0, "hit" }, { 32.9, "Strike", 0, 7.75, -11.5, 0, "hit" }, { 34.6, "Strike", 0, 7.75, -11.55, 0 },
	{ 35.6, "Low", 0, 0, -6.5, 0, "jump" }, { 36.8, "Stand", 0, 0, -6.5, 0 }, { 41, "Stand", 0, 0, -6.5, 0 }, { 43.2, "Stand", 0.5, 0, -9.6, 0 },
	{ 43.9, "Knock", 0.5, 0, -9.6, 0 }, { 44.1, "Knock", 0.5, 0, -9.66, 0, "hit" }, { 45.2, "Stand", 0.5, 0, -9.6, 0 }, { 48, "Stand", 0.5, 0, -9.6, 0.5 },
}

local EASES: { [string]: (number) -> number } = {
	hit = function(x)
		return x ^ 2.6
	end,
	out = function(x)
		return 1 - (1 - x) ^ 3
	end,
	jump = function(x)
		return x
	end,
}

-- The two rows round a second, and how far it is between them.
local function Between(rows: { { any } }, t: number): ({ any }, { any }, number)
	local after = #rows
	for index, row in rows do
		if row[1] > t then
			after = index
			break
		end
	end
	local a, b = rows[math.max(after - 1, 1)], rows[after]
	local x = if b[1] > a[1] then math.clamp((t - a[1]) / (b[1] - a[1]), 0, 1) else 1
	local ease = EASES[b[#b]]
	return a, b, if ease then ease(x) else x * x * (3 - 2 * x)
end

-- The thrown tower: torn out, lifted, and then along the flat at her, lying with its top ahead.
local function TowerAt(t: number): CFrame
	if t < 16.5 then
		return TORN.Home
	end
	local held = CFrame.new(5.6, 7.6, -18.4) * CFrame.Angles(1.1, 0.25, 0.2)
	if t < 17.9 then
		return TORN.Home:Lerp(held, Ramp(t, 16.5, 17.6))
	end
	local flies = t - 17.9
	local lying = CFrame.new(0, 2.5 - 0.25 * flies * flies, -19 + 8.2 * flies) * CFrame.Angles(math.pi / 2, 0, 0) * CFrame.Angles(0, flies * 0.12, 0)
	if flies < 2.9 then
		return held:Lerp(lying, Ramp(t, 17.9, 18.25))
	end
	-- It ploughs into the salt behind her.
	local slid = math.min(flies - 2.9, 1)
	return CFrame.new(0, 0.75, -19 + 8.2 * 2.9 + 5 * slid * (2 - slid)) * CFrame.Angles(math.pi / 2, 0, 0) * CFrame.Angles(0, 0.35 + slid * 0.5, 0)
end

local function Ione(t: number, passed: number): (CFrame, Vector3)
	local a, b, x = Between(ACTS, t)
	local p, q = POSES[a[2]], POSES[b[2]]
	local function Get(key: string): Vector3
		return (p :: any)[key]:Lerp((q :: any)[key], x)
	end
	local from, to = V(a[3], a[4], a[5]), V(b[3], b[4], b[5])
	-- On the tower her place is its upper side, and she runs towards its foot as it flies.
	local tower = TowerAt(t)
	local function OnTower(second: number): Vector3
		local run = math.clamp((second - 18.65) / 0.7, 0, 1)
		return (tower * CFrame.new(-2.5, Mix(11, 5.5, run), Mix(-1.0, -0.72, run))).Position
	end
	if b[1] == 18.65 then
		to = OnTower(t)
	elseif b[1] == 19.35 then
		from = OnTower(t)
		to = from
	elseif b[1] == 19.95 then
		from = (TowerAt(19.35) * CFrame.new(-2.5, 5.5, -0.72)).Position
	end
	local place = from:Lerp(to, x)
	if b[#b] == "jump" then
		place += V(0, 4 * x * (1 - x) * math.min(1.4, (to - from).Magnitude * 0.3), 0)
	end
	local root = CFrame.new(place) * CFrame.Angles(0, Mix(a[6], b[6], x), 0)

	local hip, tilt, head = Get("Hip"), Get("Tilt"), Get("Head")
	local footL, footR = Get("FootL"), Get("FootR")
	local grip, way = Get("Grip"), Get("Way")
	local free: Vector3? = nil
	local loose = Mix(if p.Left then 1 else 0, if q.Left then 1 else 0, x)
	if loose > 0 then
		free = (p.Left or q.Left :: Vector3):Lerp(q.Left or p.Left :: Vector3, x)
	end
	local breath = math.sin(t * 2.4) * 0.008
	hip += V(0, breath, 0)
	-- Running legs, by what the ground does below her.
	local running = (if t > 17.5 and t < 18.2 then Ramp(t, 17.5, 17.7) else 0) + (if t > 18.65 and t < 19.35 then 1 else 0)
	local walking = Ramp(t, 41, 41.3) * (1 - Ramp(t, 42.9, 43.2))
	local stride = running * 0.55 + walking * 0.26
	if stride > 0 then
		local phase = t * (if running > 0 then 19 else 8.5)
		footL = footL:Lerp(V(-0.1, math.max(math.cos(phase), 0) * stride * 0.5, math.sin(phase) * -stride), 1)
		footR = footR:Lerp(V(0.1, math.max(-math.cos(phase), 0) * stride * 0.5, math.sin(phase) * stride), 1)
		hip += V(0, math.abs(math.cos(phase)) * 0.05, 0)
	end
	-- The hammer whirls before her and winds the glass up.
	if t > 24.95 and t < 27.3 then
		local turn = (t - 24.95) * 17
		way = V(math.sin(turn), math.cos(turn), -0.12)
		grip = V(0.02, 1.2, -0.5)
	end
	-- The blows that she takes shake her.
	local shake = (if t > 13.7 and t < 15.1 then 1 else 0) * (0.012 + 0.03 * Fade(t, 13.7, 0.5))
	hip += V(math.noise(t * 31, 0.3) * shake, math.noise(t * 29, 1.7) * shake, 0)

	local body = root * CFrame.new(hip) * CFrame.Angles(0, tilt.Y, 0) * CFrame.Angles(tilt.X, 0, tilt.Z)
	ione.Skirt.CFrame = body * CFrame.new(0, -0.10, 0.01) * CFrame.Angles(-tilt.X * 0.5, 0, 0)
	ione.Belt.CFrame = body * CFrame.new(0, 0.13, 0)
	ione.Chest.CFrame = body * CFrame.new(0, 0.33, 0)
	ione.Scarf.CFrame = body * CFrame.new(0, 0.57, -0.01) * CFrame.Angles(-0.12, 0, 0)
	ione.Neck.CFrame = body * CFrame.new(0, 0.60, 0)
	local skull = body * CFrame.new(0, 0.80, -0.02) * CFrame.Angles(-tilt.X * 0.6, -tilt.Y * 0.7, 0) * CFrame.Angles(0, head.Y * 0.4, 0) * CFrame.Angles(head.X, 0, 0)
	local blink = if t % 3.1 < 0.12 and t > 8 then 0.12 else 1
	for _, piece in face do
		piece.Part.CFrame = skull * piece.Off
		if piece.Lid then
			piece.Part.Size = V(piece.Size.X, piece.Size.Y * blink, piece.Size.Z)
		end
	end

	-- Right hand on the hammer, and the hammer where the hand got to.
	local aim = root:VectorToWorldSpace(way).Unit
	local shoulder = body:PointToWorldSpace(V(0.21, 0.50, 0))
	local elbow, hand = Bend(shoulder, root:PointToWorldSpace(grip), 0.31, 0.30, root:VectorToWorldSpace(V(0.6, -0.8, 0.4)))
	Span(ione.Upper[1], shoulder, elbow, 0.06)
	Span(ione.Lower[1], elbow, hand, 0.04)
	ione.Hand[1].CFrame = Along(hand - aim * 0.05, hand + aim * 0.05)
	local butt, top = hand - aim * 0.42, hand + aim * 1.33
	Span(ione.Shaft, butt, top)
	-- The head lies across the shaft: a large bell to strike with, a small one behind it.
	local across = aim:Cross(root.RightVector)
	across = if across.Magnitude > 0.2 then across.Unit else root.LookVector
	if across:Dot(root.LookVector) < 0 and math.abs(aim.Y) > 0.3 then
		across = -across
	end
	ione.Collar.CFrame = Along(top - across * 0.1, top + across * 0.1)
	ione.Maul.CFrame = Along(top + across * 0.50, top + across * 0.02)
	ione.Back.CFrame = Along(top - across * 0.38, top - across * 0.06)
	local left = hand + aim * 0.46
	if free then
		left = left:Lerp(root:PointToWorldSpace(free), loose)
	end
	shoulder = body:PointToWorldSpace(V(-0.21, 0.50, 0))
	elbow, hand = Bend(shoulder, left, 0.31, 0.30, root:VectorToWorldSpace(V(-0.6, -0.8, 0.4)))
	Span(ione.Upper[2], shoulder, elbow, 0.06)
	Span(ione.Lower[2], elbow, hand, 0.04)
	ione.Hand[2].CFrame = Along(elbow, hand + (hand - elbow).Unit * 0.06) * CFrame.new(0, (hand - elbow).Magnitude / 2, 0)

	for index, foot in { footR, footL } do
		local side = if index == 1 then 1 else -1
		local joint = body:PointToWorldSpace(V(side * 0.105, 0, 0))
		local knee, ankle = Bend(joint, root:PointToWorldSpace(foot + V(0, 0.1, 0)), 0.45, 0.44, root:VectorToWorldSpace(V(side * 0.35, 0.1, -1)))
		Span(ione.Thigh[index], joint, knee, 0.1)
		Span(ione.Shin[index], knee, ankle, 0.08)
		ione.Boot[index].CFrame = CFrame.new(ankle) * root.Rotation * CFrame.Angles(0, -side * 0.15, 0) * CFrame.new(0, -0.03, -0.06)
	end

	local behind = -skull.LookVector
	Hang(braid, skull:PointToWorldSpace(V(0, 0.02, 0.17)), behind, t, passed)
	Hang(tails[1], body:PointToWorldSpace(V(0.07, 0.56, 0.15)), behind, t, passed)
	Hang(tails[2], body:PointToWorldSpace(V(-0.07, 0.56, 0.15)), behind, t, passed)
	return skull, top + across * 0.45
end

-- ---- the Kiln Warden ----------------------------------------------------------------------------------------------

local TERRA, FIRED, ASH = RGB(176, 84, 54), RGB(138, 60, 46), RGB(92, 62, 64)
local BURST = 38.4

-- Each part with the way it flies when the Warden breaks.
type Shard = { Part: MeshPart, Speed: Vector3, Spin: Vector3, From: CFrame, Arm: number? }
local shards: { Shard } = {}
local chance = Random.new(11)
local function Clay(mesh: string, colour: Color3, size: Vector3, arm: number?): MeshPart
	local part = New(mesh, colour, CLAY, size)
	local turn = chance:NextNumber(0, 2 * math.pi)
	table.insert(shards, {
		Part = part,
		Speed = V(math.cos(turn) * chance:NextNumber(4, 13), chance:NextNumber(3, 13), math.sin(turn) * chance:NextNumber(4, 11) - 4),
		Spin = V(chance:NextNumber(-3, 3), chance:NextNumber(-3, 3), chance:NextNumber(-3, 3)),
		From = CFrame.new(),
		Arm = arm,
	})
	return part
end

local warden = {
	Pelvis = Clay(MESH.Lump, FIRED, V(3.6, 2.2, 2.8)),
	Waist = Clay(MESH.Clay, TERRA, V(2.5, 2.2, 2.2)),
	Spine = Clay(MESH.Clay, FIRED, V(2.6, 4.4, 1.9)),
	Yoke = Clay(MESH.Lump, TERRA, V(6.6, 2.3, 3.2)),
	Head = Clay(MESH.Dome, TERRA, V(2.9, 3.0, 2.9)),
	Brow = Clay(MESH.Bean, FIRED, V(2.5, 0.5, 1.0)),
	Jaw = Clay(MESH.Lump, FIRED, V(2.6, 0.9, 1.6)),
	Mouth = New(MESH.Bean, RGB(255, 120, 36), FURNACE, V(1.5, 1.15, 0.7)),
	Teeth = {} :: { MeshPart },
	Stacks = {} :: { MeshPart },
	Ribs = {} :: { MeshPart },
	Shoulder = {} :: { MeshPart }, Upper = {} :: { MeshPart }, Elbow = {} :: { MeshPart }, Lower = {} :: { MeshPart }, Fist = {} :: { MeshPart }, Fingers = {} :: { { MeshPart } },
	Thigh = {} :: { MeshPart }, Knee = {} :: { MeshPart }, Shin = {} :: { MeshPart }, Foot = {} :: { MeshPart },
	Bell = New(MESH.Bell, BRASS, SHINY, V(2.1, 2.2, 2.1)),
}
for index = 1, 3 do
	warden.Teeth[index] = Clay(MESH.Bean, ASH, V(0.16, 1.2, 0.2))
	warden.Stacks[index] = Clay(MESH.Stack, ASH, V(1.1, 3, 1.1))
end
for index = 1, 18 do
	warden.Ribs[index] = Clay(MESH.Bean, if index % 2 == 0 then TERRA else FIRED, V(0.55, 1, 0.5))
end
for index = 1, 4 do
	local thick = if index <= 2 then 1 else 0.8
	warden.Shoulder[index] = Clay(MESH.Lump, FIRED, V(2.5, 2.3, 2.5) * thick, index)
	warden.Upper[index] = Clay(MESH.Clay, TERRA, V(1.5, 3, 1.5) * thick, index)
	warden.Elbow[index] = Clay(MESH.Lump, ASH, V(1.35, 1.35, 1.35) * thick, index)
	warden.Lower[index] = Clay(MESH.Clay, TERRA, V(1.9, 3, 1.9) * thick, index)
	warden.Fist[index] = Clay(MESH.Lump, FIRED, V(2.1, 1.9, 2.0) * thick, index)
	warden.Fingers[index] = {}
	for finger = 1, 4 do
		warden.Fingers[index][finger] = Clay(MESH.Bean, TERRA, V(0.5, 1.0, 0.62) * thick, index)
	end
end
for index = 1, 2 do
	warden.Thigh[index] = Clay(MESH.Clay, TERRA, V(1.9, 3, 1.9))
	warden.Knee[index] = Clay(MESH.Lump, ASH, V(1.7, 1.6, 1.7))
	warden.Shin[index] = Clay(MESH.Clay, TERRA, V(2.1, 3, 2.1))
	warden.Foot[index] = Clay(MESH.Lump, FIRED, V(2.3, 1.2, 3.2))
end

-- Its poses, in its own space: it looks along -Z and its right is +X. Hands are right and left above, right and left below.
type Hulk = { Hip: Vector3, Tilt: Vector3, Head: Vector3, Hands: { Vector3 }, Feet: { Vector3 } }
local HULKS: { [string]: Hulk } = {
	Walk = { Hip = V(0, 5.7, 0), Tilt = V(-0.16, 0, 0), Head = V(0, 0, 0), Hands = { V(4.9, 5, -1.6), V(-4.9, 5, -1.6), V(3.6, 4, -1.6), V(-3.6, 4, -1.6) }, Feet = { V(1.5, 0, 0), V(-1.5, 0, 0) } },
	Raise = { Hip = V(0, 5.9, 0), Tilt = V(0.22, 0, 0), Head = V(-0.35, 0, 0), Hands = { V(2.4, 16.4, -0.6), V(-2.4, 16.4, -0.6), V(4.8, 6.2, -2.6), V(-4.8, 6.2, -2.6) }, Feet = { V(1.8, 0, 1), V(-1.8, 0, -1.2) } },
	Slam = { Hip = V(0, 4.5, -0.6), Tilt = V(-0.78, 0, 0), Head = V(0.5, 0, 0), Hands = { V(1.0, 2.75, -6.9), V(-1.0, 2.75, -6.9), V(4.4, 2.6, -4.4), V(-4.4, 2.6, -4.4) }, Feet = { V(2, 0, 1.2), V(-2, 0, -1.6) } },
	Reel = { Hip = V(0, 5.4, 0.8), Tilt = V(0.42, 0.1, 0.06), Head = V(-0.4, 0, 0), Hands = { V(6.4, 12, 1), V(-6.2, 12.6, 1), V(5.6, 7.4, 1), V(-5.4, 7, 1) }, Feet = { V(1.7, 0, 1.8), V(-1.7, 0, -1) } },
	Grab = { Hip = V(0, 4.9, 0), Tilt = V(-0.35, 0.8, 0), Head = V(0.1, 0.3, 0), Hands = { V(-3, 6, -5), V(-9.5, 7.4, -2.4), V(2, 4, -4), V(-8.6, 4, -2.2) }, Feet = { V(1.8, 0, -0.6), V(-2, 0, 0.8) } },
	Hoist = { Hip = V(0, 5.7, 0), Tilt = V(0.25, 0.5, 0), Head = V(0, -0.3, 0), Hands = { V(-2.6, 13.4, 1), V(-6.6, 13, 1.6), V(3.4, 6, -3), V(-4.6, 9.4, -2) }, Feet = { V(1.8, 0, -1.4), V(-1.9, 0, 1.4) } },
	Throw = { Hip = V(0, 5.0, -1), Tilt = V(-0.5, -0.5, 0), Head = V(0.3, 0.3, 0), Hands = { V(1, 6, -8.4), V(-3, 6.4, -8), V(4.8, 5, 1), V(-4, 4, -4) }, Feet = { V(1.8, 0, 1.6), V(-1.9, 0, -2) } },
	Brawl = { Hip = V(0, 5.3, 0), Tilt = V(-0.15, 0, 0), Head = V(0.1, 0, 0), Hands = { V(3, 10, -5), V(-3, 10, -5), V(3, 7, -5), V(-3, 7, -5) }, Feet = { V(1.9, 0, 0.9), V(-1.9, 0, -0.9) } },
	Inhale = { Hip = V(0, 5.6, 0.5), Tilt = V(0.3, 0, 0), Head = V(0.35, 0, 0), Hands = { V(5.6, 8, 2.4), V(-5.6, 8, 2.4), V(4.6, 6, 1.6), V(-4.6, 6, 1.6) }, Feet = { V(1.9, 0, 1.4), V(-1.9, 0, -1.2) } },
	Breathe = { Hip = V(0, 4.8, -0.3), Tilt = V(-0.5, 0, 0), Head = V(-0.05, 0, 0), Hands = { V(5.2, 4.2, -2.4), V(-5.2, 4.2, -2.4), V(4.4, 3, -1), V(-4.4, 3, -1) }, Feet = { V(2.1, 0, 1.5), V(-2.1, 0, -1.5) } },
	Charge = { Hip = V(0, 5.6, 0), Tilt = V(0.1, 0, 0), Head = V(0.05, 0, 0), Hands = { V(6.6, 13.6, -0.5), V(-6.6, 13.6, -0.5), V(6.4, 7.6, -1.6), V(-6.4, 7.6, -1.6) }, Feet = { V(2, 0, 0.8), V(-2, 0, -0.8) } },
	Struck = { Hip = V(0, 5.6, 0.5), Tilt = V(0.18, 0, 0), Head = V(-0.25, 0, 0), Hands = { V(6.9, 10.6, -2), V(-6.9, 10.6, -2), V(6, 7, -2), V(-6, 7, -2) }, Feet = { V(2, 0, 1), V(-2, 0, -0.8) } },
	Empty = { Hip = V(0, 5.0, 0.3), Tilt = V(-0.1, 0, 0), Head = V(-0.55, 0, 0), Hands = { V(4.4, 4, -0.6), V(-4.4, 4, -0.6), V(3.4, 3.4, -0.6), V(-3.4, 3.4, -0.6) }, Feet = { V(2, 0, 1), V(-2, 0, -0.8) } },
}
local MARCH: { { any } } = {
	{ 0, "Walk", -95 }, { 11.6, "Walk", -8.6, "jump" }, { 12.2, "Walk", -7.6 }, { 13.3, "Raise", -7.4 }, { 13.7, "Slam", -7.2, "hit" }, { 15.1, "Slam", -7.2 },
	{ 15.5, "Reel", -9, "out" }, { 16.1, "Walk", -14 }, { 16.5, "Grab", -17.5 }, { 16.8, "Grab", -17.5 }, { 17.6, "Hoist", -17.5 }, { 17.72, "Hoist", -17.5 }, { 17.98, "Throw", -17, "hit" },
	{ 18.6, "Throw", -17 }, { 19.8, "Brawl", -17 }, { 22.55, "Brawl", -17.4 }, { 22.8, "Reel", -17.8, "out" }, { 23.8, "Brawl", -17.4 }, { 24.5, "Inhale", -17 }, { 24.85, "Breathe", -16.6, "hit" },
	{ 27.2, "Breathe", -16.6 }, { 28.1, "Brawl", -16.4 }, { 28.45, "Reel", -16.6, "out" }, { 29.4, "Brawl", -15.6 }, { 30.4, "Charge", -14.6 }, { 32.8, "Charge", -14.4 },
	{ 32.95, "Struck", -14.6, "out" }, { 35.5, "Struck", -14.6 }, { 37.4, "Empty", -14.6 }, { 48, "Empty", -14.6 },
}
-- When a fist meets the hammer in the flurry: the second, and which hand.
local CLASHES = { { 20.2, 2 }, { 20.7, 1 }, { 21.1, 4 }, { 21.45, 2 }, { 21.75, 1 }, { 22.0, 3 }, { 22.65, 3 } }
local LOST, LOST_AT = 3, 22.65

type Seen = { Mouth: CFrame, Chest: Vector3, Root: CFrame, Fists: { Vector3 }, Stacks: { Vector3 } }

-- Broken parts fly, fall and lie. `since` is the time from the break.
local function Fly(shard: Shard, since: number)
	local at = shard.From.Position
	local low = math.min(shard.Part.Size.X, shard.Part.Size.Y, shard.Part.Size.Z) * 0.32
	local lands = (shard.Speed.Y + math.sqrt(math.max(shard.Speed.Y ^ 2 + 2 * 14 * math.max(at.Y - low, 0), 0))) / 14
	local flown = math.min(since, lands)
	local slide = math.max(since - lands, 0)
	local along = flown + 0.25 * (1 - math.exp(-slide * 4))
	local place = V(at.X + shard.Speed.X * along, math.max(at.Y + shard.Speed.Y * flown - 7 * flown * flown, low), at.Z + shard.Speed.Z * along)
	local turn = shard.Spin * along
	shard.Part.CFrame = CFrame.new(place) * CFrame.Angles(turn.X, turn.Y, turn.Z) * shard.From.Rotation
end

local function Warden(t: number, aim: Vector3): Seen
	local a, b, x = Between(MARCH, t)
	local p, q = HULKS[a[2]], HULKS[b[2]]
	local z = Mix(a[3], b[3], x)
	local root = CFrame.new(0, 0, z) * CFrame.Angles(0, math.pi, 0)
	local hip, tilt, head = p.Hip:Lerp(q.Hip, x), p.Tilt:Lerp(q.Tilt, x), p.Head:Lerp(q.Head, x)
	local feet = { p.Feet[1]:Lerp(q.Feet[1], x), p.Feet[2]:Lerp(q.Feet[2], x) }
	local hands: { Vector3 } = {}
	for index = 1, 4 do
		hands[index] = p.Hands[index]:Lerp(q.Hands[index], x)
	end
	-- One step is 7.45 metres, a foot stands still while it carries.
	local walks = 1 - Ramp(t, 11.3, 12.2)
	if walks > 0 then
		local phase = t / 11.6 * 11.6
		for index = 1, 2 do
			local part = (phase / 2 + (index - 1) * 0.5) % 1
			local along = if part < 0.5 then Mix(-3.72, 3.72, part * 2) else Mix(3.72, -3.72, Ramp(part, 0.5, 1))
			local lift = if part < 0.5 then 0 else math.sin((part - 0.5) * 2 * math.pi) * 2.1
			feet[index] = feet[index]:Lerp(V(feet[index].X, lift, along), walks)
			hands[index] += V(0, 0, -along * 0.45) * walks
			hands[index + 2] += V(0, 0, along * 0.35) * walks
		end
		hip += V(math.sin(phase * math.pi) * 0.35, math.abs(math.cos(phase * math.pi)) * 0.35 - 0.3, 0) * walks
		tilt += V(0, 0, math.sin(phase * math.pi) * 0.05) * walks
	end
	-- In the flurry each hand goes for her and falls back.
	if t > 19.8 and t < 23 then
		for _, clash in CLASHES do
			local near = t - clash[1]
			local reach = if near < 0 then Ramp(near, -0.32, 0) else 1 - Ramp(near, 0.05, 0.4)
			if reach > 0 then
				hands[clash[2]] = hands[clash[2]]:Lerp(root:PointToObjectSpace(aim - V(0, 0, 1.15)), reach)
				tilt += V(0, (if clash[2] % 2 == 1 then 0.3 else -0.3) * reach, 0)
			end
		end
	end
	-- It trembles while it gathers its heat, and when its bell is rung.
	local tremble = 0.10 * Ramp(t, 30, 32) * (if t < 32.9 then 1 else 0) + 0.35 * Fade(t, 32.9, 2.4) + 0.12 * Ramp(t, 36.5, BURST)
	hip += V(math.noise(t * 23, 0.5), math.noise(t * 27, 3.5), 0) * tremble

	local body = root * CFrame.new(hip) * CFrame.Angles(0, tilt.Y, 0) * CFrame.Angles(tilt.X, 0, tilt.Z)
	warden.Pelvis.CFrame = body
	warden.Waist.CFrame = body * CFrame.new(0, 1.4, 0.3)
	warden.Spine.CFrame = body * CFrame.new(0, 3.3, 1.5)
	warden.Yoke.CFrame = body * CFrame.new(0, 5.3, 0.5)
	local neck = body * CFrame.new(0, 6.0, -0.5) * CFrame.Angles(-tilt.X * 0.5, 0, 0) * CFrame.Angles(0, head.Y, 0) * CFrame.Angles(head.X, 0, 0)
	warden.Head.CFrame = neck * CFrame.new(0, 1.5, 0)
	warden.Brow.CFrame = neck * CFrame.new(0, 1.95, -1.15) * CFrame.Angles(0.15, 0, 0)
	warden.Jaw.CFrame = neck * CFrame.new(0, 0.25, -0.75)
	local mouth = neck * CFrame.new(0, 1.15, -1.25)
	warden.Mouth.CFrame = mouth
	for index, tooth in warden.Teeth do
		tooth.CFrame = mouth * CFrame.new((index - 2) * 0.48, 0, -0.28)
	end
	local stacks: { Vector3 } = {}
	for index, stack in warden.Stacks do
		local off = CFrame.new((index - 2) * 1.7, 6.9 + (if index == 2 then 0.5 else 0), 1.5) * CFrame.Angles(0.35, 0, -(index - 2) * 0.3)
		stack.CFrame = body * off
		stacks[index] = (body * off * CFrame.new(0, 1.6, 0)).Position
	end
	-- Ribs bend round the bell: three a side, three pieces each.
	local rib = 0
	for side = -1, 1, 2 do
		for row = 0, 2 do
			local y = 2.5 + row * 0.95
			local wide = 1.75 + row * 0.25
			local points = { V(side * 0.8, y + 0.5, 1.5), V(side * wide, y + 0.3, 0.7), V(side * wide * 0.95, y, -0.8), V(side * 0.55, y - 0.25, -1.5) }
			for piece = 1, 3 do
				rib += 1
				Span(warden.Ribs[rib], body:PointToWorldSpace(points[piece]), body:PointToWorldSpace(points[piece + 1]), 0.35)
			end
		end
	end
	local fists: { Vector3 } = {}
	for index = 1, 4 do
		local side = if index % 2 == 1 then 1 else -1
		local upper = index <= 2
		local thick = if upper then 1 else 0.8
		local joint = body:PointToWorldSpace(if upper then V(side * 3.3, 5.1, 0.3) else V(side * 2.5, 3.0, 0.3))
		local elbow, hand = Bend(joint, root:PointToWorldSpace(hands[index]), 3.9 * (if upper then 1 else 0.92), 3.7 * (if upper then 1 else 0.92), root:VectorToWorldSpace(V(side, -0.5, 0.7)))
		warden.Shoulder[index].CFrame = CFrame.new(joint) * body.Rotation
		Span(warden.Upper[index], joint, elbow, 0.3)
		warden.Elbow[index].CFrame = CFrame.new(elbow) * body.Rotation
		Span(warden.Lower[index], hand, elbow, 0.2)
		local palm = Along(elbow, hand, body.RightVector)
		local fist = CFrame.new(hand) * palm.Rotation
		warden.Fist[index].CFrame = fist
		for finger = 1, 4 do
			warden.Fingers[index][finger].CFrame = fist * CFrame.new(V(0.62, 0.62, (finger - 2.5) * 0.5) * thick) * CFrame.Angles(0, math.pi / 2, 0.25)
		end
		fists[index] = hand
	end
	for index = 1, 2 do
		local side = if index == 1 then 1 else -1
		local joint = body:PointToWorldSpace(V(side * 1.2, -0.4, 0))
		local knee, ankle = Bend(joint, root:PointToWorldSpace(feet[index] + V(0, 1.0, 0)), 3.0, 2.8, root:VectorToWorldSpace(V(side * 0.3, 0, -1)))
		Span(warden.Thigh[index], joint, knee, 0.4)
		warden.Knee[index].CFrame = CFrame.new(knee) * root.Rotation
		Span(warden.Shin[index], ankle, knee, 0.4)
		warden.Foot[index].CFrame = CFrame.new(ankle) * root.Rotation * CFrame.new(0, -0.45, -0.6)
	end
	local chest = body:PointToWorldSpace(V(0, 3.3, -0.35))
	local swing = math.sin((t - 32.9) * 9) * 0.35 * Fade(t, 32.9, 4)
	warden.Bell.CFrame = CFrame.new(chest) * body.Rotation * CFrame.Angles(swing, 0, 0)
	return { Mouth = mouth, Chest = chest, Root = root, Fists = fists, Stacks = stacks }
end

-- ---- light, dust and waves ----------------------------------------------------------------------------------------

local function Picture(name: string, side: number, texel: (number, number) -> number): string
	local image = Instance.new("EditableImage")
	image.Name = name
	image.Parent = ReplicatedStorage
	assert(image:Resize(side, side), `{name} was refused`)
	local pixels = buffer.create(side * side * 4)
	for y = 0, side - 1 do
		for x = 0, side - 1 do
			local at = (y * side + x) * 4
			buffer.fill(pixels, at, 255, 3)
			buffer.writeu8(pixels, at + 3, math.clamp(texel((x + 0.5) / side * 2 - 1, (y + 0.5) / side * 2 - 1), 0, 1) * 255 // 1)
		end
	end
	assert(image:FromBuffer(pixels), `{name} was refused`)
	return image.ContentId
end
-- Drawn smoke: a heap of round lobes with a firm edge.
local PUFF = Picture("BellPuff", 96, function(u, v)
	local best = 0
	for lobe = 0, 6 do
		local turn = lobe * 0.9
		local far = if lobe == 0 then 0 else 0.44
		local reach = if lobe == 0 then 0.62 else 0.36 + 0.07 * math.sin(lobe * 2.3)
		best = math.max(best, (reach - math.sqrt((u - math.cos(turn) * far) ^ 2 + (v - math.sin(turn) * far) ^ 2)) * 14)
	end
	return best
end)
local SPOT = Picture("BellSpot", 64, function(u, v)
	return math.clamp(1 - math.sqrt(u * u + v * v), 0, 1) ^ 1.8
end)

local function Curve(...: number): NumberSequence
	local given, keys = { ... }, {}
	for index = 1, #given, 2 do
		table.insert(keys, NumberSequenceKeypoint.new(given[index], given[index + 1]))
	end
	return NumberSequence.new(keys)
end

-- A point that emitters hang from, moved to where they are wanted.
local function Mount(): Part
	local part = Instance.new("Part")
	part.Size = Vector3.one * 0.05
	part.Transparency = 1
	part.Anchored = true
	part.CanCollide = false
	part.CanQuery = false
	part.CastShadow = false
	part.Parent = world
	return part
end
local function Emitter(on: BasePart, values: { [string]: any }): ParticleEmitter
	local emitter = Instance.new("ParticleEmitter")
	emitter.Rate = 0
	emitter.LightInfluence = 0
	for key, value in values do
		(emitter :: any)[key] = value
	end
	emitter.Parent = on
	return emitter
end

local SALTY = ColorSequence.new(RGB(255, 226, 212), RGB(206, 150, 156))
local HOT = ColorSequence.new(RGB(255, 226, 150), RGB(255, 84, 20))
local AROUND = Vector2.new(180, 180)

-- Bursts need a spot of their own each, as one that moved takes its newest particles along.
type Spot = { At: Part, Dust: ParticleEmitter, Stones: ParticleEmitter, Sparks: ParticleEmitter, Pots: ParticleEmitter, Flash: ParticleEmitter, Lamp: PointLight, Lit: number }
local spots: { Spot } = {}
for index = 1, 8 do
	local at = Mount()
	local lamp = Instance.new("PointLight")
	lamp.Color = RGB(255, 176, 96)
	lamp.Range = 26
	lamp.Brightness = 0
	lamp.Parent = at
	spots[index] = {
		At = at,
		Lamp = lamp,
		Lit = -10,
		Dust = Emitter(at, { Texture = PUFF, Color = SALTY, Size = Curve(0, 0.5, 0.2, 1.7, 1, 2.9), Transparency = Curve(0, 0.05, 0.55, 0.25, 1, 1), Lifetime = NumberRange.new(0.8, 2.0), Speed = NumberRange.new(4, 15), SpreadAngle = Vector2.new(180, 26), EmissionDirection = Enum.NormalId.Front, Drag = 3, Rotation = NumberRange.new(0, 360), RotSpeed = NumberRange.new(-40, 40), Acceleration = V(0, 0.8, 0) }),
		Stones = Emitter(at, { Mesh = MESH.Stone, Color = ColorSequence.new(RGB(236, 210, 206)), LightInfluence = 1, MeshRoughness = 1, Size = Curve(0, 0.2, 0.85, 0.18, 1, 0), Lifetime = NumberRange.new(0.9, 2.1), Speed = NumberRange.new(6, 19), SpreadAngle = Vector2.new(50, 50), Acceleration = V(0, -18, 0), Rotation = NumberRange.new(0, 360), RotSpeed = NumberRange.new(-500, 500) }),
		Sparks = Emitter(at, { Texture = SPOT, Additive = true, Brightness = 3, Color = HOT, Size = Curve(0, 0.30, 1, 0.04), Squash = Curve(0, 1.8, 1, 0.8), Orientation = Enum.ParticleOrientation.VelocityParallel, Lifetime = NumberRange.new(0.25, 0.8), Speed = NumberRange.new(8, 30), SpreadAngle = AROUND, Drag = 2.5, Acceleration = V(0, -9, 0) }),
		Pots = Emitter(at, { Mesh = MESH.Stone, Color = ColorSequence.new(RGB(190, 92, 60), RGB(120, 54, 44)), LightInfluence = 1, MeshRoughness = 1, Size = Curve(0, 0.42, 0.85, 0.38, 1, 0), Lifetime = NumberRange.new(1.0, 2.4), Speed = NumberRange.new(5, 20), SpreadAngle = AROUND, Acceleration = V(0, -15, 0), Rotation = NumberRange.new(0, 360), RotSpeed = NumberRange.new(-400, 400) }),
		Flash = Emitter(at, { Texture = SPOT, Additive = true, Brightness = 4, Color = ColorSequence.new(RGB(255, 232, 180)), Size = Curve(0, 5, 1, 1), Transparency = Curve(0, 0, 1, 1), Lifetime = NumberRange.new(0.16), Speed = NumberRange.new(0) }),
	}
end
local nextSpot = 0
local function Burst(t: number, at: Vector3, counts: { [string]: number }, bright: number?)
	nextSpot = nextSpot % #spots + 1
	local spot = spots[nextSpot]
	spot.At.CFrame = CFrame.new(at)
	for name, count in counts do
		(spot :: any)[name]:Emit(count)
	end
	if bright then
		spot.Lit = t
		spot.Lamp.Brightness = bright
		spot.Lamp:SetAttribute("Top", bright)
	end
end

-- Smoke from the chimneys, fire in the breath, and salt that rises before the last blow.
local smokes: { { At: Part, Smoke: ParticleEmitter } } = {}
for index = 1, 3 do
	local at = Mount()
	smokes[index] = { At = at, Smoke = Emitter(at, { Texture = PUFF, Color = ColorSequence.new(RGB(96, 56, 74), RGB(58, 42, 70)), Rate = 9, Size = Curve(0, 0.5, 1, 3.6), Transparency = Curve(0, 0.1, 0.6, 0.4, 1, 1), Lifetime = NumberRange.new(1.6, 2.8), Speed = NumberRange.new(2.5, 4.5), SpreadAngle = Vector2.new(12, 12), Rotation = NumberRange.new(0, 360), RotSpeed = NumberRange.new(-30, 30), Acceleration = V(1.5, 0.6, 1) }) }
end
local breathAt = Mount()
local breath = Emitter(breathAt, { Texture = PUFF, Additive = true, Brightness = 1.6, Color = HOT, EmissionDirection = Enum.NormalId.Front, Size = Curve(0, 0.7, 1, 2.4), Transparency = Curve(0, 0.2, 1, 1), Lifetime = NumberRange.new(0.35, 0.6), Speed = NumberRange.new(20, 30), SpreadAngle = Vector2.new(7, 7), Rotation = NumberRange.new(0, 360) })
local risingAt = Mount()
risingAt.Size = V(22, 0.1, 22)
risingAt.CFrame = CFrame.new(0, 0.1, -7)
local rising = Emitter(risingAt, { Mesh = MESH.Stone, Color = ColorSequence.new(RGB(250, 228, 220)), LightInfluence = 1, MeshRoughness = 1, Size = Curve(0, 0, 0.1, 0.17, 0.9, 0.14, 1, 0), Lifetime = NumberRange.new(1.2, 2.4), Speed = NumberRange.new(0.6, 2.6), SpreadAngle = Vector2.new(6, 6), RotSpeed = NumberRange.new(-120, 120), Rotation = NumberRange.new(0, 360) })

-- Waves: a flat hoop on the ground or in the air, or a ball, each from its second.
type Wave = { Part: MeshPart, At: number, Long: number, Wide: number, Tall: number, Place: CFrame, Ball: boolean }
local waves: { Wave } = {}
local function AddWave(at: number, place: CFrame, wide: number, long: number, tall: number, colour: Color3, ball: boolean?)
	local part = New(if ball then MESH.Ball else MESH.Hoop, colour, WAVE, Vector3.one)
	part.CastShadow = false
	part.Transparency = 1
	table.insert(waves, { Part = part, At = at, Long = long, Wide = wide, Tall = tall, Place = place, Ball = ball == true })
end
local PALE, GOLD = RGB(255, 238, 220), RGB(255, 196, 96)
AddWave(13.7, CFrame.new(0, 0.3, -0.3), 46, 0.9, 0.7, PALE)
AddWave(13.72, CFrame.new(0, 2.2, -0.3), 14, 0.35, 0, PALE, true)
AddWave(15.3, CFrame.new(0, 2.6, -0.5), 22, 0.6, 0.4, GOLD)
for _, clash in CLASHES do
	AddWave(clash[1], CFrame.new(), 7, 0.3, 0.1, GOLD)
end
AddWave(28.32, CFrame.new(0, 1.1, -3.2), 30, 0.7, 0.5, RGB(150, 255, 232))
AddWave(32.34, CFrame.new(0, 0.2, -3.1), 26, 0.7, 0.5, PALE)
for index = 0, 6 do
	AddWave(33.45 + index * 0.34, CFrame.new(0, 9, -13), 190, 2.3, 1.6, GOLD)
end
AddWave(33.45, CFrame.new(0, 9, -13), 70, 1.1, 0, GOLD, true)
AddWave(BURST, CFrame.new(0, 7.5, -14.5), 60, 0.9, 0, PALE, true)
AddWave(44.12, CFrame.new(0, 1.2, -11.4), 16, 1.4, 0.08, GOLD)

-- Slabs of salt that a blow stands on end round it.
type Slab = { Part: MeshPart, At: number, Place: CFrame, Tall: number }
local slabs: { Slab } = {}
local function AddSlabs(at: number, middle: Vector3, radius: number, count: number)
	for index = 1, count do
		local turn = index / count * 2 * math.pi + chance:NextNumber(-0.15, 0.15)
		local far = radius * chance:NextNumber(0.8, 1.15)
		local tall = radius * chance:NextNumber(0.16, 0.34)
		local part = New(MESH.Stone, RGB(232, 210, 210), PAINT, V(tall * 1.3, tall, tall * 0.55))
		table.insert(slabs, { Part = part, At = at + far * 0.02, Tall = tall, Place = CFrame.new(middle + V(math.cos(turn) * far, 0, math.sin(turn) * far)) * CFrame.Angles(0, -turn + math.pi / 2, 0) * CFrame.Angles(-0.55, 0, chance:NextNumber(-0.3, 0.3)) })
	end
end
AddSlabs(13.72, V(0, 0, -0.3), 2.9, 13)
AddSlabs(13.76, V(0, 0, -0.3), 4.6, 15)
AddSlabs(32.32, V(0, 0, -3.1), 2.2, 12)

-- The glass: beads of the breath, wound into a coil round her, cooled, and broken.
local COIL = 96
local coil: { { Part: MeshPart, Speed: Vector3 } } = {}
local stream: { MeshPart } = {}
for index = 1, COIL do
	local turn = chance:NextNumber(0, 2 * math.pi)
	coil[index] = { Part = New(MESH.Bean, RGB(255, 255, 255), GLASS, V(0.3, 0.6, 0.3)), Speed = V(math.cos(turn), chance:NextNumber(0.1, 0.9), math.sin(turn)) * chance:NextNumber(7, 17) }
end
for index = 1, 14 do
	stream[index] = New(MESH.Bean, RGB(255, 112, 28), FURNACE, V(0.9, 1, 0.9))
	stream[index].CastShadow = false
end
local function CoilPoint(share: number, t: number): Vector3
	local turn = share * 5 * 2 * math.pi + math.min(t, 27.3) * 2.4
	local radius = 2.1 + 0.9 * math.sin(share * math.pi) + 0.12 * math.sin(share * 60)
	return V(math.cos(turn) * radius, 0.25 + share * 4.2, -3.2 + math.sin(turn) * radius)
end

local AWAY = CFrame.new(0, -60, 0)
local function Glass(t: number, mouth: CFrame)
	local flows = Ramp(t, 24.85, 25.05) * (1 - Ramp(t, 27.0, 27.25))
	local hit = V(0, 1.35, -4.2)
	for index, bead in stream do
		if flows > 0.01 then
			local share = (index - 1) / #stream
			local sag = math.sin(share * math.pi) * 0.6
			local one = mouth.Position:Lerp(hit, share * flows) - V(0, sag, 0)
			local two = mouth.Position:Lerp(hit, math.min(share + 1 / #stream, 1) * flows) - V(0, math.sin(math.min(share + 1 / #stream, 1) * math.pi) * 0.6, 0)
			local thick = (0.75 + 0.2 * math.sin(t * 40 + index * 1.9)) * flows * Mix(1.1, 0.7, share)
			bead.Size = V(thick, 1, thick)
			Span(bead, one, two, 0.5)
		else
			bead.CFrame = AWAY
		end
	end
	local wound = math.clamp((t - 25.1) / 2.1, 0, 1)
	for index, bead in coil do
		local share = (index - 1) / COIL
		if t < 25.1 or share > wound or t > 32 then
			bead.Part.CFrame = AWAY
			continue
		end
		local at, after = CoilPoint(share, t), CoilPoint(share + 1 / COIL, t)
		local thick = 0.26 + 0.1 * math.sin(index * 2.7)
		if t < 28.32 then
			bead.Part.Size = V(thick, 1, thick)
			Span(bead.Part, at, after, 0.25)
		else
			local since = t - 28.32
			local flown = (1 - math.exp(-since * 1.1)) / 1.1
			local place = at + bead.Speed * flown - V(0, 7 * since * since, 0)
			bead.Part.Size = V(thick * 0.8, thick * 2.6, thick * 0.35)
			bead.Part.CFrame = if place.Y < 0 then AWAY else CFrame.new(place) * CFrame.Angles(since * bead.Speed.X, since * bead.Speed.Z, index)
		end
	end
	GLASS:SetMaterialParameter("warm", 1 - Ramp(t, 27.1, 27.9))
end

-- ---- sound --------------------------------------------------------------------------------------------------------

local sounds: { [string]: Sound } = {}
local function Play(name: string, volume: number, speed: number?)
	local sound = sounds[name]
	if sound == nil then
		sound = Instance.new("Sound")
		sound.Name = name
		sound.SoundId = `demoassets/Bellbreaker/audio/{name}.wav`
		sound.Parent = game:GetService("SoundService")
		sounds[name] = sound
	end
	sound.Volume = volume
	sound.PlaybackSpeed = speed or 1
	sound.TimePosition = 0
	sound:Play()
end

-- ---- what happens when --------------------------------------------------------------------------------------------

local seen: Seen = nil :: any
local headOf, maulAt = CFrame.new(), ZERO

local EVENTS: { { any } } = {
	{ 0.05, function()
		Play("drone", 0.5)
	end },
	{ 13.7, function(t)
		Play("boom", 1)
		Play("clash", 0.8, 0.8)
		Burst(t, V(0, 0.4, -0.3), { Dust = 60, Stones = 60, Sparks = 40, Flash = 1 }, 14)
		Burst(t, V(0, 2.4, -0.5), { Sparks = 50 })
	end },
	{ 15.3, function(t)
		Play("clash", 0.9, 1.1)
		Burst(t, V(0, 2.6, -0.6), { Sparks = 70, Flash = 1, Pots = 10 }, 10)
	end },
	{ 16.75, function(t)
		Play("boom", 0.6, 1.3)
		Burst(t, V(11, 0.5, -20), { Dust = 40, Stones = 50 })
	end },
	{ 17.9, function()
		Play("whoosh", 0.9, 0.7)
	end },
	{ 18.65, function(t)
		Burst(t, maulAt, { Dust = 6 })
	end },
	{ 20.8, function(t)
		Play("boom", 0.5, 1.1)
		Burst(t, V(0, 0.4, 5), { Dust = 50, Stones = 40 })
	end },
	{ 23.68, function(t)
		Play("step", 0.5, 1.5)
		Burst(t, V(0, 0.2, -3.5), { Dust = 24 })
	end },
	{ 24.0, function()
		Play("roar", 0.9)
	end },
	{ 24.85, function()
		Play("fire", 0.9)
	end },
	{ 28.32, function(t)
		Play("shatter", 1)
		Play("clash", 0.6, 1.4)
		Burst(t, V(0, 1.4, -3.2), { Dust = 20, Flash = 1 }, 8)
	end },
	{ 29.6, function()
		Play("roar", 1, 0.8)
	end },
	{ 32.32, function(t)
		Play("boom", 0.8, 1.2)
		Play("whoosh", 1)
		Burst(t, V(0, 0.3, -3.1), { Dust = 60, Stones = 50 })
	end },
	{ 32.9, function(t)
		Play("clash", 1, 0.6)
		Burst(t, V(0, 8.9, -12.9), { Sparks = 120, Flash = 2 }, 20)
	end },
	{ 33.45, function()
		Play("bell", 1)
	end },
	{ BURST, function(t)
		Play("shatter", 0.9, 0.6)
		Play("boom", 1, 0.8)
		Burst(t, V(0, 8, -14.5), { Pots = 140, Sparks = 120, Flash = 3, Dust = 30 }, 22)
		Burst(t, V(0, 4, -14.5), { Pots = 110, Dust = 50 })
	end },
	{ 40.05, function(t)
		Play("bell", 0.5, 1.25)
		Burst(t, V(0, 0.2, -12.2), { Dust = 50, Stones = 16 })
	end },
	{ 44.1, function()
		Play("bell", 0.7, 1.5)
	end },
}
for index = 1, 11 do
	table.insert(EVENTS, { index + 0.02, function(t: number)
		local loud = math.clamp(index / 11, 0.1, 1)
		Play("step", loud)
		Burst(t, V(if index % 2 == 0 then 1.5 else -1.5, 0.3, -95 + t * 7.45 + 3.7), { Dust = 26, Stones = 10 })
	end })
end
for index, clash in CLASHES do
	table.insert(EVENTS, { clash[1], function(t: number)
		Play("clash", 0.8, 0.85 + index * 0.06)
		Burst(t, maulAt, if clash[1] == LOST_AT then { Sparks = 90, Pots = 90, Dust = 20, Flash = 2 } else { Sparks = 45, Pots = 12, Flash = 1 }, 12)
	end })
end
table.sort(EVENTS, function(a, b)
	return (a[1] :: number) < (b[1] :: number)
end)

-- ---- the camera ---------------------------------------------------------------------------------------------------

type View = { Eye: Vector3, Look: Vector3, Lens: number, Roll: number? }
-- { first second, what it sees }. A shot lasts until the next one; `x` runs from 0 to 1 over it.
local SHOTS: { { any } } = {
	{ 0, function(_, x): View
		return { Eye = V(2.9 - x * 0.5, 0.75, 4.6), Look = V(-0.6, 3.3, -30), Lens = 38 }
	end },
	{ 5, function(t): View
		local z = -95 + t * 7.45
		return { Eye = V(-6.5, 0.7, z + 13), Look = V(0.5, 4.6, z), Lens = 52, Roll = 0.07 }
	end },
	{ 8.5, function(_, x): View
		return { Eye = V(-0.75 + x * 0.1, 1.32 + 0.12 * x, -1.9), Look = V(0.06, Mix(1.40, 1.58, Ramp(x, 0.2, 0.7)), 0.05), Lens = 30 }
	end },
	{ 11, function(_, x): View
		return { Eye = V(2.3, 1.0, 3.5 - x * 0.35), Look = V(-0.5, 4.9, -7.5), Lens = 70 }
	end },
	{ 13.45, function(t): View
		return { Eye = V(-10.5, 1.3, 2.5), Look = V(0, 3.0, -2.6), Lens = 46 - 5 * Ramp(t, 13.7, 14.3), Roll = -0.05 }
	end },
	{ 14.45, function(_, x): View
		return { Eye = V(-1.5, 0.75, -2.35), Look = V(0, 1.35 + 0.2 * x, -0.2), Lens = 40 }
	end },
	{ 15.25, function(_, x): View
		return { Eye = V(8 + x, 2, 7), Look = V(0, 5.6, -7), Lens = 54, Roll = 0.06 }
	end },
	{ 16.35, function(_, x): View
		return { Eye = V(-4.5, 1.6, -3.5 + x), Look = V(4.5, 7.0, -18), Lens = 62 }
	end },
	{ 17.45, function(t): View
		return { Eye = V(2.1, 0.9, 2.2 - 2.2 * Ramp(t, 17.5, 18.3)), Look = V(0.2, 2.9, -13), Lens = 60, Roll = -0.04 }
	end },
	{ 18.45, function(t): View
		local z = TowerAt(t).Position.Z
		return { Eye = V(-8.6, 4.3, z + 12.5), Look = V(-2, 3.7, z + 7.4), Lens = 44, Roll = 0.08 }
	end },
	{ 19.35, function(_, x): View
		return { Eye = V(4.5, 3.2, 0.6), Look = V(0.3, Mix(5.5, 9.4, x), -11), Lens = 56, Roll = -0.06 }
	end },
	{ 20.1, function(_, x): View
		return { Eye = V(2.6 - x * 3.4, 10.2 - x, -6.4), Look = V(0.6 - x * 2.4, 9.3 - x, -14), Lens = 62, Roll = 0.08 }
	end },
	{ 20.95, function(_, x): View
		return { Eye = V(8.6, 8.4 + 1.6 * x, -9.6), Look = V(2.2, 7.8 + 1.2 * x, -12.6), Lens = 54, Roll = -0.1 }
	end },
	{ 21.58, function(_, x): View
		return { Eye = V(-7.6, 9.8 - 2 * x, -7.4), Look = V(-1.8, 9.2 - 1.8 * x, -12.8), Lens = 52, Roll = 0.1 }
	end },
	{ 22.25, function(_, x): View
		return { Eye = V(-10, 9.4, -7.2 - x * 0.6), Look = V(-2.8, 8.9, -13.6), Lens = 54, Roll = 0.05 }
	end },
	{ 23.3, function(_, x): View
		return { Eye = V(3.4, 1.1, 2.6 - x * 0.5), Look = V(-0.3, 5.2, -14), Lens = 54 }
	end },
	{ 24.8, function(_, x): View
		return { Eye = V(8.6, 2.7, -4.5 + 2 * x), Look = V(0.2, 3.6, -8), Lens = 56, Roll = -0.04 }
	end },
	{ 26, function(t, x): View
		local turn = 0.4 + x * 0.9
		return { Eye = V(math.sin(turn) * 7.4, 3.1, -3.2 + math.cos(turn) * 7.4), Look = V(0, 2.2 - 0.4 * Ramp(t, 27.2, 28), -3.6), Lens = 46 }
	end },
	{ 28.9, function(_, x): View
		return { Eye = V(-4.6, 0.8, 1.6), Look = V(0.4, 6.4, -14), Lens = 58 - 4 * x }
	end },
	{ 30.5, function(_, x): View
		return { Eye = V(-1.15 + 0.2 * x, 1.15, -5.1 + 0.15 * x), Look = V(0.02, 1.18, -3.3), Lens = 34 - 8 * x }
	end },
	{ 31.9, function(_, x): View
		return { Eye = V(9, 2.4, 0.5), Look = V(0, Mix(2.4, 6.5, Ramp(x, 0.3, 1)), -8.4), Lens = 58, Roll = -0.1 }
	end },
	{ 32.72, function(_, x): View
		return { Eye = V(4.6 - 0.3 * x, 8.3, -7.8), Look = V(0, 8.9, -12.9), Lens = 48, Roll = 0.12 }
	end },
	{ 33.42, function(_, x): View
		return { Eye = V(34, 19 + 3 * x, 30), Look = V(-4, 7, -18), Lens = 52 }
	end },
	{ 35.6, function(_, x): View
		return { Eye = V(-2.4, 1.1, -0.9), Look = V(0.6, 7.0 - x * 0.4, -14), Lens = 56 }
	end },
	{ 37.9, function(_, x): View
		return { Eye = V(-13, 2.0, 5 + x), Look = V(0, 6.4 - 2.2 * x, -13), Lens = 54 }
	end },
	{ 40.9, function(_, x): View
		return { Eye = V(3.5 - 0.4 * x, 1.5, -5.0), Look = V(0.1, 1.15, -10.2), Lens = 46 }
	end },
	{ 43.3, function(_, x): View
		return { Eye = V(3.1 - 0.2 * x, 1.5, -12.2), Look = V(0.3, 1.25, -10.4), Lens = 46 }
	end },
	{ 45.2, function(_, x): View
		return { Eye = V(5 + 3 * x, 1.6 + 3 * x, 2 + 7 * x), Look = V(-2, 2.6 + x, -16), Lens = 46 }
	end },
}
-- Shakes: second, how strong in metres at ten metres, how long.
local SHAKES = { { 13.7, 0.5, 0.9 }, { 15.3, 0.25, 0.5 }, { 16.75, 0.2, 0.6 }, { 20.8, 0.2, 0.5 }, { 22.65, 0.45, 0.7 }, { 24.85, 0.14, 2.6 }, { 28.32, 0.25, 0.5 }, { 30, 0.09, 4 }, { 32.32, 0.3, 0.5 }, { 32.9, 0.6, 0.6 }, { BURST, 0.5, 1.2 }, { 40.05, 0.2, 0.6 } }

local camera = Instance.new("Camera")
camera.Name = "BellCamera"
camera.Parent = workspace
workspace.CurrentCamera = camera
camera.CameraType = Enum.CameraType.Scriptable

-- An attribute of three numbers with spaces between.
local function Place(name: string): Vector3?
	local numbers: { number } = {}
	for word in string.gmatch(tostring(script:GetAttribute(name) or ""), "%-?[%d.]+") do
		table.insert(numbers, tonumber(word) or 0)
	end
	return if #numbers == 3 then V(numbers[1], numbers[2], numbers[3]) else nil
end
local ownEye, ownLook = Place("Eye"), Place("Look")

local function Shoot(t: number)
	local index = 1
	while SHOTS[index + 1] and SHOTS[index + 1][1] <= t do
		index += 1
	end
	local from, to = SHOTS[index][1], if SHOTS[index + 1] then SHOTS[index + 1][1] else LENGTH
	local view: View = SHOTS[index][2](t, (t - from) / (to - from))
	local eye, look = ownEye or view.Eye, ownLook or view.Look
	local sway = ZERO
	local far = (look - eye).Magnitude / 10
	local function Add(at: number, strong: number, long: number)
		local now = Fade(t, at, long) * strong * math.min(far, 2)
		sway += V(math.noise(t * 17, at, 0.5), math.noise(t * 19, at, 7.5), 0) * now * 1.6
	end
	for _, shake in SHAKES do
		Add(shake[1], shake[2], shake[3])
	end
	for _, clash in CLASHES do
		Add(clash[1], 0.3, 0.3)
	end
	if t < 12 then
		Add(math.floor(t) + 0.02, 0.03 + 0.1 * (t / 12) ^ 2, 0.5)
	end
	camera.CFrame = CFrame.lookAt(eye, look + sway) * CFrame.Angles(0, 0, view.Roll or 0)
	camera.FieldOfView = view.Lens
end

-- Where a place is in the picture: 0 to 1 from the left and from the top, its middle for a place behind the eye.
local function OnPicture(at: Vector3): Vector3
	local off = camera.CFrame:PointToObjectSpace(at)
	if off.Z > -0.1 then
		return V(0.5, 0.5, 0)
	end
	local size = camera.ViewportSize
	local high = -off.Z * math.tan(math.rad(camera.FieldOfView) / 2) * 2
	local wide = high * (if size.Y > 0 then size.X / size.Y else 16 / 9)
	return V(math.clamp(0.5 + off.X / wide, 0, 1), math.clamp(0.5 - off.Y / high, 0, 1), 0)
end

-- ---- words --------------------------------------------------------------------------------------------------------

local player = Players.LocalPlayer
local gui = Instance.new("ScreenGui")
gui.Name = "BellWords"
gui.ResetOnSpawn = false
gui.Parent = assert(assert(player, "no player"):WaitForChild("PlayerGui", 30), "no PlayerGui")
local bars: { Frame } = {}
for index = 1, 2 do
	local bar = Instance.new("Frame")
	bar.BackgroundColor3 = Color3.new(0, 0, 0)
	bar.BorderSizePixel = 0
	bar.Size = UDim2.fromScale(1, 0.075)
	bar.Position = UDim2.fromScale(0, if index == 1 then 0 else 0.925)
	bar.Parent = gui
	bars[index] = bar
end
local title = Instance.new("TextLabel")
title.BackgroundTransparency = 1
title.Text = "BELLBREAKER"
title.TextColor3 = RGB(255, 240, 224)
title.TextSize = 54
title.TextXAlignment = Enum.TextXAlignment.Left
title.Size = UDim2.fromScale(0.5, 0.085)
title.Position = UDim2.fromScale(0.06, 0.79)
title.Parent = gui

-- ---- the film -----------------------------------------------------------------------------------------------------

local last = -1

-- Shows second `t`. What happened since the last call happens now, unless the film jumped.
local function Show(t: number)
	local passed = t - last
	local jumped = last < 0 or passed < 0 or passed > 0.25
	headOf, maulAt = Ione(t, if jumped then 0 else passed)

	if t < BURST then
		seen = Warden(t, maulAt)
	elseif jumped or last < BURST then
		seen = Warden(BURST, maulAt)
		for _, shard in shards do
			shard.From = shard.Part.CFrame
		end
	end
	-- The arm she breaks off goes first.
	if t >= LOST_AT and t < BURST then
		local now = { Warden = seen }
		if jumped or last < LOST_AT then
			local hit = (Ione(LOST_AT, 0)) and maulAt
			Warden(LOST_AT, hit)
			for _, shard in shards do
				if shard.Arm == LOST then
					shard.From = shard.Part.CFrame
				end
			end
			headOf, maulAt = Ione(t, 0)
			now.Warden = Warden(t, maulAt)
		end
		seen = now.Warden
		for _, shard in shards do
			if shard.Arm == LOST then
				if shard.Part == warden.Shoulder[LOST] then
					continue
				end
				Fly(shard, t - LOST_AT)
			end
		end
	elseif t >= BURST then
		for _, shard in shards do
			if shard.Arm == LOST and shard.Part ~= warden.Shoulder[LOST] then
				shard.Part.CFrame = AWAY
			else
				Fly(shard, t - BURST)
			end
		end
		warden.Mouth.CFrame = AWAY
		-- The bell falls, bounces once, and stands.
		local since = t - BURST
		local high = math.max(seen.Chest.Y - 1.1 - 3.2 * since * since, 0)
		local bounce = if t > 40.05 then math.abs(math.sin((t - 40.05) * 5)) * 0.35 * Fade(t, 40.05, 0.9) else 0
		local rock = 0.16 * math.sin((t - 40.05) * 7) * Fade(t, 40.05, 1.6) + 0.05 * math.sin((t - 44.1) * 22) * Fade(t, 44.1, 1.4)
		warden.Bell.CFrame = CFrame.new(0, 1.1 + high + bounce, Mix(seen.Chest.Z, -11.5, Ramp(t, BURST, 40.05))) * CFrame.Angles(if t > 40.05 then rock else since * 0.15, 0, 0)
	end

	-- The torn tower, and the bells of all towers when the great one rings: nearer ones first.
	local torn = TowerAt(t)
	for _, tower in towers do
		local home = if tower == TORN then torn else tower.Home
		local far = (tower.Home.Position - V(0, 0, -13)).Magnitude
		local rings = 33.45 + far / 75
		local swing = 0.55 * math.sin((t - rings) * 5) * (if t > rings then math.exp(-(t - rings) * 0.28) else 0)
		swing += 0.04 * math.sin(t * 1.3 + far)
		for _, piece in tower.Parts do
			if piece.Part == tower.Bell or piece.Part == tower.Arm then
				local pivot = tower.Parts[3].Off.Position
				piece.Part.CFrame = home * CFrame.new(pivot) * CFrame.Angles(swing, 0, 0) * CFrame.new(piece.Off.Position - pivot)
			elseif tower == TORN then
				piece.Part.CFrame = home * piece.Off
			end
		end
	end

	Glass(t, seen.Mouth)

	for _, wave in waves do
		local share = (t - wave.At) / wave.Long
		if share < 0 or share >= 1 then
			wave.Part.Transparency = 1
			wave.Part.CFrame = AWAY
		else
			local wide = wave.Wide * (1 - (1 - share) ^ 2) + 0.2
			wave.Part.Size = V(wide, if wave.Ball then wide else wave.Tall * (1 - share) + 0.02, wide)
			if wave.Place == CFrame.identity then
				-- A clash's ring faces the eye, where the hammer is.
				wave.Part.CFrame = CFrame.lookAt(maulAt, camera.CFrame.Position) * CFrame.Angles(math.pi / 2, 0, 0)
			else
				wave.Part.CFrame = wave.Place
			end
			wave.Part.Transparency = Mix(0.25, 0.99, share ^ 1.5)
		end
	end
	for _, slab in slabs do
		local up = if t < slab.At then 0 else (1 - math.exp(-(t - slab.At) * 16)) * (1 - 0.45 * Ramp(t, slab.At + 1.2, slab.At + 3))
		slab.Part.CFrame = if up == 0 then AWAY else slab.Place * CFrame.new(0, slab.Tall * (up - 0.72), 0)
	end
	SALT:SetMaterialParameter("first", if t > 13.7 then V(0, -0.3, 9 * (1 - math.exp(-(t - 13.7) * 14))) else ZERO)
	SALT:SetMaterialParameter("second", if t > 32.32 then V(0, -3.1, 6 * (1 - math.exp(-(t - 32.32) * 14))) else ZERO)

	-- Its heat.
	local heat = 0.35 + 0.5 * Ramp(t, 24, 24.8) * (1 - Ramp(t, 27.2, 28.5)) + 0.9 * Ramp(t, 29.5, 32) * (if t < 32.9 then 1 else 0.3) + 1.1 * Ramp(t, 36.2, BURST)
	heat *= 1 - 0.95 * Ramp(t, BURST + 0.3, BURST + 2.5)
	CLAY:SetMaterialParameter("heat", heat * (1 + 0.15 * math.sin(t * 13)))
	CLAY:SetMaterialParameter("crack", 0.035 + 0.035 * Ramp(t, 13.7, 15.5) + 0.08 * Ramp(t, 20, 23) + 0.12 * Ramp(t, 29.5, 32) + 0.26 * Ramp(t, 33, BURST) * (1 - Ramp(t, BURST + 0.3, BURST + 1.8)) - 0.22 * Ramp(t, BURST + 0.3, BURST + 1.8))
	CLAY:SetMaterialParameter("pale", Ramp(t, 33.5, BURST) * (1 - Ramp(t, BURST, BURST + 1)))
	FURNACE:SetMaterialParameter("power", 1.2 + 1.6 * heat + 0.25 * math.sin(t * 17))

	-- What smokes and burns by itself.
	for index, smoke in smokes do
		smoke.At.CFrame = CFrame.new(seen.Stacks[index])
		smoke.Smoke.Rate = if t < BURST then 8 + 22 * heat else 0
	end
	breathAt.CFrame = CFrame.lookAt(seen.Mouth.Position, V(0, 1.4, -4))
	breath.Rate = if t > 24.85 and t < 27.1 then 130 else 0
	rising.Rate = if t > 30 and t < 32.3 then 170 else 0
	for _, spot in spots do
		local top = tonumber(spot.Lamp:GetAttribute("Top") :: any) or 0
		spot.Lamp.Brightness = top * Fade(t, spot.Lit, 0.4)
	end
	if not jumped then
		for _, event in EVENTS do
			if event[1] > last and event[1] <= t then
				event[2](t)
			end
		end
	end

	Shoot(t)

	-- Strokes, two-coloured frames, flashes and the dark at both ends.
	local heart = OnPicture(if t > 32 and t < 34 then V(0, 8.9, -12.9) else maulAt)
	local rush = 0.9 * Ramp(t, 17.6, 18.0) * (1 - Ramp(t, 19.9, 20.1)) + 0.75 * Ramp(t, 20.1, 20.3) * (1 - Ramp(t, 22.7, 23)) + 0.5 * Ramp(t, 30.6, 31.8) * (1 - Ramp(t, 31.85, 31.9)) + Ramp(t, 32.3, 32.4) * (1 - Ramp(t, 33.2, 33.4)) + 0.9 * Fade(t, 13.7, 0.5)
	local blow = 0
	-- Few and held: a picture that flips more than three times a second can harm people who watch.
	for _, hit in { { 13.7, 0.16 }, { 22.65, 0.16 }, { 32.9, 0.5 } } do
		local since = t - hit[1]
		if since >= 0 and since < hit[2] then
			blow = if since < hit[2] / 2 then 1 else -1
		end
	end
	local flash = math.max(Fade(t, BURST, 0.6), 0.5 * Fade(t, 28.32, 0.2), 0.85 * Fade(t, 33.42, 0.5))
	for _, clash in CLASHES do
		flash = math.max(flash, 0.3 * Fade(t, clash[1], 0.1))
	end
	screen:SetMaterialParameter("heart", heart)
	screen:SetMaterialParameter("rush", math.min(rush, 1))
	screen:SetMaterialParameter("warp", math.min(rush, 1) * 0.8)
	screen:SetMaterialParameter("blow", blow)
	screen:SetMaterialParameter("flash", flash)
	screen:SetMaterialParameter("dark", math.max(1 - Ramp(t, 0, 1), Ramp(t, 46.8, 47.9)))
	SKY:SetMaterialParameter("dawn", Ramp(t, 38.4, 42))
	title.TextTransparency = 1 - Ramp(t, 1.4, 2) * (1 - Ramp(t, 4.2, 4.8))
	last = t
end

-- ---- running ------------------------------------------------------------------------------------------------------

local stills: { number } = {}
for word in string.gmatch(tostring(script:GetAttribute("Stills") or ""), "[%d.]+") do
	table.insert(stills, tonumber(word) or 0)
end
local now = tonumber(script:GetAttribute("From") :: any) or 0
local ticks = 0

UserInputService.InputBegan:Connect(function(input, taken)
	if not taken and input.KeyCode == Enum.KeyCode.Space then
		now = 0
	end
end)

RunService.RenderStepped:Connect(function(passed: number)
	local chat = assert(player):FindFirstChild("PlayerGui") :: any
	chat = chat and chat:FindFirstChild("Chat")
	if chat and chat.Enabled then
		chat.Enabled = false
	end
	if #stills > 0 then
		-- Each still comes with the quarter of a second before it, so what flies is in the air.
		ticks += 1
		local index = math.clamp((ticks - 88) // 20 + 1, 1, #stills)
		local frame = math.clamp((ticks - 88) % 20, 0, 15)
		Show(math.max(stills[index] - (15 - frame) / 60, 0))
		return
	end
	now += math.min(passed, 0.1)
	if now >= LENGTH then
		now = 0
	end
	Show(now)
end)
