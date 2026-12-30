--!strict
-- The surface shaders of the demo. `Looks` puts one into the world when the first part wears it.
--
-- It is night: what a surface mirrors is faint, so metal and eyes get a small sky of their own to mirror, scaled by the
-- ambient light, and cloth, skin and hair a soft light past the edge of shade.

local Shaders: { [string]: string } = {}

local COMMON = [[
#include "engine/look"

vec3 NightAir() { return lighting.Ambient.rgb + 0.6 * lighting.OutdoorAmbient.rgb; }

// What a mirror shows of the night: a pale band at the edge of the world, stars' haze above, stone below.
vec3 NightRoom(vec3 way) {
	float up = way.y;
	vec3 sky = mix(vec3(0.75, 0.95, 1.35), vec3(0.16, 0.24, 0.55), smoothstep(0.0, 0.55, up));
	sky += vec3(0.5, 1.7, 1.2) * smoothstep(0.35, 0.8, sin(atan(way.x, way.z) * 3.0 + up * 5.0)) * smoothstep(0.05, 0.3, up) * smoothstep(0.8, 0.4, up) * 0.6;
	return mix(vec3(0.05, 0.06, 0.09), sky, smoothstep(-0.12, 0.04, up)) * NightAir() * 3.0;
}

// Where a bent joint turned a normal away from the eye, it is laid back to the edge of what the eye sees.
void FaceEye(SurfaceInput i, inout SurfaceOutput o) {
	float off = dot(o.Normal, i.View);
	if (off < 0.05) o.Normal = normalize(o.Normal + i.View * (0.05 - off));
}
]]

-- Skin: light creeps red past the edge of shade, two highlights, a thin rim.
Shaders.Skin = COMMON .. [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	o.Roughness = 0.5;
	DefaultSurface(i, o);
	o.Roughness = clamp(o.Roughness, 0.3, 0.8);
	float edge = pow(1.0 - clamp(dot(o.Normal, i.View), 0.0, 1.0), 3.0);
	o.Emissive += (o.Albedo * vec3(0.95, 0.62, 0.52) * 0.55 + vec3(0.35, 0.5, 0.8) * edge * 0.35) * NightAir();
	o.Specular = 0.6;
}

vec3 Light(SurfaceOutput s, LightSample l) {
	vec3 view = normalize(lighting.Eye.xyz - inWorldPosition);
	float bare = dot(s.Normal, l.Direction);
	vec3 soft = clamp((bare + vec3(0.34, 0.20, 0.16)) / (1.0 + vec3(0.34, 0.20, 0.16)), 0.0, 1.0);
	vec3 shadow = mix(vec3(l.Shadow), sqrt(vec3(l.Shadow)), vec3(0.65, 0.35, 0.25));
	float shine = BrdfGgx(s.Normal, view, l.Direction, s.Roughness) * 0.035 + BrdfGgx(s.Normal, view, l.Direction, 0.3) * 0.012;
	return (s.Albedo * soft * shadow + vec3(min(shine, 2.0)) * l.Shadow * step(0.0, bare)) * l.Colour;
}
]]

-- Wet eyes with a point of light that is always there.
Shaders.Eyes = COMMON .. [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	DefaultSurface(i, o);
	o.Roughness = 0.07;
	float facing = clamp(dot(i.Normal, i.View), 0.0, 1.0);
	vec3 back = reflect(-i.View, i.Normal);
	o.Emissive += NightRoom(back) * (0.05 + 0.95 * pow(1.0 - facing, 5.0)) + o.Albedo * NightAir() * 0.8;
	o.Emissive += vec3(0.9, 0.95, 1.0) * smoothstep(0.988, 0.995, dot(i.Normal, normalize(i.View + vec3(-0.12, 0.42, 0.10)))) * 0.8;
}
]]

-- White hair: two bands of shine that sit apart, and light that comes through it from behind.
Shaders.Hair = COMMON .. [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 facing = dot(i.Normal, i.View) < 0.0 ? -i.Normal : i.Normal;
	i.Normal = facing;
	o.Normal = facing;
	DefaultSurface(i, o);
	vec3 fall = vec3(0.0, -1.0, 0.0) + facing * facing.y;
	fall = normalize(mix(CotangentFrame(facing, i.WorldPosition, i.MeshUV)[1], fall, smoothstep(0.15, 0.45, length(fall))) + 1e-4);
	float strand = dot(o.Albedo, vec3(0.33));
	o.Albedo *= 0.50 + 0.50 * smoothstep(0.45, 0.95, strand);
	o.Custom[0] = vec4(normalize(fall + facing * (strand - 0.55) * 0.5), strand);
	float edge = pow(1.0 - clamp(dot(facing, i.View), 0.0, 1.0), 2.5);
	o.Emissive += o.Albedo * NightAir() * (0.55 + 1.2 * edge);
	o.Roughness = 0.5;
}

vec3 Light(SurfaceOutput s, LightSample l) {
	vec3 view = normalize(lighting.Eye.xyz - inWorldPosition);
	vec3 along = s.Custom[0].xyz;
	float bare = dot(s.Normal, l.Direction);
	float wrap = clamp((bare + 0.45) / 1.45, 0.0, 1.0);
	float through = pow(max(dot(view, -l.Direction), 0.0), 4.0) * 0.6;
	float lit = smoothstep(-0.3, 0.3, bare);
	float first = BrdfStrand(normalize(along - s.Normal * 0.10), view, l.Direction, 90.0) * 0.30;
	float second = BrdfStrand(normalize(along + s.Normal * 0.12), view, l.Direction, 24.0) * 0.28;
	return (s.Albedo * (wrap * 0.8 + through) + (vec3(first) + second * s.Albedo) * lit * (0.4 + 0.9 * s.Custom[0].w)) * l.Colour * l.Shadow;
}
]]

local FELT = [[
vec3 Light(SurfaceOutput s, LightSample l) {
	vec3 view = normalize(lighting.Eye.xyz - inWorldPosition);
	float bare = dot(s.Normal, l.Direction);
	float wrap = clamp((bare + 0.2) / 1.2, 0.0, 1.0);
	float nap = pow(1.0 - clamp(dot(s.Normal, view), 0.0, 1.0), 3.0) * s.Custom[0].x;
	float shine = min(BrdfGgx(s.Normal, view, l.Direction, max(s.Roughness, 0.3)), 6.0) * s.Custom[0].y;
	return (s.Albedo * (wrap + nap * 3.0) + (nap * 0.05 + shine) * vec3(1.0)) * l.Colour * l.Shadow;
}
]]

-- Dyed wool. Its pattern goes away before its threads are finer than a pixel.
Shaders.Wool = COMMON .. [[
#pragma parameter vec3 dye = 0.02, 0.03, 0.1
#pragma parameter float fuzz = 0.5

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	DefaultSurface(i, o);
	FaceEye(i, o);
	float worn = LookFbm(vec3(i.MeshUV * 14.0, 3.0));
	o.Albedo = dye * (0.62 + 0.46 * worn);
	o.Roughness = 0.9;
	o.Custom[0].x = fuzz;
	o.Custom[0].y = 0.01;
	float edge = pow(1.0 - clamp(dot(o.Normal, i.View), 0.0, 1.0), 3.0);
	o.Emissive += (o.Albedo * (0.6 + 2.0 * edge * fuzz) + 0.02 * edge) * NightAir();
}
]] .. FELT

