--!strict
-- What the stage is painted with. All of it is worked out in the shaders, without pictures.

local Shaders = {}

-- Patches of four colours as an army paints them, with worn and muddy places.
local CAMO = [[
#include "engine/look"
vec3 Camo(vec3 p) {
	vec3 q = p * 0.42 + 0.35 * vec3(LookNoise(p * 0.9), LookNoise(p * 0.9 + 9.0), LookNoise(p * 0.9 + 17.0));
	float a = LookNoise(q * 1.6), b = LookNoise(q * 1.9 + 31.0), c = LookNoise(q * 2.4 + 57.0);
	vec3 paint = vec3(0.105, 0.110, 0.045);
	paint = mix(paint, vec3(0.170, 0.125, 0.060), smoothstep(0.52, 0.535, a));
	paint = mix(paint, vec3(0.040, 0.050, 0.024), smoothstep(0.55, 0.565, b));
	return mix(paint, vec3(0.018, 0.017, 0.013), smoothstep(0.62, 0.635, c));
}
]]

-- Boards painted over, scuffed by boots and a little wet, so that lamps and fire lie on them.
Shaders.Deck = CAMO
	.. [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 p = i.WorldPosition;
	float scuff = LookFbm(vec3(p.x * 1.3, p.y, p.z * 4.0));
	vec2 sheet = abs(fract(vec2(p.x / 2.44, p.z / 1.22)) - 0.5);
	float seam = smoothstep(0.494, 0.4985, max(sheet.x, sheet.y * 0.99));
	o.Albedo = Camo(p * 1.7) * (0.12 + 0.62 * scuff * scuff + 0.25 * LookFbm(p * 7.0)) * (1.0 - 0.75 * seam);
	float wet = smoothstep(0.42, 0.62, LookFbm(p * 0.55 + 3.0));
	o.Roughness = mix(0.46, 0.13, wet) + 0.12 * scuff + seam * 0.3;
}
]]

-- Cloth over the front of the stage and the risers.
Shaders.Camo = CAMO
	.. [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	o.Albedo = Camo(i.WorldPosition * 1.15) * (0.65 + 0.6 * LookFbm(i.WorldPosition * 3.0));
	o.Roughness = 0.88;
}
]]

-- Painted steel of the tank: worn to the metal on its edges, mud below.
Shaders.Steel = CAMO
	.. [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 p = i.WorldPosition;
	float rust = smoothstep(0.52, 0.68, LookFbm(p * 2.6)), chip = smoothstep(0.62, 0.66, LookFbm(p * 9.0));
	vec3 c = Camo(p * 0.9) * (0.8 + 0.4 * LookFbm(p * 5.0));
	c = mix(c, vec3(0.095, 0.036, 0.014), rust * 0.55);
	c = mix(c, vec3(0.22, 0.20, 0.18), chip * 0.7);
	float mud = smoothstep(3.1, 1.9, p.y + LookFbm(p * 2.0) * 0.9);
	o.Albedo = mix(c, vec3(0.055, 0.040, 0.026), mud);
	o.Metalness = chip * 0.8 * (1.0 - mud);
	o.Roughness = mix(0.55, 0.92, mud) - 0.2 * chip;
}
]]

-- Bare metal: trusses, tracks, chains, stands. The part's own colour darkens it.
Shaders.Metal = [[
#pragma parameter float Rough = 0.38
#include "engine/look"
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	float worn = LookFbm(i.WorldPosition * 4.0);
	o.Albedo = i.Tint.rgb * (0.45 + 0.6 * worn);
	o.Metalness = 0.9;
	o.Roughness = clamp(Rough + 0.3 * (worn - 0.4), 0.12, 1.0);
}
]]

Shaders.Plain = [[
#pragma parameter float Rough = 0.8
void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = i.Tint.rgb; o.Roughness = Rough; }
]]

-- Jute sacks full of sand.
Shaders.Sack = [[
#include "engine/look"
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 p = i.WorldPosition;
	float weave = 0.8 + 0.2 * sin(p.x * 420.0) * sin(p.y * 420.0 + p.z * 300.0);
	o.Albedo = mix(vec3(0.20, 0.155, 0.095), vec3(0.10, 0.085, 0.055), LookFbm(p * 2.2)) * weave * (0.7 + 0.5 * LookFbm(p * 7.0));
	o.Roughness = 0.95;
}
]]