-- The skirts of the coat: the same wool with a star chart in silver thread, which shines when she casts.
Shaders.Skirt = COMMON .. [[
#pragma parameter float power = 0.15
#pragma texture threadMap
#pragma parameter vec3 light = 0.35, 0.62, 1.0

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	DefaultSurface(i, o);
	FaceEye(i, o);
	float thread = texture(threadMap, i.UV).r;
	o.Albedo *= mix(vec3(0.70, 0.64, 0.46), vec3(1.0), thread);
	o.Custom[0].x = 0.5 * (1.0 - thread);
	o.Custom[0].y = 0.01 + 0.10 * thread;
	o.Roughness = mix(0.9, 0.45, thread);
	float edge = pow(1.0 - clamp(dot(o.Normal, i.View), 0.0, 1.0), 3.0);
	o.Emissive += o.Albedo * (0.6 + edge) * NightAir();
	o.Emissive += light * thread * power * (0.75 + 0.25 * sin(i.Time * 3.0 + i.UV.x * 40.0));
}
]] .. FELT

-- Leather, wood and stones that need no more than a roughness.
Shaders.Plain = COMMON .. [[
#pragma parameter float rough = 0.6

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	DefaultSurface(i, o);
	o.Roughness = rough;
	float edge = pow(1.0 - clamp(dot(o.Normal, i.View), 0.0, 1.0), 5.0);
	o.Emissive += NightRoom(reflect(-i.View, o.Normal)) * (0.03 + 0.5 * edge) * (1.0 - rough) + o.Albedo * NightAir() * 0.4;
}
]]

-- Silver and brass: they mirror the small sky.
Shaders.Metal = COMMON .. [[
#pragma parameter float dirt = 0.2
#pragma parameter float rough = 0.3

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	DefaultSurface(i, o);
	FaceEye(i, o);
	float worn = LookFbm(i.WorldPosition * 6.0);
	o.Metalness = 1.0;
	o.Roughness = clamp(rough + (worn - 0.5) * 0.3, 0.12, 1.0);
	float facing = clamp(dot(o.Normal, i.View), 0.0, 1.0);
	o.Emissive += NightRoom(reflect(-i.View, o.Normal)) * mix(o.Albedo, vec3(1.0), pow(1.0 - facing, 5.0)) * (1.0 - o.Roughness * 0.6);
	o.Albedo *= 1.0 - dirt * smoothstep(0.45, 0.8, worn);
}
]]

-- ---- the place ----

local MASONRY = [[
// Heights of old stone in metres, so that light finds its grain. `p` in metres.
float Weathered(vec3 p) {
	return LookFbm(p * 3.1) * 0.020 + LookFbm(p * 11.0) * 0.006;
}

vec3 Grain(vec3 normal, vec3 p, float strong) {
	float pixel = max(length(dFdx(p)), length(dFdy(p)));
	float seen = strong * (1.0 - smoothstep(0.02, 0.12, pixel));
	if (seen <= 0.01) return normal;
	float e = 0.012, here = Weathered(p);
	vec3 slope = vec3(Weathered(p + vec3(e, 0, 0)), Weathered(p + vec3(0, e, 0)), Weathered(p + vec3(0, 0, e))) - here;
	return LookBump(normal, slope / e * seen);
}
]]

-- Pale stone that has stood in the weather for an age: stains run down it, moss lies on what looks up.
Shaders.Marble = COMMON .. MASONRY .. [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 p = i.WorldPosition;
	float cloud = LookFbm(p * 0.7), fine = LookFbm(p * 6.0);
	float vein = smoothstep(0.035, 0.0, abs(LookNoise(p * 1.3 + fine * 0.5) - 0.5)) * 0.5;
	float run = LookFbm(vec3(p.x * 3.0, p.y * 0.35, p.z * 3.0));
	vec3 stone = mix(vec3(0.21, 0.215, 0.235), vec3(0.36, 0.355, 0.35), cloud * 0.6 + fine * 0.4);
	stone = mix(stone, vec3(0.13, 0.14, 0.17), vein * 0.5 + smoothstep(0.45, 0.75, run) * 0.55 * (1.0 - abs(i.Normal.y)));
	float moss = smoothstep(0.35, 0.9, i.Normal.y + (fine - 0.5) * 0.8) * smoothstep(0.42, 0.62, LookFbm(p * 1.9 + 4.0));
	o.Albedo = mix(stone, vec3(0.055, 0.075, 0.045), moss * 0.75) * i.Tint.rgb;
	o.Normal = Grain(i.Normal, p, 1.0);
	o.Roughness = mix(0.78, 0.97, moss);
	o.Emissive += o.Albedo * NightAir() * 0.25;
}
]]

-- The mountain near by: dark rock in layers, with snow where it can lie.
Shaders.Rock = COMMON .. MASONRY .. [[
#pragma parameter float snow = 0.5

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 p = i.WorldPosition;
	float broad = LookFbm(p * 0.22), fine = LookFbm(p * 2.4);
	vec3 n = Grain(i.Normal, p * 0.7, 1.6);
	float layer = 0.5 + 0.5 * sin(p.y * 2.6 + broad * 9.0);
	vec3 rock = mix(vec3(0.060, 0.064, 0.080), vec3(0.150, 0.148, 0.155), fine * 0.6 + layer * 0.25);
	float lies = smoothstep(0.62, 0.86, n.y + (broad - 0.5) * 0.7 + (fine - 0.5) * 0.35) * snow * 2.0;
	lies = clamp(lies, 0.0, 1.0);
	o.Albedo = mix(rock, vec3(0.66, 0.72, 0.82), lies) * i.Tint.rgb;
	o.Normal = normalize(mix(n, i.Normal, lies * 0.7));
	o.Roughness = mix(0.9, 0.75, lies);
	o.Emissive += o.Albedo * NightAir() * 0.3;
}
]]

-- The peaks: snow and rock by steepness and height, which the air turns blue with distance.
Shaders.Peaks = COMMON .. [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 p = i.WorldPosition;
	float broad = LookFbm(p * 0.011), fine = LookFbm(p * 0.07);
	float lies = smoothstep(0.42, 0.72, i.Normal.y + (fine - 0.5) * 0.55 + (broad - 0.5) * 0.3) * smoothstep(-60.0, 60.0, p.y + broad * 60.0);
	vec3 rock = mix(vec3(0.05, 0.056, 0.075), vec3(0.12, 0.12, 0.135), fine);
	o.Albedo = mix(rock, vec3(0.62, 0.70, 0.84), lies);
	o.Normal = LookBump(i.Normal, (vec3(LookFbm(p * 0.05 + vec3(0.02, 0, 0)), LookFbm(p * 0.05 + vec3(0, 0.02, 0)), LookFbm(p * 0.05 + vec3(0, 0, 0.02))) - LookFbm(p * 0.05)) * 26.0);
	o.Roughness = 0.9;
	o.Emissive += o.Albedo * NightAir() * 0.35;
}
]]

-- The sea of cloud under the summit: a sheet whose holes and hems are soft.
Shaders.CloudSea = COMMON .. [[
#pragma parameter float cover = 0.5
#pragma parameter float drift = 1
#pragma parameter vec3 glow = 0, 0, 0

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 p = i.WorldPosition;
	vec3 q = vec3(p.x + i.Time * 1.6 * drift, p.y * 6.0, p.z + i.Time * 0.7) * 0.0085;
	q += (LookFbm(q * 1.7 + 3.0) - 0.5) * 0.9;
	float e = 0.09;
	float thick = LookFbm(q), beside = LookFbm(q + vec3(e, 0, 0)), ahead = LookFbm(q + vec3(0, 0, e));
	float far = length(p.xz);
	float held = smoothstep(cover - 0.16, cover + 0.12, thick) * smoothstep(34.0, 90.0, far) * smoothstep(2500.0, 1500.0, far);
	if (held < 0.01) discard;
	o.Normal = normalize(vec3((thick - beside) * 6.0, 1.0, (thick - ahead) * 6.0));
	o.Albedo = vec3(0.60, 0.66, 0.78) * (0.55 + 0.6 * smoothstep(0.3, 0.75, thick));
	o.Roughness = 1.0;
	o.Specular = 0.0;
	o.Emissive += (o.Albedo * NightAir() * 0.7 + glow * smoothstep(0.35, 0.8, thick)) ;
	o.Alpha = held * i.Tint.a;
}
]]

-- The moon: seas and craters, lit a little from one side.
Shaders.Moon = [[
#include "engine/look"
#pragma parameter float size = 1
#pragma parameter float bright = 1

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	vec3 toward;
	float seas = smoothstep(0.38, 0.62, LookFbm(k.P * 2.1 + 5.0));
	float pits = 0.0;
	for (int step = 0; step < 3; step++) {
		vec3 cell = LookCells(k.P * (4.0 + float(step) * 5.0), toward);
		pits += smoothstep(0.42, 0.30, cell.x) * smoothstep(0.12, 0.30, cell.x) * (0.5 - 0.12 * float(step));
	}
	float light = clamp(dot(k.N, normalize(vec3(-0.45, 0.30, 0.84))) * 1.3 + 0.05, 0.0, 1.0);
	vec3 colour = mix(vec3(0.86, 0.92, 1.0), vec3(0.42, 0.48, 0.60), seas) * (0.85 + pits * 0.4) * sqrt(light);
	LookUnlit(o, colour * bright);
}
]]

-- The floor: a stone dial laid out round the middle of the world, with brass let into it. `wake` metres of it shine, from
-- the middle outward, and `ring` is a wave of light that is that far out.
Shaders.Dial = COMMON .. MASONRY .. [[
#pragma parameter float wake = 0
#pragma parameter float power = 1
#pragma parameter float ring = -9
#pragma parameter float wet = 0
#pragma parameter vec3 light = 0.25, 0.55, 1.0
#pragma parameter vec3 heart = 0, 0, 0   // where the wave starts from

const float TAU = 6.2831853;

float Line(float d, float wide, float pixel) {
	return smoothstep(wide + pixel, wide - pixel * 0.3, abs(d)) * clamp(wide * 2.0 / max(pixel, 1e-4), 0.0, 1.0);
}

// Brass in the floor at a place: 1 where it lies.
float Inlay(vec2 p, float r, float a, float pixel) {
	float brass = 0.0;
	const float RINGS[9] = float[9](1.55, 1.75, 4.2, 6.9, 7.25, 11.5, 16.4, 16.9, 23.6);
	for (int k = 0; k < 9; k++) brass = max(brass, Line(r - RINGS[k], k == 1 || k == 4 || k == 7 ? 0.018 : 0.034, pixel));
	float turn = a / TAU;
	// Marks of the hours and their parts between two rings.
	float hour = abs(fract(turn * 24.0 + 0.5) - 0.5) / 24.0 * TAU * r;
	float part = abs(fract(turn * 144.0 + 0.5) - 0.5) / 144.0 * TAU * r;
	if (r > 6.9 && r < 7.25) brass = max(brass, Line(part, 0.012, pixel));
	if (r > 7.25 && r < 7.9) brass = max(brass, Line(hour, 0.022, pixel));
	if (r > 16.4 && r < 16.9) brass = max(brass, Line(abs(fract(turn * 360.0 + 0.5) - 0.5) / 360.0 * TAU * r, 0.012, pixel));
	// A star of sixteen points round the middle, long ones and short ones in turn.
	float wedge = abs(fract(turn * 8.0 + 0.5) - 0.5) / 8.0 * TAU;
	float other = abs(fract(turn * 8.0) - 0.5) / 8.0 * TAU;
	if (r > 1.75 && r < 6.9) {
		float edge = mix(0.36, 0.0, (r - 1.75) / 5.15);
		brass = max(brass, Line(wedge * r - edge * 1.15, 0.020, pixel));
		if (r < 4.2) brass = max(brass, Line(other * r - mix(0.30, 0.0, (r - 1.75) / 2.45), 0.016, pixel));
	}
	// The ways of six wanderers: circles off the middle.
	for (int k = 0; k < 6; k++) {
		float t = float(k) * TAU / 6.0 + 0.4;
		vec2 at = vec2(sin(t), cos(t)) * (9.2 + 0.0 * t);
		float d = length(p - at);
		brass = max(brass, Line(d - 2.3, 0.022, pixel));
		brass = max(brass, Line(d - (0.35 + 0.12 * float(k % 3)), 0.03, pixel));
		if (d < 2.3) brass = max(brass, Line(abs(fract(atan(p.x - at.x, p.y - at.y) / TAU * 12.0 + 0.5) - 0.5) / 12.0 * TAU * d, 0.012, pixel) * step(1.9, d));
	}
	// Constellations between the outer rings.
	if (r > 11.7 && r < 16.2) {
		vec2 cell = vec2(turn * 40.0, (r - 11.7) / 1.5);
		vec2 id = floor(cell);
		float metre = TAU * r / 40.0;
		for (int x = -1; x <= 1; x++) for (int y = -1; y <= 1; y++) {
			vec2 c = id + vec2(x, y);
			if (c.y < 0.0 || c.y > 2.0) continue;
			vec3 h = LookHash3(vec3(mod(c.x, 40.0), c.y, 7.0));
			vec2 here = (cell - c - 0.2 - 0.6 * h.xy) * vec2(metre, 1.5);
			brass = max(brass, smoothstep(0.075 + pixel, 0.06, length(here) * (1.0 + 0.5 * abs(sin(atan(here.x, here.y) * 2.5)))) * step(0.35, h.z));
			vec3 h2 = LookHash3(vec3(mod(c.x + 1.0, 40.0), c.y, 7.0));
			vec2 to = (vec2(1.0, 0.0) + 0.6 * (h2.xy - h.xy)) * vec2(metre, 1.5);
			float t = clamp(dot(here, to) / dot(to, to), 0.0, 1.0);
			if (h.z > 0.35 && h2.z > 0.35 && fract(h.z * 7.0) > 0.3) brass = max(brass, Line(length(here - to * t), 0.010, pixel) * step(0.12, t) * step(t, 0.88));
		}
	}
	return brass;
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 p = i.WorldPosition;
	float r = length(p.xz), a = atan(p.x, p.z);
	float pixel = max(length(dFdx(p.xz)), length(dFdy(p.xz))) * 0.7;
	// Slabs in rings, each a little darker or lighter than the next.
	const float SEAMS[8] = float[8](1.65, 4.2, 7.08, 9.3, 11.5, 14.0, 16.65, 20.2);
	const float COUNTS[9] = float[9](1.0, 16.0, 24.0, 24.0, 36.0, 36.0, 48.0, 48.0, 60.0);
	int band = 0;
	float seam = 9.0;
	for (int k = 0; k < 8; k++) { if (r > SEAMS[k]) band = k + 1; seam = min(seam, abs(r - SEAMS[k])); }
	float across = a / TAU * COUNTS[band] + (band % 2 == 0 ? 0.0 : 0.5);
	float slab = floor(across);
	if (band > 0) seam = min(seam, abs(fract(across + 0.5) - 0.5) / COUNTS[band] * TAU * r);
	float tone = LookHash(vec3(slab, float(band), 3.0));
	float cloud = LookFbm(p * 0.9 + tone * 7.0), fine = LookFbm(p * 7.0);
	vec3 stone = mix(vec3(0.085, 0.090, 0.108), vec3(0.175, 0.175, 0.185), cloud * 0.55 + tone * 0.35 + fine * 0.2);
	float crackLine = smoothstep(0.012 + pixel, 0.0, abs(LookNoise(p * 0.8 + fine * 0.25) - 0.5) * 0.6) * smoothstep(0.55, 0.7, LookFbm(p * 0.33 + 9.0));
	float joint = max(smoothstep(0.022 + pixel, 0.010, seam), crackLine);
	float moss = smoothstep(0.50, 0.70, LookFbm(p * 0.45 + 2.0)) * (joint * 0.8 + 0.35 * smoothstep(0.5, 0.8, fine)) * smoothstep(5.0, 15.0, r);
	stone = mix(stone, stone * 0.25, joint);
	stone = mix(stone, vec3(0.045, 0.065, 0.040), moss);
	float brass = Inlay(p.xz, r, a, pixel);
	float old = LookFbm(p * 2.0 + 30.0);
	vec3 metal = mix(vec3(0.62, 0.42, 0.18), vec3(0.16, 0.24, 0.19), smoothstep(0.45, 0.75, old));
	o.Albedo = mix(stone, metal, brass);
	o.Metalness = brass * 0.9;
	float worn = 0.62 + 0.25 * fine - 0.2 * smoothstep(9.0, 2.0, r);
	float pool = smoothstep(0.52, 0.60, LookFbm(p * 0.28 + 40.0)) * 0.8;
	float damp = clamp(max(pool * (1.0 - joint), wet), 0.0, 1.0);
	o.Roughness = mix(mix(worn, 0.35 + 0.3 * old, brass), 0.10, damp);
	o.Albedo *= mix(1.0, 0.6, damp);
	o.Normal = mix(Grain(i.Normal, p, 0.55 * (1.0 - damp)), vec3(0, 1, 0), damp * 0.8);
	vec3 back = reflect(-i.View, normalize(o.Normal));
	float edge = pow(1.0 - clamp(dot(o.Normal, i.View), 0.0, 1.0), 5.0);
	o.Emissive += NightRoom(back) * mix(0.04 + 0.9 * edge, 1.0, brass * 0.8) * mix(vec3(1.0), metal * 1.4, brass) * (1.0 - o.Roughness) * 0.8;
	// Light that wakes in the brass.
	float lit = smoothstep(wake, wake - 1.2, r) * step(0.01, wake);
	float wave = exp(-pow((length(p.xz - heart.xz) - ring) / 0.55, 2.0));
	o.Emissive += light * power * (brass * (lit * (0.8 + 0.4 * sin(r * 3.0 - i.Time * 3.0)) + wave * 2.5) + wave * 0.10 * (1.0 - joint));
}
]]