-- The field: grass trodden to mud, straw and cups.
Shaders.Field = [[
#include "engine/look"
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 p = i.WorldPosition;
	float wide = LookFbm(p * 0.22), fine = LookFbm(p * 3.1);
	vec3 c = mix(vec3(0.036, 0.028, 0.018), vec3(0.030, 0.042, 0.014), smoothstep(0.45, 0.6, wide));
	o.Albedo = c * (0.5 + fine);
	o.Roughness = mix(0.55, 0.95, smoothstep(0.35, 0.5, wide));
}
]]

-- The wall of light behind the band. `Scene` is the kind of the section, `Beat` the beats of the song, and the levels
-- its loudness and drums.
Shaders.Wall = [[
#pragma parameter vec4 Now = 0.0, 0.0, 0.0, 0.0
#pragma parameter float Scene = 0.0
#pragma parameter float Beat = 0.0
#pragma parameter float Glow = 1.0
#pragma parameter float Aspect = 3.0
#include "engine/look"
// The sign of the band: an atom of three rings with a sword through it.
float Ring(vec2 p, float a) {
	vec2 q = vec2(p.x * cos(a) + p.y * sin(a), p.y * cos(a) - p.x * sin(a));
	float e = length(q / vec2(0.90, 0.33));
	return abs(e - 1.0) * e / length(q / vec2(0.81, 0.1089));
}
float Sign(vec2 p) {
	float rings = min(Ring(p, 1.5708), min(Ring(p, 2.618), Ring(p, 0.5236)));
	float line = smoothstep(0.045, 0.033, rings);
	float blade = smoothstep(0.010, 0.0, abs(p.x) - 0.050 * smoothstep(1.06, 0.80, p.y)) * step(-0.62, p.y) * step(p.y, 1.06);
	float guard = smoothstep(0.012, 0.0, max(abs(p.y + 0.50) - 0.042, abs(p.x) - 0.30));
	float grip = smoothstep(0.012, 0.0, max(abs(p.y + 0.72) - 0.22, abs(p.x) - 0.034)) + smoothstep(0.012, 0.0, length(p + vec2(0.0, 0.97)) - 0.07);
	return clamp(line + blade + guard + grip, 0.0, 1.0);
}
// Six small lights that run along the rings.
float Runs(vec2 p, float beat) {
	float sum = 0.0;
	for (int k = 0; k < 6; ++k) {
		float a = 0.5236 + 1.0472 * float(k % 3), t = beat * 0.7854 * (k < 3 ? 1.0 : -1.0) + float(k) * 1.9;
		vec2 q = vec2(cos(t) * 0.90, sin(t) * 0.33);
		sum += exp(-length(p - vec2(q.x * cos(a) - q.y * sin(a), q.x * sin(a) + q.y * cos(a))) * 26.0);
	}
	return sum;
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec2 uv = i.MeshUV;
	vec2 p = (uv - 0.5) * vec2(Aspect, 1.0) * 2.0;
	float kick = Now.x, snare = Now.y, level = Now.z, crash = Now.w;
	// Smoke and embers that rise, hotter when the song is louder.
	vec2 q = vec2(p.x * 0.9, p.y * 0.8 - i.Time * 0.35);
	float warp = LookFbm(vec3(q * 1.3, i.Time * 0.12));
	float fire = LookFbm(vec3(q * 1.8 + warp * 1.5, i.Time * 0.2 + 4.0));
	float hot = smoothstep(0.38, 0.85, fire + 0.25 * level - uv.y * 0.30);
	vec3 flames = vec3(1.0, 0.20, 0.02) * hot * 0.9 + vec3(1.0, 0.65, 0.2) * pow(hot, 3.0);
	vec3 c = vec3(0.0);
	float s = Scene;
	if (s < 0.5) {            // the watch: a red dusk and the sign that comes out of it
		c = vec3(0.45, 0.03, 0.01) * smoothstep(0.75, 0.0, uv.y) * (0.5 + warp);
		c += vec3(1.0, 0.25, 0.05) * Sign(p * 1.18) * smoothstep(0.35, 0.65, warp + 0.35 * level);
	} else if (s < 1.5) {     // the fanfare and the solos: the sign before fire
		c = flames * 0.8;
		c = mix(c, vec3(1.0, 0.72, 0.36) * (0.8 + 1.2 * kick), Sign(p * (1.16 - 0.05 * kick)));
		c += vec3(1.0, 0.85, 0.6) * Runs(p * 1.16, Beat) * 2.5;
	} else if (s < 2.5) {     // the verse: rain over a black ridge with one lantern
		float ridge = 0.20 + 0.10 * LookNoise(vec3(p.x * 1.1, 3.0, 0.0)) + 0.03 * LookNoise(vec3(p.x * 6.0, 1.0, 0.0));
		c = mix(vec3(0.02, 0.05, 0.12), vec3(0.20, 0.10, 0.05), exp(-uv.y * 3.0)) * (0.5 + warp);
		float lane = floor((p.x + uv.y * 0.12) * 90.0), chance = fract(sin(lane * 91.7) * 4375.5);
		float drop = fract(uv.y * 1.6 + i.Time * (1.6 + chance) + chance * 9.0);
		c += vec3(0.16, 0.21, 0.30) * smoothstep(0.80, 1.0, drop) * step(0.5, chance) * smoothstep(0.5, 0.1, abs(fract((p.x + uv.y * 0.12) * 90.0) - 0.5));
		c *= step(ridge, uv.y);
		c += vec3(1.0, 0.5, 0.14) * exp(-length((p - vec2(0.9, ridge * 2.0 - 0.96)) * vec2(1.0, 1.0)) * 9.0) * (1.4 + 0.5 * sin(i.Time * 7.0) * warp);
	} else if (s < 3.5) {     // the fires are lit: beacons on a ridge, one after another over eight bars
		float ridge = 0.16 + 0.12 * LookNoise(vec3(p.x * 0.9, 7.0, 0.0)) + 0.02 * LookNoise(vec3(p.x * 7.0, 2.0, 0.0));
		float part = fract(Beat * 0.03125) * 9.0 + 1.0, glow = 0.0;
		for (int k = 0; k < 9; ++k) {
			float lit = clamp((part - float(k)) * 1.6, 0.0, 1.0);
			if (lit <= 0.0) { continue; }
			// From the middle out, first to one side and then to the other.
			float x = (k % 2 == 0 ? 1.0 : -1.0) * float((k + 1) / 2) * Aspect * 0.21;
			float foot = 0.16 + 0.12 * LookNoise(vec3(x * 0.9, 7.0, 0.0));
			float tall = (0.42 + 0.14 * kick + 0.10 * fract(float(k) * 0.618)) * lit;
			vec2 at = vec2(p.x - x, uv.y - foot + 0.015) / tall;
			float lick = LookFbm(vec3(at.x * 2.2 + float(k) * 3.7, at.y * 2.6 - i.Time * 2.4, i.Time * 0.6)) - 0.5;
			at.x += lick * 0.75 * clamp(at.y + 0.1, 0.0, 1.0);
			float wide = 0.34 * pow(clamp(1.0 - at.y, 0.0, 1.0), 0.8) * smoothstep(-0.06, 0.16, at.y);
			float body = smoothstep(wide, wide * 0.25, abs(at.x)) * step(0.001, wide);
			c += vec3(1.0, 0.26, 0.03) * body * 1.1 + vec3(1.0, 0.72, 0.28) * pow(body, 3.0) * (1.0 - 0.7 * at.y);
			glow += lit * exp(-length(vec2(p.x - x, (uv.y - foot) * 1.5)) * 2.6);
		}
		c += vec3(0.55, 0.13, 0.02) * glow * (0.35 + 0.8 * warp) * (0.8 + 0.5 * snare);
		c *= mix(0.06, 1.0, smoothstep(ridge - 0.008, ridge + 0.004, uv.y));
	} else if (s < 4.5) {     // the chorus: the sign with fire going out from it
		// Rings of fire run outward on every beat behind the sign, and sparks fly before them.
		float r = length(p * vec2(0.62, 1.0)) + (warp - 0.5) * 0.35;
		float wave = 0.0;
		for (int k = 0; k < 3; ++k) {
			float age = fract(Beat * 0.5) + float(k);
			float far = age * 0.95;
			wave += exp(-pow((r - far) / 0.11, 2.0)) * exp(-age * 0.75);
		}
		c = vec3(1.0, 0.24, 0.02) * wave * (0.55 + fire) * 1.3 + vec3(1.0, 0.62, 0.2) * pow(wave * fire * 1.5, 2.0);
		c += flames * smoothstep(0.75, 0.0, uv.y) * 0.8;
		c += vec3(0.20, 0.02, 0.0) * (0.4 + warp);
		c = mix(c, vec3(1.0, 0.74, 0.38) * (0.9 + 1.1 * snare), Sign(p * (1.14 - 0.05 * kick)));
		c += vec3(1.0, 0.9, 0.7) * Runs(p * 1.14, Beat * 2.0) * 3.0;
	} else {                  // lights: a night sky with sparks going up
		c = vec3(0.01, 0.02, 0.07) * (0.6 + warp);
		vec2 g = vec2(p.x * 9.0, p.y * 9.0 - i.Time * 0.8), f = fract(g) - 0.5;
		float n = fract(sin(dot(floor(g), vec2(12.99, 78.23))) * 43758.5);
		c += vec3(1.0, 0.62, 0.28) * smoothstep(0.12, 0.0, length(f - (n - 0.5) * 0.6)) * step(0.82, n) * (0.5 + 0.5 * sin(i.Time * 3.0 + n * 40.0));
	}
	c += vec3(1.0, 0.8, 0.55) * crash * 0.35;
	// Cells of light, as one sees them from close by.
	vec2 cell = fract(i.WorldPosition.xy * 26.0) - 0.5;
	float near = smoothstep(0.013, 0.005, length(fwidth(i.WorldPosition.xy)));
	c *= mix(1.0, smoothstep(0.5, 0.2, length(cell)) * 2.0, near);
	o.Albedo = vec3(0.006); o.Roughness = 0.5;
	o.Emissive = c * Glow;
}
]]