-- ---- magic ----
-- All of these shine by themselves. A part that wears one has a little Transparency, so that it blends.

local MAGIC = [[
#include "engine/look"

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

const float TAU = 6.2831853;

// Light and how much of what lies behind it hides.
void Shine(inout SurfaceOutput o, vec3 colour, float cover, float tint) {
	if (cover < 0.004) discard;
	LookUnlit(o, colour);
	o.Alpha = clamp(cover, 0.0, 1.0) * tint;
}

float Stroke(float d, float wide, float pixel) {
	return smoothstep(wide + pixel, wide - pixel * 0.4, abs(d)) * clamp(wide * 2.0 / max(pixel, 1e-4), 0.0, 1.0);
}
]]

-- A circle of signs on a flat part, `radius` metres. `draw` writes it from 0 to 1, `kind` picks one of its plans.
Shaders.Glyph = MAGIC .. [[
#pragma parameter float radius = 1
#pragma parameter float draw = 1
#pragma parameter float power = 1
#pragma parameter float spin = 0.2
#pragma parameter float kind = 0
#pragma parameter vec3 colour = 0.3, 0.6, 1.0
#pragma parameter float fade = 1

// One sign of the writing in a cell from -1 to 1: strokes of a script nobody has.
float Sign(vec2 q, float id, float pixel) {
	vec3 h = LookHash3(vec3(id, 3.0, kind + 1.0)), g = LookHash3(vec3(id, 9.0, kind));
	float mark = Stroke(q.x - (h.x - 0.5) * 0.7, 0.085, pixel) * step(abs(q.y), 0.80);
	mark = max(mark, Stroke(q.y - (h.y - 0.5) * 1.1, 0.085, pixel) * step(abs(q.x), 0.55) * step(0.25, h.z));
	vec2 c = q - vec2((g.x - 0.5) * 0.5, (g.y - 0.5) * 0.9);
	mark = max(mark, Stroke(length(c) - 0.28 - 0.14 * g.z, 0.075, pixel) * step(g.x * 1.3 - 1.0, c.x) * step(0.3, g.z));
	mark = max(mark, Stroke(dot(q, normalize(vec2(1.0, h.z * 2.0 - 1.0))) - 0.2, 0.07, pixel) * step(abs(q.y - 0.3), 0.45) * step(0.5, g.y));
	return mark;
}

float Script(float r, float a, float at, float high, float count, float pixel) {
	float turn = a / TAU * count;
	vec2 q = vec2((fract(turn) - 0.5) * TAU * at / count, r - at) / (high * 0.5);
	return Sign(q, floor(turn), pixel / (high * 0.5)) * step(abs(q.y), 1.0);
}

// The edge of a star or many sided shape: `points` corners, joined to every `skip`th.
float Weave(vec2 p, float at, float points, float skip, float turn, float wide, float pixel) {
	float best = 0.0;
	for (float k = 0.0; k < points; k += 1.0) {
		float a = (k * TAU) / points + turn, b = ((k + skip) * TAU) / points + turn;
		vec2 from = vec2(sin(a), cos(a)) * at, to = vec2(sin(b), cos(b)) * at;
		vec2 way = to - from;
		float t = clamp(dot(p - from, way) / dot(way, way), 0.0, 1.0);
		best = max(best, Stroke(length(p - from - way * t), wide, pixel));
	}
	return best;
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, 1.0);
	vec3 s = abs(k.N);
	vec2 p = (s.y > 0.7 ? k.P.xz : s.x > 0.7 ? k.P.yz : k.P.xy) / radius;
	if (max(s.x, max(s.y, s.z)) < 0.7) discard;
	float r = length(p);
	if (r > 1.0) discard;
	float pixel = max(length(dFdx(p)), length(dFdy(p))) * 0.8;
	float t = i.Time * spin;
	float a = atan(p.x, p.y) + 0.0;
	float one = mod(a + t, TAU), two = mod(a - t * 1.6, TAU), three = mod(a + t * 2.7, TAU);
	float mark = Stroke(r - 0.955, 0.010, pixel) + Stroke(r - 0.915, 0.004, pixel);
	mark += Script(r, one, 0.845, 0.085, 48.0, pixel) * 0.9;
	mark += Stroke(r - 0.775, 0.006, pixel);
	mark += Stroke(abs(fract(two / TAU * 72.0 + 0.5) - 0.5) / 72.0 * TAU * r, 0.003, pixel) * step(0.735, r) * step(r, 0.775);
	if (kind < 0.5) {
		mark += Weave(p, 0.735, 8.0, 3.0, t * 0.7, 0.005, pixel);
		mark += Stroke(r - 0.40, 0.005, pixel) + Stroke(r - 0.27, 0.007, pixel);
		mark += Script(r, two, 0.335, 0.060, 24.0, pixel);
		mark += Weave(p, 0.27, 4.0, 1.0, -t * 1.4, 0.005, pixel);
	} else if (kind < 1.5) {
		mark += Weave(p, 0.735, 6.0, 2.0, t * 0.8, 0.006, pixel) + Weave(p, 0.735, 6.0, 1.0, t * 0.8, 0.003, pixel);
		for (float q = 0.0; q < 6.0; q += 1.0) {
			float b = q * TAU / 6.0 + t * 0.8;
			float d = length(p - vec2(sin(b), cos(b)) * 0.735);
			mark += Stroke(d - 0.075, 0.006, pixel) + smoothstep(0.032 + pixel, 0.026, d);
		}
		mark += Stroke(r - 0.36, 0.006, pixel) + Script(r, two, 0.300, 0.070, 18.0, pixel);
	} else if (kind < 2.5) {
		mark += Weave(p, 0.735, 12.0, 5.0, t * 0.5, 0.004, pixel);
		mark += Stroke(r - 0.52, 0.004, pixel) + Script(r, three, 0.470, 0.065, 30.0, pixel) + Stroke(r - 0.42, 0.006, pixel);
		mark += smoothstep(0.0, pixel + 0.004, 0.21 - r) * smoothstep(0.165, 0.175 + pixel, length(p - vec2(0.085, 0.045)));
	} else {
		mark += Weave(p, 0.735, 5.0, 2.0, t, 0.006, pixel) + Weave(p, 0.735, 10.0, 3.0, -t * 0.6, 0.003, pixel);
		mark += Stroke(abs(fract(two / TAU * 16.0 + 0.5) - 0.5) / 16.0 * TAU * r - (0.42 - r) * 0.35, 0.005, pixel) * step(r, 0.42) * step(0.16, r);
		mark += Stroke(r - 0.42, 0.005, pixel) + Stroke(r - 0.16, 0.008, pixel);
	}
	// It is written round and outward, and the pen's place burns.
	float order = fract(a / TAU + 0.5 + r * 0.35) * 0.72 + (1.0 - r) * 0.28;
	float pen = draw * 1.08;
	float drawn = smoothstep(pen, pen - 0.02, order);
	float hot = smoothstep(0.10, 0.0, abs(order - pen + 0.03)) * step(draw, 0.995);
	float haze = (0.05 + 0.10 * exp(-abs(r - 0.845) * 14.0)) * drawn;
	mark = min(mark, 1.0) * drawn;
	vec3 light = mix(colour, vec3(1.0), 0.35 * mark) * (mark * (1.6 + 4.0 * hot) + haze) * power;
	Shine(o, light / max(mark + haze * 2.0, 0.05) * 1.0, (mark + haze * 2.0) * fade, i.Tint.a);
}
]]

-- A ball of force: veins that stream over it, a bright rim, a heart that burns through.
Shaders.Force = MAGIC .. [[
#pragma parameter float size = 1
#pragma parameter vec3 colour = 0.3, 0.6, 1.0
#pragma parameter vec3 core = 1, 1, 1
#pragma parameter float power = 2
#pragma parameter float flow = 1
#pragma parameter float solid = 0.5   // how much of it hides what is behind
#pragma parameter float grain = 2.2
#pragma parameter float fade = 1

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	float facing = clamp(dot(k.N, k.V), 0.0, 1.0);
	if (dot(k.N, k.V) < 0.0) discard;
	vec3 at = k.P * grain + vec3(0.0, -i.Time * flow, i.Time * flow * 0.3);
	float broad = LookFbm(at), veins = 1.0 - abs(LookNoise(at * 1.9 + broad * 2.4) * 2.0 - 1.0);
	veins = pow(veins, 5.0);
	float rim = pow(1.0 - facing, 2.2);
	float heart = pow(facing, 2.5);
	float light = rim * 1.5 + veins * 1.1 + heart * (0.4 + broad);
	vec3 shade = mix(colour, core, clamp(heart * 0.8 + veins * 0.5, 0.0, 1.0));
	float cover = clamp(solid + rim * 0.7 + veins * 0.6, 0.0, 1.0) * smoothstep(0.0, 0.18, facing);
	Shine(o, shade * light * power, cover * fade, i.Tint.a);
}
]]

-- Fire on a pipe whose U goes round and V up. `burn` 0 to 1 is how much of it is alight, `tear` how ragged it is.
Shaders.Flame = [[
#include "engine/look"
#pragma parameter float burn = 1
#pragma parameter float tear = 1
#pragma parameter float speed = 1.6
#pragma parameter float twist = 0.6
#pragma parameter float power = 2.2
#pragma parameter vec3 hot = 1.0, 0.78, 0.36
#pragma parameter vec3 warm = 1.0, 0.24, 0.04
#pragma parameter float rows = 3
#pragma parameter float swell = 0.12
#pragma parameter float taper = 0    // how much narrower its top is, and its foot wider

const vec3 cool = vec3(0.30, 0.02, 0.01);

void Vertex(inout VertexInput v) {
	float t = v.Time * speed;
	float a = v.UV.x * 6.2831853;
	float wave = LookNoise(vec3(sin(a) * 1.6, v.UV.y * 2.5 - t * 1.1, cos(a) * 1.6)) - 0.5;
	float up = v.UV.y;
	v.Position += v.Normal * (wave * swell * (0.3 + 1.4 * up) + taper * (0.7 * exp(-up * 6.0) - up * up)) * length(v.Local.xz);
	PassObjectSpace(v);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	float u = i.MeshUV.x, v = 1.0 - i.MeshUV.y;
	float a = (u + v * twist) * 6.2831853 + i.Time * twist * 1.4;
	vec3 round = vec3(sin(a), 0.0, cos(a)) * rows * 0.55;
	float t = i.Time * speed;
	float broad = LookFbm(round + vec3(0.0, v * rows - t, 0.0));
	float fine = LookFbm(round * 2.3 + vec3(5.0, v * rows * 1.9 - t * 1.9 + broad, 0.0));
	float body = broad * 0.62 + fine * 0.55;
	float heat = body - mix(1.15, 0.16 + v * 0.62 * tear, burn);
	float cover = smoothstep(0.0, 0.16, heat) * smoothstep(0.0, 0.03, v) * smoothstep(1.0, 0.86, v);
	float facing = abs(dot(normalize(i.Normal), i.View));
	cover *= smoothstep(0.02, 0.35, facing);
	if (cover < 0.01) discard;
	vec3 colour = mix(cool, warm, smoothstep(0.0, 0.20, heat));
	colour = mix(colour, hot, smoothstep(0.16, 0.46, heat));
	LookUnlit(o, colour * power * (0.45 + heat * 2.4));
	o.Alpha = cover * i.Tint.a;
}
]]