-- Banners: the same sign on heavy cloth.
Shaders.Banner = [[
#include "engine/look"
#pragma parameter float Aspect = 0.3
// The sign of the band: an atom of three rings with a sword through it.
float Ring(vec2 p, float a) {
	vec2 q = vec2(p.x * cos(a) + p.y * sin(a), p.y * cos(a) - p.x * sin(a));
	float e = length(q / vec2(0.90, 0.33));
	return abs(e - 1.0) * e / length(q / vec2(0.81, 0.1089));
}
float Sign(vec2 p) {
	float rings = min(Ring(p, 1.5708), min(Ring(p, 2.618), Ring(p, 0.5236)));
	float line = smoothstep(0.045, 0.033, rings);
	float blade = smoothstep(0.010, 0.0, abs(p.x) - 0.050 * smoothstep(1.06, 0.80, p.y)) * step(-0.62, p.y) * step(p.y, 1.06);
	float guard = smoothstep(0.012, 0.0, max(abs(p.y + 0.50) - 0.042, abs(p.x) - 0.30));
	float grip = smoothstep(0.012, 0.0, max(abs(p.y + 0.72) - 0.22, abs(p.x) - 0.034)) + smoothstep(0.012, 0.0, length(p + vec2(0.0, 0.97)) - 0.07);
	return clamp(line + blade + guard + grip, 0.0, 1.0);
}
void Vertex(inout VertexInput v) {
	float loose = 1.0 - v.UV.y;
	v.Position.z += loose * 0.16 * sin(v.Time * 1.3 + v.UV.y * 5.0 + v.Origin.x) + 0.05 * loose * sin(v.Time * 3.1 + v.UV.x * 6.0);
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec2 p = (i.MeshUV - vec2(0.5, 0.62)) * vec2(1.0, 1.0 / Aspect) * 2.6;
	float fold = 0.8 + 0.2 * sin(i.MeshUV.x * 24.0 + LookNoise(i.WorldPosition) * 4.0);
	float edge = step(0.45, abs(i.MeshUV.x - 0.5)) * step(abs(i.MeshUV.x - 0.5), 0.475);
	o.Albedo = mix(vec3(0.016, 0.015, 0.014), vec3(0.62, 0.40, 0.13), max(Sign(p), edge)) * fold;
	o.Roughness = 0.9;
	o.Emissive = o.Albedo * 0.10;
}
]]

return Shaders