-- Standing or falling water on the same pipe: a skin with waves, foam at its hems, the night mirrored in it.
Shaders.Tide = COMMON .. [[
#pragma parameter float rise = 1     // how far up it stands, 0 to 1
#pragma parameter float speed = 1.2
#pragma parameter float twist = 1
#pragma parameter float swell = 0.16
#pragma parameter vec3 deep = 0.010, 0.10, 0.20
#pragma parameter float glow = 0.4
#pragma parameter vec3 shine = 0.25, 0.75, 1.0
#pragma parameter float fade = 1
#pragma parameter float flare = 0    // how much wider its top is
#pragma parameter float hem = 0.02   // how much of it fades in at the foot

void Vertex(inout VertexInput v) {
	float up = v.UV.y, t = v.Time * speed, a = (v.UV.x + up * twist) * 6.2831853;
	vec3 at = vec3(sin(a) * 1.5, up * 3.0 - t, cos(a) * 1.5);
	float high = LookNoise(at) * 0.6 + LookNoise(at * 2.3 + 7.0) * 0.28 + LookNoise(at * 5.1) * 0.12;
	v.Position += v.Normal * ((high - 0.5) * swell + flare * (exp((up - 1.0) * 7.0) + 0.3 * exp(-up * 9.0)) - 0.12 * flare * sin(up * 3.14159)) * length(v.Local.xz);
	PassObjectSpace(v);
}

// The same waves as above.
float TideHeight(float u, float v, float t) {
	float a = (u + v * twist) * 6.2831853;
	vec3 at = vec3(sin(a) * 1.5, v * 3.0 - t, cos(a) * 1.5);
	return LookNoise(at) * 0.6 + LookNoise(at * 2.3 + 7.0) * 0.28 + LookNoise(at * 5.1) * 0.12;
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	float u = i.MeshUV.x, v = 1.0 - i.MeshUV.y, t = i.Time * speed;
	float here = TideHeight(u, v, t), e = 0.006;
	float du = (TideHeight(u + e, v, t) - here) / e, dv = (TideHeight(u, v + e, t) - here) / e;
	vec3 n = normalize(i.Normal);
	if (dot(n, i.View) < 0.0) n = -n;
	vec3 round = normalize(cross(vec3(0, 1, 0), n) + 1e-4);
	n = normalize(n - round * du * 0.07 - vec3(0, 1, 0) * dv * 0.12);
	float top = rise + (here - 0.5) * 0.16;
	float cover = smoothstep(top, top - 0.02, v) * smoothstep(0.0, hem, v);
	if (cover < 0.01) discard;
	float crest = smoothstep(top - 0.13, top - 0.01, v);
	float streak = LookFbm(vec3(sin((u + v * twist) * 6.2831853) * 7.0, v * 7.2 - t * 2.2, cos((u + v * twist) * 6.2831853) * 7.0));
	float foam = smoothstep(0.60, 0.78, streak + crest * 0.35 + smoothstep(0.62, 0.8, here) * 0.12);
	float facing = clamp(dot(n, i.View), 0.0, 1.0);
	float edge = 0.03 + 0.97 * pow(1.0 - facing, 4.0);
	vec3 colour = NightRoom(reflect(-i.View, n)) * edge * 2.0 + mix(deep, shine * 0.35, smoothstep(0.35, 0.75, here)) * (0.35 + glow);
	colour += shine * pow(max(here, 0.0), 6.0) * glow * 5.0;
	o.Albedo = mix(deep, vec3(0.75, 0.88, 0.95), foam);
	o.Normal = n;
	o.Roughness = mix(0.06, 0.7, foam);
	o.Emissive = colour * (1.0 - foam) + vec3(0.55, 0.80, 1.0) * foam * (0.25 + glow);
	o.Alpha = cover * clamp(0.50 + edge * 0.5 + foam * 0.5, 0.0, 1.0) * i.Tint.a * fade;
}
]]

-- Cut glass that holds a light of its own.
Shaders.Glass = COMMON .. [[
#pragma parameter vec3 light = 0.30, 0.85, 0.75
#pragma parameter float power = 1
#pragma parameter vec3 other = 0.75, 0.35, 1.0
#pragma parameter float root = 0      // the height it grows from
#pragma parameter float tall = 5

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 n = normalize(i.Normal);
	float facing = abs(dot(n, i.View));
	float up = clamp((i.WorldPosition.y - root) / tall, 0.0, 1.0);
	vec3 bent = refract(-i.View, n, 0.70);
	float inside = LookFbm(i.WorldPosition * 1.7 + bent * 1.3);
	float sheet = pow(1.0 - abs(LookNoise(i.WorldPosition * 5.0 + bent * 3.0) * 2.0 - 1.0), 6.0);
	vec3 hue = mix(light, other, smoothstep(0.25, 0.85, up + (inside - 0.5) * 0.8));
	vec3 fire = LookHue(fract(dot(bent, vec3(1.7, 2.3, 1.1)) + facing * 0.7)) * pow(1.0 - facing, 3.0) * 0.5;
	float edge = pow(1.0 - facing, 2.6);
	// Light runs up inside it in sheets, gathers at the rims, and what lies behind shows through its faces.
	float pulse = smoothstep(0.35, 0.9, LookNoise(vec3(i.WorldPosition.xz * 0.8, i.WorldPosition.y * 1.6 - i.Time * 1.3)));
	o.Albedo = hue * 0.03;
	o.Roughness = 0.04;
	o.Emissive = hue * hue * (0.03 + inside * inside * 0.22 + sheet * 0.55 + pulse * 0.30) * power;
	o.Emissive += mix(hue, vec3(1.0), 0.35) * edge * (0.25 + 0.75 * power) + fire * (0.3 + power);
	o.Emissive += NightRoom(reflect(-i.View, n)) * (0.10 + 0.9 * edge);
	o.Emissive += hue * smoothstep(0.55, 1.0, up) * power * 0.45;
	o.Alpha = clamp(0.42 + 0.55 * edge + 0.35 * sheet + 0.12 * pulse, 0.0, 1.0) * i.Tint.a;
}
]]

-- A half ball of light: six sided cells that wake where something strikes, the last two places it did.
Shaders.Shield = MAGIC .. [[
#pragma parameter vec3 colour = 0.25, 0.95, 0.70
#pragma parameter float power = 1
#pragma parameter vec3 crown = 0.45, 0.35, 1.0
#pragma parameter float rise = 1
#pragma parameter vec3 hit0 = 0, 90, 0
#pragma parameter vec3 hit1 = 0, 90, 0

// A blow is its place on the ball, as long as one and the seconds since.
float Blow(vec3 hit, vec3 n) {
	float since = max(length(hit) - 1.0, 0.0);
	float off = acos(clamp(dot(normalize(hit + 1e-4), n), -1.0, 1.0));
	float ring = exp(-pow((off - since * 1.5) / 0.09, 2.0)) * exp(-since * 2.2);
	return ring * 2.2 + exp(-off * off * 26.0) * exp(-since * 5.0) * 7.0;
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, 1.0);
	vec3 n = normalize(k.N);
	float facing = abs(dot(n, k.V));
	vec3 toward;
	vec3 cell = LookCells(n * 9.0, toward);
	float line = smoothstep(0.10, 0.0, cell.y - cell.x);
	float curtain = LookFbm(vec3(atan(n.x, n.z) * 3.0, n.y * 0.8 - i.Time * 0.12, i.Time * 0.15));
	float drape = pow(curtain, 2.0) * 2.2;
	float blow = Blow(hit0, n) + Blow(hit1, n);
	float rim = pow(1.0 - facing, 3.0);
	vec3 shade = mix(colour, crown, smoothstep(0.15, 0.95, n.y + (curtain - 0.5) * 0.6));
	float light = rim * 1.1 + drape * 0.32 + line * (0.16 + blow * 0.9) + blow * 0.8;
	float shown = smoothstep(rise, rise - 0.06, n.y) ;
	float hem = smoothstep(0.05, 0.0, abs(n.y - rise + 0.03)) * step(rise, 0.99);
	float cover = clamp(0.02 + rim * 0.55 + drape * 0.11 + line * 0.15 + blow * 0.7, 0.0, 1.0) * shown + hem;
	Shine(o, (mix(shade, vec3(1.0), clamp(blow * 0.25, 0.0, 0.7)) * (light + 0.12) + shade * hem * 3.0) * power / max(cover, 0.25), cover, i.Tint.a);
}
]]

-- Ground that was struck: cracks that glow and cool, and soot. On a thin flat part `radius` wide.
Shaders.Scorch = MAGIC .. [[
#pragma parameter float radius = 3
#pragma parameter float reach = 1
#pragma parameter float heat = 1
#pragma parameter float soot = 0.8
#pragma parameter vec3 colour = 1.0, 0.35, 0.08
#pragma parameter float seed = 1

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, 1.0);
	if (abs(k.N.y) < 0.7) discard;
	vec2 p = k.P.xz / radius;
	float r = length(p), a = atan(p.x, p.y);
	vec3 q = vec3(p * 5.0, seed);
	float warp = LookFbm(q * 0.8) - 0.5;
	vec3 toward;
	vec3 cell = LookCells(vec3(p * 4.2 + warp * 0.9, seed), toward);
	float net = smoothstep(0.10, 0.015, cell.y - cell.x);
	float rays = smoothstep(0.045, 0.005, abs(fract(a / TAU * 9.0 + warp * 0.7 + seed) - 0.5) * r) * step(0.12, r);
	float out_ = reach * (0.80 + 0.45 * LookNoise(vec3(cos(a) * 2.0, sin(a) * 2.0, seed)));
	float live = smoothstep(out_, out_ * 0.55, r);
	float crack = max(net * smoothstep(0.95, 0.35, r / max(out_, 0.01)), rays) * live;
	float dark = smoothstep(out_ * 0.95, out_ * 0.25, r) * soot * (0.55 + 0.6 * LookFbm(q * 2.0));
	float hot = crack * heat;
	vec3 light = mix(colour, vec3(1.0, 0.9, 0.7), clamp(hot * 0.5 - r * 0.6, 0.0, 0.8)) * hot * 4.0;
	light += colour * exp(-r * 7.0) * heat * 1.4;
	float cover = clamp(max(dark, crack), 0.0, 1.0);
	if (cover < 0.01) discard;
	o.Albedo = vec3(0.012);
	o.Roughness = 0.9;
	o.Normal = i.Normal;
	o.Emissive = light;
	o.Alpha = cover * i.Tint.a;
}
]]

-- A wave of pressure: a ball of which only the rim shows.
Shaders.Shock = MAGIC .. [[
#pragma parameter vec3 colour = 0.6, 0.8, 1.0
#pragma parameter float power = 1
#pragma parameter float fade = 1
#pragma parameter float thin = 5

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, 1.0);
	float facing = abs(dot(normalize(k.N), k.V));
	float rim = pow(1.0 - facing, thin) * smoothstep(0.0, 0.12, facing);
	float torn = 0.55 + 0.9 * LookFbm(normalize(k.P) * 5.0 + i.Time * 0.4);
	Shine(o, colour * power, rim * torn * fade * 2.0, i.Tint.a);
}
]]

-- A small sun: grains that boil, dark spots, a white hot face and a rim of flame.
Shaders.Sun = MAGIC .. [[
#pragma parameter float size = 1
#pragma parameter float power = 3
#pragma parameter vec3 hot = 1.0, 0.86, 0.55
#pragma parameter vec3 warm = 1.0, 0.36, 0.06

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	float facing = clamp(dot(normalize(k.N), k.V), 0.0, 1.0);
	vec3 at = k.P * 2.4;
	float slow = LookFbm(at + i.Time * 0.12);
	float grain = LookFbm(at * 2.8 + slow * 2.5 - i.Time * 0.22);
	float lines = pow(1.0 - abs(LookNoise(at * 1.6 + slow * 3.0 + i.Time * 0.1) * 2.0 - 1.0), 4.0);
	float heat = grain * 0.85 + slow * 0.35 + lines * 0.45 - 0.2;
	vec3 colour = mix(warm * 0.55, hot, smoothstep(0.15, 0.85, heat));
	colour = mix(colour, warm * 1.3, pow(1.0 - facing, 2.0));
	LookUnlit(o, colour * power * (0.45 + heat));
	o.Alpha = i.Tint.a;
}
]]

-- A small world. `cold` goes from a crust that still glows at 0 to land, sea and cloud at 1.
Shaders.World = COMMON .. [[
#pragma parameter float cold = 1

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, 1.0);
	vec3 p = normalize(k.P);
	float land = LookFbm(p * 2.3 + 3.0) + 0.35 * (LookFbm(p * 7.0) - 0.5);
	float shore = smoothstep(0.50, 0.53, land);
	float high = smoothstep(0.55, 0.78, land);
	float pole = smoothstep(0.74, 0.84, abs(p.y) + 0.16 * (LookFbm(p * 9.0) - 0.5));
	vec3 ground = mix(vec3(0.10, 0.17, 0.05), vec3(0.27, 0.20, 0.11), smoothstep(0.35, 0.7, LookFbm(p * 4.0 + 9.0)));
	ground = mix(ground, vec3(0.36, 0.33, 0.30), high);
	vec3 sea = mix(vec3(0.010, 0.055, 0.14), vec3(0.03, 0.22, 0.28), smoothstep(0.40, 0.52, land));
	vec3 colour = mix(mix(sea, ground, shore), vec3(0.85, 0.90, 0.95), pole);
	vec3 drift = p + vec3(i.Time * 0.02, 0.0, 0.0);
	float cloud = smoothstep(0.52, 0.72, LookFbm(drift * vec3(2.6, 5.0, 2.6) + 0.8 * LookFbm(drift * 3.0)));
	colour = mix(colour, vec3(0.9), cloud * smoothstep(0.6, 1.0, cold));
	vec3 toward;
	vec3 cell = LookCells(p * 5.0 + 0.4 * LookFbm(p * 6.0), toward);
	float crack = smoothstep(0.16, 0.01, cell.y - cell.x);
	float left = 1.0 - cold;
	float melt = smoothstep(1.05 - left * 1.25, 1.35 - left * 1.25, LookFbm(p * 3.4 + 20.0) + 0.35 * crack);
	vec3 crust = vec3(0.022, 0.018, 0.018);
	o.Albedo = mix(crust, colour, smoothstep(0.35, 0.95, cold));
	o.Roughness = mix(0.9, 0.25, (1.0 - shore) * (1.0 - cloud) * (1.0 - pole) * cold);
	o.Normal = normalize(i.Normal);
	float facing = clamp(dot(o.Normal, i.View), 0.0, 1.0);
	// It has a day side of its own, so its shape reads in the night.
	float day = clamp(dot(o.Normal, normalize(vec3(-0.5, 0.75, 0.2))) * 0.8 + 0.35, 0.02, 1.0);
	o.Emissive = o.Albedo * day * 0.75 * smoothstep(0.35, 0.95, cold) + vec3(0.25, 0.5, 1.0) * pow(1.0 - facing, 3.0) * day * 0.7 * cold;
	o.Emissive += mix(vec3(1.0, 0.18, 0.02), vec3(1.0, 0.62, 0.22), melt * crack) * (melt * 2.4 + crack * left * 2.0) * smoothstep(0.0, 0.2, left);
	o.Alpha = i.Tint.a;
}
]]

-- Rings of ice and dust round the small world, on a flat part.
Shaders.Rings = MAGIC .. [[
#pragma parameter float radius = 1
#pragma parameter float fade = 1

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, 1.0);
	if (abs(k.N.y) < 0.7) discard;
	float r = length(k.P.xz) / radius;
	if (r > 1.0 || r < 0.46) discard;
	float bands = LookFbm(vec3(r * 26.0, 1.0, 2.0)) * 0.7 + LookFbm(vec3(r * 90.0, 4.0, 2.0)) * 0.4;
	float gap = smoothstep(0.0, 0.012, abs(r - 0.80) - 0.012);
	float ice = smoothstep(0.55, 0.9, LookNoise(k.P * 60.0));
	float cover = smoothstep(0.30, 0.65, bands) * gap * smoothstep(0.46, 0.52, r) * smoothstep(1.0, 0.96, r) * fade;
	vec3 colour = mix(vec3(0.62, 0.48, 0.34), vec3(0.78, 0.86, 1.0), smoothstep(0.5, 1.0, r)) * (0.5 + 0.7 * ice);
	Shine(o, colour * 0.9, cover * 0.8, i.Tint.a);
}
]]

-- Nothing: a ball that gives no light back, with a hair of light at its rim.
Shaders.Void = MAGIC .. [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, 1.0);
	float facing = clamp(dot(normalize(k.N), k.V), 0.0, 1.0);
	LookUnlit(o, vec3(1.0, 0.72, 0.42) * smoothstep(0.30, 0.02, facing) * 2.2);
	o.Alpha = i.Tint.a;
}
]]

-- One wing of a moth of light, on a flat part whose X runs from the body to the tip and +Z forward. Fore wing and hind wing,
-- veins, a hem of dust and two eyes.
Shaders.Wing = MAGIC .. [[
#pragma parameter float side = 1
#pragma parameter float size = 1
#pragma parameter float fade = 1
#pragma parameter float power = 1

// How far inside a petal that starts at the body: its tip lies at `turn`, `tall` long and `wide` broad.
float Petal(vec2 p, float turn, float tall, float wide) {
	vec2 q = vec2(p.x * cos(turn) + p.y * sin(turn), -p.x * sin(turn) + p.y * cos(turn));
	float along = clamp(q.x / tall, 0.0, 1.0);
	float broad = wide * pow(along, 0.55) * sqrt(max(1.0 - pow(along, 5.0), 0.0));
	return min(broad - abs(q.y - 0.05 * sin(along * 3.0)), min(q.x, tall - q.x) * 1.5);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, 1.0);
	if (abs(k.N.y) < 0.7) discard;
	vec2 p = vec2(k.P.x * side + size * 0.5, k.P.z) / size;
	float flutter = 0.012 * sin(p.x * 22.0 + p.y * 17.0);
	float fore = Petal(p, 0.50, 0.99, 0.25) + flutter, hind = Petal(p, -0.62, 0.76, 0.26) + flutter * 1.6;
	float in_ = max(fore, hind);
	float pixel = max(length(dFdx(p)), length(dFdy(p)));
	if (in_ < -pixel) discard;
	bool front = fore > hind - 0.03;
	float turn = front ? 0.50 : -0.62, tall = front ? 0.99 : 0.76;
	float a = atan(p.y, max(p.x, 1e-3)) - turn, r = length(p);
	float hem = smoothstep(0.050, 0.0, in_);
	float vein = smoothstep(0.075 + pixel * 6.0, 0.0, abs(fract(a * (front ? 8.0 : 7.0) + 0.5 + 0.10 * sin(r * 7.0)) - 0.5) * 2.0 * r) * smoothstep(0.02, 0.3, r);
	float cross_ = Stroke(abs(fract(r * 5.0 / tall + 0.18 * cos(a * 6.0)) - 0.5) - 0.02, 0.03, pixel * 5.0) * 0.35;
	vec2 eyeAt = front ? vec2(0.60, 0.34) : vec2(0.43, -0.29);
	float d = length(p - eyeAt);
	float eye = Stroke(d - 0.066, 0.006, pixel) + 0.6 * Stroke(d - 0.046, 0.004, pixel) + smoothstep(0.024 + pixel, 0.004, d);
	float dust = smoothstep(0.55, 0.95, LookNoise(vec3(p * 46.0, i.Time * 0.6))) * (0.4 + hem);
	float sheen = LookFbm(vec3(p * 5.0, i.Time * 0.25));
	vec3 body = mix(vec3(0.16, 0.46, 1.0), vec3(0.95, 0.36, 0.78), smoothstep(0.25, 0.95, r + (sheen - 0.5) * 0.7));
	body = mix(body, vec3(1.0, 0.80, 0.42), eye * 0.7 + 0.35 * hem * sheen);
	float light = 0.16 + 0.30 * sheen + vein * 0.75 + cross_ + hem * 0.9 + eye * 1.1 + dust * 1.3 + 0.8 * exp(-r * 7.0);
	float cover = clamp(0.16 + 0.22 * sheen + vein * 0.5 + hem * 0.6 + eye + dust * 0.6, 0.0, 1.0) * smoothstep(-pixel, pixel, in_);
	Shine(o, body * light * power * 1.4, cover * fade, i.Tint.a);
}
]]

-- The air that shines round a sun: a ball `wide` times as wide as the sun in its middle.
Shaders.Halo = MAGIC .. [[
#pragma parameter vec3 colour = 1.0, 0.62, 0.26
#pragma parameter float power = 1
#pragma parameter float wide = 4

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, 1.0);
	float facing = dot(normalize(k.N), k.V);
	if (facing <= 0.0) discard;
	float off = sqrt(max(1.0 - facing * facing, 0.0));
	float past = max(off - 0.9 / wide, 0.0) / (1.0 - 0.9 / wide);
	float air = (0.75 * exp(-past * 9.0) + 0.25 * exp(-past * 3.0)) * (1.0 - past) * (1.0 - past);
	Shine(o, mix(colour, vec3(1.0, 0.92, 0.75), exp(-past * 12.0)) * power * (0.35 + air), air * mix(0.12, 1.0, smoothstep(0.78 / wide, 1.02 / wide, off)), i.Tint.a);
}
]]

return Shaders
