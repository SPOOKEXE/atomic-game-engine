--!strict
-- What the kit's meshes wear: sixteen painted surfaces, and one shader that lays them on.
--
-- The surfaces are painted on the graphics card by one compute kernel as the demo loads, colour and height in
-- one picture, slope, roughness and shade in another. They are read as two texture arrays, because an array gets
-- its smaller sizes made by the renderer and a single picture a script made does not: that one shimmers.
--
-- The shader takes a mesh by its three sides, so nothing needs texture coordinates, and lets moss gather on
-- what faces up. `PAINT` blends four surfaces by the first attribute, for ground. `ALONG` follows the mesh's own
-- coordinates, for bark, planks and rope.

local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

local Skins = {}

local SIDE = 1024
local SHADER = "TuftSkin"

-- The order is that of `Paint` in the kernel. `Mean` stands in until the pictures are there.
local LAYERS = {
	"Moss",
	"Soil",
	"Path",
	"Turf",
	"CliffWarm",
	"CliffGrey",
	"Stone",
	"Redwood",
	"Oak",
	"Stones",
	"Twigs",
	"Planks",
	"Rope",
	"Canvas",
	"Cave",
	"Sand",
}
local INDEX: { [string]: number } = {}
for index, name in LAYERS do
	INDEX[name] = index - 1
end

local KERNEL = [==[#version 450
layout(set = 2, binding = 0, std140) uniform ComputeParameters {
	uvec4 Dispatch;
	uvec4 Buffers[32];
} computeParameters;
layout(local_size_x = 64) in;
layout(set = 0, binding = 0, std430) readonly buffer Ask { uint Data[]; } ask;
#ifdef FINISH
layout(set = 0, binding = 1, std430) readonly buffer Work { vec4 Data[]; } work;
layout(set = 1, binding = 0, std430) writeonly buffer Skin { uint Data[]; } skin;
layout(set = 1, binding = 1, std430) writeonly buffer Relief { uint Data[]; } relief;
#else
layout(set = 1, binding = 0, std430) writeonly buffer Work { vec4 Data[]; } work;
#endif

float Hash(ivec2 at, int seed) {
	uint h = uint(at.x) * 0x8da6b343u ^ uint(at.y) * 0xd8163841u ^ uint(seed) * 0xcb1ab31fu;
	h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12; h *= 0x297a2d39u; h ^= h >> 15;
	return float(h) / 4294967295.0;
}
vec2 Hash2(ivec2 at, int seed) { return vec2(Hash(at, seed), Hash(at, seed + 101)); }
ivec2 Wrap(ivec2 at, ivec2 period) { return ((at % period) + period) % period; }

// Everything below repeats over the tile: `cells` is how many of its cells fit across and down.
float Noise(vec2 uv, ivec2 cells, int seed) {
	vec2 p = uv * vec2(cells);
	ivec2 c = ivec2(floor(p));
	vec2 f = p - vec2(c);
	vec2 s = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
	float v[4];
	for (int k = 0; k < 4; ++k) {
		ivec2 o = ivec2(k & 1, k >> 1);
		float turn = Hash(Wrap(c + o, cells), seed) * 6.2831853;
		v[k] = dot(vec2(cos(turn), sin(turn)), f - vec2(o));
	}
	return mix(mix(v[0], v[1], s.x), mix(v[2], v[3], s.x), s.y) * 1.5;
}
float Fbm(vec2 uv, ivec2 cells, int octaves, int seed) {
	float sum = 0.0, size = 0.5;
	for (int k = 0; k < octaves; ++k) {
		sum += Noise(uv, cells, seed + k * 7) * size;
		cells *= 2;
		size *= 0.5;
	}
	return sum;
}
float Ridge(vec2 uv, ivec2 cells, int octaves, int seed) {
	float sum = 0.0, size = 0.5;
	for (int k = 0; k < octaves; ++k) {
		sum += (1.0 - abs(Noise(uv, cells, seed + k * 7)) * 2.0) * size;
		cells *= 2;
		size *= 0.5;
	}
	return clamp(sum, 0.0, 1.0);
}
// The nearest and the second nearest point, and the nearest one's own number.
vec3 Cells(vec2 uv, ivec2 cells, int seed) {
	vec2 p = uv * vec2(cells);
	ivec2 c = ivec2(floor(p));
	vec3 best = vec3(9.0, 9.0, 0.0);
	for (int y = -1; y <= 1; ++y)
		for (int x = -1; x <= 1; ++x) {
			ivec2 at = c + ivec2(x, y);
			vec2 way = vec2(at) + 0.1 + 0.8 * Hash2(Wrap(at, cells), seed) - p;
			float d = length(way);
			if (d < best.x) best = vec3(d, best.x, Hash(Wrap(at, cells), seed + 55));
			else if (d < best.y) best.y = d;
		}
	return best;
}
// Round stones that do not touch: height in x, the stone's own number in y.
vec2 Pebbles(vec2 uv, ivec2 cells, int seed, float share, vec2 squash) {
	vec2 p = uv * vec2(cells);
	ivec2 c = ivec2(floor(p));
	vec2 best = vec2(0.0);
	for (int y = -1; y <= 1; ++y)
		for (int x = -1; x <= 1; ++x) {
			ivec2 at = c + ivec2(x, y), own = Wrap(at, cells);
			float number = Hash(own, seed + 9);
			if (Hash(own, seed + 31) > share) continue;
			vec2 way = p - (vec2(at) + 0.25 + 0.5 * Hash2(own, seed));
			float turn = number * 6.28;
			way = mat2(cos(turn), sin(turn), -sin(turn), cos(turn)) * way / squash;
			float round_ = atan(way.y, way.x);
			float bend = 1.0 + 0.09 * sin(round_ * 2.0 + number * 40.0) + 0.05 * sin(round_ * 3.0 + number * 90.0) + 0.03 * sin(round_ * 5.0 + number * 17.0);
			float d = length(way) / (mix(0.24, 0.5, Hash(own, seed + 77)) * bend);
			if (d >= 1.0) continue;
			float h = pow(1.0 - d * d, 0.42) * mix(0.55, 1.0, number);
			if (h > best.x) best = vec2(h, fract(number * 7.13));
		}
	return best;
}
// Lines strewn about, as needles, straw or twigs: height in x, the line's own number in y, how far along it in z.
vec3 Straws(vec2 uv, ivec2 cells, int seed, float reach, float wide, float spread, float lean) {
	vec2 p = uv * vec2(cells);
	ivec2 c = ivec2(floor(p));
	vec3 best = vec3(0.0);
	for (int y = -2; y <= 2; ++y)
		for (int x = -2; x <= 2; ++x) {
			ivec2 at = c + ivec2(x, y), own = Wrap(at, cells);
			vec2 way = p - (vec2(at) + Hash2(own, seed));
			float number = Hash(own, seed + 13);
			float turn = lean + (Hash(own, seed + 21) - 0.5) * spread;
			float along = way.x * cos(turn) + way.y * sin(turn);
			float across = -way.x * sin(turn) + way.y * cos(turn);
			across += (number - 0.5) * 0.35 * along * along / max(reach, 0.2);
			float girth = wide * mix(0.6, 1.25, number) * (1.0 - 0.45 * abs(along) / reach);
			float d = abs(across) / girth;
			if (abs(along) > reach || d >= 1.0) continue;
			float h = sqrt(1.0 - d * d) * 0.35 + fract(number * 5.7) * 0.65;
			if (h > best.x) best = vec3(h, number, along / reach);
		}
	return best;
}

vec3 Between(vec3 a, vec3 b, vec3 c, float t) {
	return t < 0.5 ? mix(a, b, t * 2.0) : mix(b, c, t * 2.0 - 1.0);
}

// Broken faces: every cell is a flat chip with its own tilt, so faces meet in steps and edges. Height about
// zero in x, the chip's own number in y, how near its edge in z.
vec3 Facets(vec2 uv, ivec2 cells, int seed, float tilt) {
	vec2 p = uv * vec2(cells);
	ivec2 c = ivec2(floor(p));
	float first = 9.0, second = 9.0;
	vec2 to = vec2(0.0);
	ivec2 own = ivec2(0);
	for (int y = -1; y <= 1; ++y)
		for (int x = -1; x <= 1; ++x) {
			ivec2 at = c + ivec2(x, y);
			vec2 way = p - (vec2(at) + 0.08 + 0.84 * Hash2(Wrap(at, cells), seed));
			float d = abs(way.x) * 0.55 + length(way) * 0.6;
			if (d < first) {
				second = first;
				first = d;
				to = way;
				own = Wrap(at, cells);
			} else if (d < second) second = d;
		}
	float number = Hash(own, seed + 55);
	vec2 lean = Hash2(own, seed + 66) - 0.5;
	return vec3((number - 0.5) + dot(to, lean) * tilt, number, second - first);
}

// Bedded rock: layers that step out along v, broken into chips.
vec4 Cliff(vec2 uv, vec3 dark, vec3 middle, vec3 pale, int seed) {
	vec2 bent = uv + vec2(0.03 * Fbm(uv, ivec2(3), 4, seed + 1), 0.045 * Fbm(uv, ivec2(2, 3), 4, seed + 2));
	vec3 block = Facets(bent, ivec2(3, 6), seed + 3, 0.9);
	vec3 chip = Facets(bent + 0.015 * vec2(block.y, block.y * 3.0), ivec2(8, 17), seed + 5, 1.1);
	vec3 flake = Facets(bent + 0.03 * chip.y, ivec2(19, 43), seed + 7, 1.0);
	float bed = Fbm(bent, ivec2(1, 13), 3, seed + 6);
	float grain = Fbm(uv, ivec2(26), 5, seed + 8);
	// Thin beds with a ledge under each, uneven from place to place.
	float layer = fract(bent.y * 7.0 + 0.35 * Fbm(uv, ivec2(2, 3), 3, seed + 20));
	float ledge = smoothstep(0.0, 0.12, layer) * smoothstep(1.0, 0.55, layer) * smoothstep(-0.25, 0.3, Noise(uv, ivec2(3, 4), seed + 21));
	float edge = 1.0 - 0.3 * smoothstep(0.1, 0.0, block.z);
	float h = 0.36 + block.x * 0.42 + chip.x * 0.24 + flake.x * 0.11 + bed * 0.3 + grain * 0.2 + ledge * 0.22;
	h *= edge;
	float stain = Fbm(uv, ivec2(6, 2), 5, seed + 12);
	float tone = clamp(h * 0.75 + stain * 0.6 + (chip.y - 0.5) * 0.18 + bed * 0.35 + 0.1, 0.0, 1.0);
	vec3 colour = Between(dark, middle, pale, tone) * (0.7 + 0.5 * clamp(h + grain, 0.0, 1.0));
	return vec4(colour, clamp(h, 0.0, 1.0));
}

// Colour in linear light, and height.
vec4 Paint(int layer, vec2 uv) {
	if (layer == 0) { // Moss: cushions of small stars
		float lump = Fbm(uv, ivec2(6), 4, 1);
		vec2 bent = uv + 0.012 * vec2(Noise(uv, ivec2(20), 3), Noise(uv, ivec2(20), 4));
		vec3 tuft = Cells(bent, ivec2(22), 5);
		vec3 star = Cells(bent + 0.004 * vec2(Noise(uv, ivec2(90), 10), Noise(uv, ivec2(90), 12)), ivec2(88), 6);
		float round_ = sqrt(max(1.0 - star.x * star.x * 1.5, 0.0));
		float h = clamp(0.2 + lump * 0.55 + (0.6 - tuft.x) * 0.5 + round_ * (0.2 + 0.2 * star.z) + Fbm(uv, ivec2(150), 2, 8) * 0.16, 0.0, 1.0);
		vec3 colour = Between(vec3(0.008, 0.016, 0.006), vec3(0.028, 0.045, 0.012), vec3(0.082, 0.103, 0.026), clamp(h * 0.95 + (tuft.z - 0.5) * 0.25 + (star.z - 0.5) * 0.3, 0.0, 1.0));
		colour = mix(colour, vec3(0.13, 0.105, 0.03) * (0.4 + h), smoothstep(0.05, 0.4, Fbm(uv, ivec2(9), 4, 9)) * 0.16);
		return vec4(colour, h);
	}
	if (layer == 1) { // Soil: dark humus under needles and small twigs
		float lump = Fbm(uv, ivec2(5), 5, 11);
		float grain = Fbm(uv, ivec2(60), 3, 12);
		float h = 0.3 + lump * 0.35 + grain * 0.16;
		vec3 colour = mix(vec3(0.016, 0.010, 0.006), vec3(0.062, 0.038, 0.021), clamp(h * 1.3 + grain * 0.6, 0.0, 1.0));
		vec3 needle = Straws(uv, ivec2(34), 13, 1.5, 0.075, 6.28, 0.0);
		if (needle.x > 0.0) {
			colour = Between(vec3(0.05, 0.024, 0.010), vec3(0.125, 0.057, 0.021), vec3(0.19, 0.115, 0.05), needle.y) * (0.45 + 0.75 * needle.x);
			h += needle.x * 0.16;
		}
		vec3 twig = Straws(uv, ivec2(8), 14, 1.4, 0.045, 6.28, 0.0);
		if (twig.x > 0.0 && twig.y > 0.45) {
			colour = mix(vec3(0.045, 0.029, 0.019), vec3(0.11, 0.08, 0.055), Noise(uv, ivec2(120), 15) + 0.5) * (0.4 + 0.8 * twig.x);
			h += 0.12 + twig.x * 0.25;
		}
		return vec4(colour, clamp(h, 0.0, 1.0));
	}
	if (layer == 2) { // Path: trodden earth with pebbles in it
		float lump = Fbm(uv, ivec2(4), 5, 21);
		float grain = Fbm(uv, ivec2(90), 3, 22);
		float h = 0.3 + lump * 0.3 + grain * 0.12;
		vec3 colour = Between(vec3(0.036, 0.022, 0.014), vec3(0.086, 0.055, 0.035), vec3(0.150, 0.102, 0.067), clamp(0.5 + lump * 1.1 + grain * 0.7, 0.0, 1.0));
		for (int k = 0; k < 4; ++k) {
			ivec2 cells = ivec2(k == 0 ? 7 : k == 1 ? 17 : k == 2 ? 37 : 71);
			vec2 stone = Pebbles(uv, cells, 23 + k * 5, k == 0 ? 0.24 : 0.42, vec2(1.0, 0.74));
			float raised = h * 0.75 + stone.x * (k == 0 ? 0.62 : k == 1 ? 0.42 : k == 2 ? 0.26 : 0.16);
			if (stone.x > 0.0 && raised > h) {
				vec3 rock = Between(vec3(0.045, 0.033, 0.024), vec3(0.082, 0.068, 0.055), vec3(0.145, 0.126, 0.102), stone.y);
				colour = rock * (0.55 + 0.5 * stone.x + grain * 0.5);
				h = raised;
			}
		}
		return vec4(colour, clamp(h, 0.0, 1.0));
	}
	if (layer == 3) { // Turf: short grass seen from above
		float lump = Fbm(uv, ivec2(5), 4, 41);
		vec3 colour = vec3(0.022, 0.026, 0.008);
		float h = 0.16 + lump * 0.2;
		for (int k = 0; k < 3; ++k) {
			vec3 blade = Straws(uv, ivec2(24 + 13 * k), 42 + k * 3, 1.5, 0.12, 6.28, 0.0);
			float raised = 0.12 + lump * 0.3 + blade.x * (0.7 - 0.14 * float(k));
			if (blade.x > 0.0 && raised > h) {
				colour = Between(vec3(0.018, 0.036, 0.010), vec3(0.042, 0.076, 0.018), vec3(0.096, 0.130, 0.036), blade.y) * (0.35 + 0.85 * blade.x);
				h = raised;
			}
		}
		return vec4(colour, clamp(h, 0.0, 1.0));
	}
	if (layer == 4) return Cliff(uv, vec3(0.095, 0.064, 0.04), vec3(0.265, 0.19, 0.118), vec3(0.47, 0.375, 0.25), 60);
	if (layer == 5) return Cliff(uv, vec3(0.042, 0.043, 0.044), vec3(0.128, 0.125, 0.118), vec3(0.29, 0.28, 0.262), 90);
	if (layer == 6) { // Stone: a boulder's worn, speckled face
		float lump = Fbm(uv, ivec2(3), 5, 121);
		vec2 bent = uv + 0.04 * vec2(Fbm(uv, ivec2(4), 4, 125), Fbm(uv, ivec2(4), 4, 126));
		vec3 face = Facets(bent, ivec2(4), 127, 1.0);
		vec3 chip = Facets(bent, ivec2(13), 129, 1.0);
		float fine = Fbm(uv, ivec2(34), 5, 122);
		vec3 speck = Cells(uv, ivec2(120), 124);
		float h = clamp((0.52 + lump * 0.4 + face.x * 0.16 + chip.x * 0.08 + fine * 0.26), 0.0, 1.0);
		vec3 colour = Between(vec3(0.045, 0.043, 0.038), vec3(0.118, 0.111, 0.098), vec3(0.235, 0.222, 0.195), clamp(h * 0.85 + fine * 0.5 + lump * 0.4 + 0.04, 0.0, 1.0));
		colour *= 0.86 + 0.34 * speck.z;
		float spot = Fbm(uv, ivec2(9), 5, 128);
		colour = mix(colour, vec3(0.25, 0.265, 0.2) * (0.8 + fine), smoothstep(0.17, 0.25, spot) * 0.55);
		colour = mix(colour, vec3(0.05, 0.047, 0.04), smoothstep(0.17, 0.25, Fbm(uv, ivec2(7), 5, 133)) * 0.5);
		return vec4(colour, h);
	}
	if (layer == 7 || layer == 8) { // Bark: long cords, split between
		bool red = layer == 7;
		int seed = red ? 140 : 170;
		vec2 bent = uv + vec2(0.045 * Fbm(uv, ivec2(3, 2), 4, seed), 0.0);
		vec3 plate = Cells(bent, red ? ivec2(9, 2) : ivec2(8, 5), seed + 5);
		vec3 strand = Cells(bent + vec2(0.012 * Noise(uv, ivec2(10, 6), seed + 6), 0.0), red ? ivec2(26, 4) : ivec2(20, 13), seed + 7);
		float fibre = Fbm(bent, red ? ivec2(56, 3) : ivec2(42, 7), 4, seed + 8);
		float deep = smoothstep(0.0, red ? 0.3 : 0.26, plate.y - plate.x);
		float shallow = smoothstep(0.0, 0.34, strand.y - strand.x);
		float h = clamp((0.36 + 0.5 * deep) * (0.6 + 0.42 * shallow) + (strand.z - 0.5) * 0.2 + fibre * 0.36 - 0.06, 0.0, 1.0);
		float tone = clamp(h * 0.85 + fibre * 0.7 + (plate.z - 0.5) * 0.3, 0.0, 1.0);
		vec3 colour = red
			? Between(vec3(0.020, 0.010, 0.007), vec3(0.128, 0.056, 0.034), vec3(0.285, 0.158, 0.105), tone)
			: Between(vec3(0.010, 0.008, 0.007), vec3(0.052, 0.040, 0.031), vec3(0.135, 0.110, 0.087), tone);
		float grey = smoothstep(0.05, 0.35, Fbm(uv, ivec2(5, 2), 4, seed + 9));
		colour = mix(colour, vec3(dot(colour, vec3(0.4, 0.4, 0.2))) * vec3(1.15, 1.05, 0.95), grey * 0.45);
		return vec4(colour, h);
	}
	if (layer == 9) { // Stones: a river's bed, one stone on another
		float grain = Fbm(uv, ivec2(80), 3, 201);
		float h = 0.12 + grain * 0.1;
		vec3 colour = vec3(0.055, 0.042, 0.029) * (0.8 + grain);
		for (int k = 0; k < 5; ++k) {
			ivec2 cells = ivec2(k == 0 ? 5 : k == 1 ? 8 : k == 2 ? 13 : k == 3 ? 22 : 40);
			vec2 stone = Pebbles(uv, cells, 202 + k * 6, 0.8 - 0.05 * float(k), vec2(1.12, 0.84));
			float raised = 0.1 + stone.x * (0.86 - 0.14 * float(k));
			if (stone.x > 0.0 && raised > h) {
				vec3 rock = Between(vec3(0.05, 0.043, 0.038), vec3(0.145, 0.105, 0.075), vec3(0.25, 0.215, 0.175), stone.y);
				rock = mix(rock, vec3(0.16, 0.075, 0.045), step(0.86, fract(stone.y * 9.7)));
				colour = rock * (0.6 + 0.4 * stone.x + grain * 0.6);
				h = raised;
			}
		}
		return vec4(colour, clamp(h, 0.0, 1.0));
	}
	if (layer == 10) { // Twigs: woven round a nest
		vec3 colour = vec3(0.010, 0.006, 0.004);
		float h = 0.0;
		for (int k = 0; k < 5; ++k) {
			float lean = k == 0 ? 0.0 : k == 1 ? 0.5 : k == 2 ? -0.45 : k == 3 ? 0.12 : -0.2;
			vec3 twig = Straws(uv, ivec2(7 + 4 * k, 9 + 5 * k), 231 + k * 5, 1.9, 0.15 - 0.014 * float(k), 0.8, lean);
			float raised = twig.x * (1.0 - 0.13 * float(k));
			if (twig.x > 0.0 && raised > h) {
				float grain = Noise(uv, ivec2(100, 160), 260) + 0.5;
				colour = Between(vec3(0.047, 0.023, 0.012), vec3(0.135, 0.070, 0.034), vec3(0.265, 0.160, 0.082), twig.y) * (0.25 + 0.95 * twig.x) * (0.75 + 0.5 * grain);
				h = raised;
			}
		}
		return vec4(colour, h);
	}
	if (layer == 11) { // Planks: four boards that run along v
		float at = uv.x * 4.0;
		int board = int(floor(at));
		float in_ = fract(at), number = Hash(ivec2(board, 3), 281);
		float edge = smoothstep(0.0, 0.05, min(in_, 1.0 - in_) + 0.012 * Noise(uv, ivec2(8, 20), 282));
		float grain = Fbm(uv + vec2(0.02 * Noise(uv, ivec2(8, 3), 283 + board), number), ivec2(64, 3), 4, 284);
		vec3 knot = Cells(uv + vec2(0.0, number), ivec2(4, 3), 286);
		float eye = smoothstep(0.17, 0.0, knot.x) * step(0.55, knot.z);
		float h = clamp((0.7 + grain * 0.5 - eye * 0.2 + (number - 0.5) * 0.16) * edge, 0.0, 1.0);
		vec3 colour = Between(vec3(0.048, 0.028, 0.017), vec3(0.165, 0.102, 0.060), vec3(0.32, 0.225, 0.142), clamp(0.5 + grain * 1.1 + (number - 0.5) * 0.45 - eye * 0.5, 0.0, 1.0));
		return vec4(colour * mix(0.18, 1.0, edge), h);
	}
	if (layer == 12) { // Rope: strands that wind round
		float wind = fract(uv.x * 3.0 + uv.y * 4.0);
		float round_ = sqrt(max(1.0 - pow(wind * 2.0 - 1.0, 2.0), 0.0));
		float hair = Fbm(vec2(uv.x + uv.y * 1.333, uv.y), ivec2(64, 8), 3, 301);
		vec3 colour = mix(vec3(0.072, 0.045, 0.022), vec3(0.36, 0.265, 0.15), clamp(round_ * 0.75 + hair * 0.7, 0.0, 1.0));
		return vec4(colour, clamp(round_ * 0.85 + hair * 0.3, 0.0, 1.0));
	}
	if (layer == 13) { // Canvas
		vec2 thread = abs(fract(uv * 128.0) - 0.5) * 2.0;
		bool over = ((int(uv.x * 128.0) + int(uv.y * 128.0)) & 1) == 0;
		float weave = over ? 1.0 - thread.x * 0.6 : 1.0 - thread.y * 0.6;
		float stain = Fbm(uv, ivec2(3), 5, 321);
		vec3 colour = mix(vec3(0.27, 0.18, 0.09), vec3(0.52, 0.39, 0.235), clamp(0.6 + stain * 1.1, 0.0, 1.0)) * (0.78 + 0.24 * weave);
		return vec4(colour, clamp(0.25 + weave * 0.4 + stain * 0.4, 0.0, 1.0));
	}
	if (layer == 14) { // Cave: rock the water has run over
		vec2 bent = uv + 0.05 * vec2(Fbm(uv, ivec2(3), 4, 341), Fbm(uv, ivec2(3), 4, 342));
		float flow = Ridge(bent, ivec2(5, 3), 4, 343);
		vec3 dish = Cells(bent, ivec2(9, 7), 344);
		float grain = Fbm(uv, ivec2(48), 4, 345);
		float h = clamp(flow * 0.5 + (0.75 - dish.x) * 0.38 + grain * 0.16 + 0.05, 0.0, 1.0);
		return vec4(Between(vec3(0.020, 0.024, 0.030), vec3(0.062, 0.070, 0.080), vec3(0.150, 0.158, 0.165), clamp(h + grain * 0.5, 0.0, 1.0)), h);
	}
	// Sand: ripples, silt and a few stones
	float bend = Fbm(uv, ivec2(3), 4, 361);
	float ripple = 0.5 + 0.5 * sin((uv.y * 11.0 + bend * 1.5) * 6.2831853);
	float grain = Fbm(uv, ivec2(110), 3, 362);
	float h = 0.3 + ripple * 0.22 + bend * 0.3 + grain * 0.1;
	vec3 colour = mix(vec3(0.085, 0.072, 0.045), vec3(0.245, 0.212, 0.142), clamp(h + grain * 0.7 + 0.1, 0.0, 1.0));
	vec2 stone = Pebbles(uv, ivec2(13), 363, 0.3, vec2(1.0, 0.8));
	if (stone.x * 0.7 > h * 0.6) {
		colour = Between(vec3(0.05, 0.05, 0.042), vec3(0.13, 0.115, 0.09), vec3(0.24, 0.22, 0.18), stone.y) * (0.5 + 0.5 * stone.x);
		h = h * 0.5 + stone.x * 0.6;
	}
	return vec4(colour, clamp(h, 0.0, 1.0));
}

// How far the height of a layer stands out of its tile, and its roughness low down and high up.
vec3 Shape(int layer) {
	const vec3 SHAPES[16] = vec3[16](
		vec3(0.035, 1.0, 0.97), vec3(0.022, 1.0, 0.93), vec3(0.020, 0.98, 0.84), vec3(0.030, 1.0, 0.95),
		vec3(0.045, 0.95, 0.80), vec3(0.045, 0.92, 0.74), vec3(0.030, 0.95, 0.80), vec3(0.050, 1.0, 0.92),
		vec3(0.042, 1.0, 0.90), vec3(0.042, 0.9, 0.55), vec3(0.040, 0.95, 0.70), vec3(0.012, 0.9, 0.62),
		vec3(0.050, 0.95, 0.80), vec3(0.004, 0.95, 0.85), vec3(0.045, 0.45, 0.25), vec3(0.015, 0.95, 0.85));
	return SHAPES[layer];
}

void main() {
	int side = int(ask.Data[1]), layer = int(ask.Data[0]);
	int index = int(gl_GlobalInvocationID.x);
	if (index >= side * side) return;
	ivec2 at = ivec2(index % side, index / side);
#ifdef FINISH
	#define HEIGHT(X, Y) work.Data[((at.y + (Y) + side) % side) * side + (at.x + (X) + side) % side].w
	vec4 here = work.Data[index];
	vec3 shape = Shape(layer);
	vec2 slope = vec2(HEIGHT(1, 0) - HEIGHT(-1, 0), HEIGHT(0, 1) - HEIGHT(0, -1)) * 0.5 * float(side) * shape.x;
	// The dark of a hollow: how much higher the ground stands round about.
	float over = 0.0;
	for (int k = 0; k < 24; ++k) {
		float turn = float(k) * 2.39996, reach = float(side) * 0.0022 * sqrt(float(k) + 0.6) * 2.6;
		over += max(HEIGHT(int(cos(turn) * reach), int(sin(turn) * reach)) - here.w, 0.0);
	}
	float open = clamp(1.0 - over / 24.0 * 2.6, 0.0, 1.0);
	vec3 normal = normalize(vec3(-slope, 1.0));
	skin.Data[index] = packUnorm4x8(vec4(sqrt(clamp(here.rgb, 0.0, 1.0)), here.w));
	relief.Data[index] = packUnorm4x8(vec4(normal.xy * 0.5 + 0.5, mix(shape.y, shape.z, here.w), open));
#else
	work.Data[index] = Paint(layer, (vec2(at) + 0.5) / float(side));
#endif
}
]==]

local SURFACE = [==[
#pragma keyword PAINT
#pragma keyword ALONG
#pragma texture skins[16]
#pragma texture reliefs[16]
#pragma parameter vec4 look = 6, 2, 0, 0.5 // surface, metres to a tile, what lies on top, how much of it
#pragma parameter vec4 tint = 1, 1, 1, 1 // colour, and how strong the relief is
#pragma parameter vec4 damp = 0, -100000, 0.5, 1 // how wet, up to which height it stands in water, patches, roughness
#pragma parameter vec4 more = 0, 0, 0, 0 // light given off, and 1 when points have colours; with PAINT the four surfaces

void Vertex(inout VertexInput v) {
	// A mesh whose fourth painted number is 1 says its places itself, exact at any distance from the world's middle.
	// Any other has room there for the colour of its points.
	vec3 own = dot(v.Attribute[2].rgb, vec3(1.0)) > 0.0 ? v.Attribute[2].rgb : vec3(1.0);
	if (v.Attribute[0].w < 0.5) {
		v.Attribute[1] = vec4(v.Local, own.g);
		v.Attribute[0].z = own.r;
	}
	v.Attribute[2] = v.Rotation;
	v.Attribute[3] = vec4(fract(v.Origin.xyz * vec3(0.137, 0.219, 0.173)) * 3.0, own.b);
	if (v.Attribute[0].w > 0.5) v.Attribute[3] = vec4(0.0);
}

// The middle colour of every layer, measured from the painted pictures.
const vec3 MEANS[16] = vec3[16](
	vec3(0.037, 0.052, 0.014), vec3(0.06, 0.035, 0.018), vec3(0.084, 0.06, 0.042), vec3(0.044, 0.068, 0.018),
	vec3(0.233, 0.17, 0.107), vec3(0.113, 0.11, 0.105), vec3(0.124, 0.118, 0.102), vec3(0.122, 0.062, 0.041),
	vec3(0.059, 0.048, 0.038), vec3(0.113, 0.086, 0.065), vec3(0.147, 0.083, 0.042), vec3(0.194, 0.128, 0.078),
	vec3(0.242, 0.175, 0.098), vec3(0.398, 0.29, 0.168), vec3(0.056, 0.063, 0.072), vec3(0.161, 0.139, 0.093));

vec3 Turned(vec4 turn, vec3 way) {
	vec3 twice = 2.0 * cross(turn.xyz, way);
	return way + turn.w * twice + cross(turn.xyz, twice);
}

struct Skin {
	vec3 Colour;
	float Height;
	vec3 Bend; // what the relief adds to the normal, in the mesh's space
	float Rough;
	float Open;
};

void Add(inout Skin s, float layer, vec2 uv, vec2 dx, vec2 dy, vec3 across, vec3 down, float share) {
	vec4 skin = skinsBound() ? textureGrad(skins, vec3(uv, layer), dx, dy) : vec4(sqrt(MEANS[int(layer)]), 0.5);
	vec4 relief = reliefsBound() ? textureGrad(reliefs, vec3(uv, layer), dx, dy) : vec4(0.5, 0.5, 0.9, 1.0);
	s.Colour += skin.rgb * skin.rgb * share;
	s.Height += skin.a * share;
	vec2 lean = relief.xy * 2.0 - 1.0;
	s.Bend += (across * lean.x + down * lean.y) * share;
	s.Rough += relief.b * share;
	s.Open += relief.a * share;
}

// The surface by the three sides of the mesh. Sides that hardly count are left out.
Skin Sides(float layer, vec3 at, vec3 dx, vec3 dy, vec3 normal) {
	Skin s = Skin(vec3(0.0), 0.0, vec3(0.0), 0.0, 0.0);
	vec3 share = pow(abs(normal), vec3(5.0));
	share /= share.x + share.y + share.z;
	share = max(share - 0.06, 0.0);
	share /= share.x + share.y + share.z;
	if (share.x > 0.0) Add(s, layer, vec2(at.z, -at.y), vec2(dx.z, -dx.y), vec2(dy.z, -dy.y), vec3(0, 0, 1), vec3(0, -1, 0), share.x);
	if (share.y > 0.0) Add(s, layer, at.xz, dx.xz, dy.xz, vec3(1, 0, 0), vec3(0, 0, 1), share.y);
	if (share.z > 0.0) Add(s, layer, vec2(at.x, -at.y), vec2(dx.x, -dx.y), vec2(dy.x, -dy.y), vec3(1, 0, 0), vec3(0, -1, 0), share.z);
	return s;
}

// Open ground shows the grid of its tiles. So the tile lies turned and larger in every other patch of a few
// metres, and far off it settles to its middle colour. Only the seams between patches cost a second look.
Skin Strewn(float layer, vec3 at, vec3 dx, vec3 dy, vec3 normal, float other) {
	Skin s = Skin(vec3(0.0), 0.0, vec3(0.0), 0.0, 0.0);
	if (other < 1.0) s = Sides(layer, at, dx, dy, normal);
	if (other > 0.0) {
		const mat3 TURN = mat3(0.34, 0.0, 0.94043, 0.0, 1.0, 0.0, -0.94043, 0.0, 0.34);
		Skin t = Sides(layer, TURN * at * 0.77, TURN * dx * 0.77, TURN * dy * 0.77, TURN * normal);
		s.Colour = mix(s.Colour, t.Colour, other);
		s.Height = mix(s.Height, t.Height, other);
		s.Bend = mix(s.Bend, t.Bend * TURN, other);
		s.Rough = mix(s.Rough, t.Rough, other);
		s.Open = mix(s.Open, t.Open, other);
	}
	float away = smoothstep(0.004, 0.03, min(length(dx), length(dy)));
	s.Colour = mix(s.Colour, MEANS[int(layer)], away * 0.6);
	return s;
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 turn = normalize(i.Attributes[2]);
	vec4 painted = i.Attributes[0];
	vec3 local = i.Attributes[1].xyz + i.Attributes[3].xyz;
	vec3 normal = Turned(vec4(-turn.xyz, turn.w), i.Normal);
	vec3 up = Turned(vec4(-turn.xyz, turn.w), vec3(0.0, 1.0, 0.0));
	vec3 dx = dFdx(local), dy = dFdy(local);
	float metres = max(look.y, 0.01);
	// Broad patches, from the height of a picture laid out many times larger.
	float patch_ = skinsBound() ? texture(skins, vec3(local.xz * 0.071 + local.y * 0.043, 6.0)).a : 0.5;
	vec3 world;
	Skin s;
	float moss = 0.0;
#ifdef PAINT
	// Four surfaces, the higher of them in front where two meet.
	s = Skin(vec3(0.0), 0.0, vec3(0.0), 0.0, 0.0);
	vec4 share = vec4(painted.xyz, max(1.0 - painted.x - painted.y - painted.z, 0.0));
	Skin each[4];
	vec4 rise = vec4(-1.0);
	float other = smoothstep(-0.2, 0.2, sin(local.x * 0.83 + 1.7 * sin(local.z * 0.61)) + sin(local.z * 1.07 + 1.9 * sin(local.x * 0.47)));
	for (int k = 0; k < 4; ++k) {
		if (share[k] < 0.015) continue;
		float wide = metres * (more[k] == 0.0 ? 0.6 : more[k] == 4.0 || more[k] == 5.0 ? 2.2 : 1.0);
		each[k] = Strewn(more[k], local / wide, dx / wide, dy / wide, normal, other);
		rise[k] = share[k] + each[k].Height * 0.55 * min(share[k] * 4.0, 1.0);
	}
	float top = max(max(rise.x, rise.y), max(rise.z, rise.w)) - 0.16;
	float sum = 0.0;
	for (int k = 0; k < 4; ++k) {
		float part = max(rise[k] - top, 0.0);
		if (part <= 0.0) continue;
		s.Colour += each[k].Colour * part;
		s.Height += each[k].Height * part;
		s.Bend += each[k].Bend * part;
		s.Rough += each[k].Rough * part;
		s.Open += each[k].Open * part;
		sum += part;
	}
	s.Colour /= sum; s.Height /= sum; s.Bend /= sum; s.Rough /= sum; s.Open /= sum;
	normal = normalize(normal + s.Bend * tint.w);
#else
	#ifdef ALONG
	vec2 uv = i.MeshUV / metres;
	s = Skin(vec3(0.0), 0.0, vec3(0.0), 0.0, 0.0);
	vec2 ux = dFdx(uv), uy = dFdy(uv);
	Add(s, look.x, uv, ux, uy, vec3(1, 0, 0), vec3(0, 1, 0), 1.0);
	// Near the camera a point of the picture covers many pixels. There the same surface once more, five times
	// finer, gives the fibres and cracks within a cord.
	float close = smoothstep(0.0035, 0.0012, max(length(ux), length(uy)));
	if (close > 0.0) {
		Skin f = Skin(vec3(0.0), 0.0, vec3(0.0), 0.0, 0.0);
		const vec2 FINE = vec2(5.0, 3.0);
		Add(f, look.x, uv * FINE + vec2(0.37, 0.61), ux * FINE, uy * FINE, vec3(1, 0, 0), vec3(0, 1, 0), 1.0);
		s.Colour *= mix(1.0, 0.38 + 1.15 * f.Height, close * 0.85);
		s.Bend += f.Bend * 0.55 * close;
		s.Open *= mix(1.0, f.Open, close * 0.7);
	}
	mat3 frame = CotangentFrame(i.Normal, i.WorldPosition, uv);
	normal = Turned(vec4(-turn.xyz, turn.w), normalize(i.Normal + (frame[0] * s.Bend.x + frame[1] * s.Bend.y) * tint.w));
	#else
	s = Sides(look.x, local / metres, dx / metres, dy / metres, normal);
	normal = normalize(normal + s.Bend * tint.w);
	#endif
	s.Colour *= tint.rgb;
	if (more.w > 0.5) s.Colour *= vec3(painted.z, i.Attributes[1].w, i.Attributes[3].w);
	// Moss: where the stone faces up, and round every edge the painter marked.
	float face = dot(normal, up);
	float grown = face * 0.75 + look.w - 1.0 + painted.x + (patch_ - 0.5) * 1.5 + (0.5 - s.Height) * 0.6;
	moss = look.w > 0.0 || painted.x > 0.0 ? smoothstep(-0.3, 0.26, grown) : 0.0;
	if (moss > 0.0) {
		Skin m = Sides(look.z, local / 0.9, dx / 0.9, dy / 0.9, normal);
		// Thin moss is broken by its own tufts, and browner: the bark shows through it.
		moss = clamp(moss * 1.8 - (1.0 - m.Height) * 0.8, 0.0, 1.0);
		s.Colour = mix(s.Colour, m.Colour * mix(vec3(0.95, 0.68, 0.7), vec3(1.0), moss), moss * 0.94);
		s.Rough = mix(s.Rough, m.Rough, moss);
		s.Open = mix(s.Open, m.Open, moss);
		normal = normalize(mix(normal, normalize(normal + m.Bend), moss));
	}
	o.Emissive = more.rgb;
#endif
	s.Colour *= mix(1.0, 0.55 + 0.9 * patch_, damp.z);
	float wet = max(damp.x, smoothstep(0.22, 0.0, i.WorldPosition.y - damp.y + (s.Height - 0.5) * 0.2)) * (1.0 - 0.6 * moss);
	s.Colour *= mix(1.0, 0.5, wet);
	s.Rough = mix(s.Rough * damp.w, 0.16 + 0.2 * (1.0 - s.Height), wet);
	o.Albedo = s.Colour * inColour.rgb;
	o.Normal = normalize(Turned(turn, normal));
	o.Roughness = s.Rough;
	o.Occlusion = s.Open * (1.0 - painted.y);
	// Dry ground, bark and moss are full of holes that swallow the sheen; water fills them.
	o.Specular = mix(mix(0.3, 0.12, moss), 0.5, max(wet, smoothstep(0.7, 0.4, s.Rough)));
	o.Alpha = 1.0;
}
]==]

export type Look = {
	-- The surface, and metres to a tile of it.
	Skin: string,
	Metres: number?,
	-- What lies on top, and how much: 0 none, 0.5 the upper faces, 1 nearly all.
	Top: string?,
	Moss: number?,
	Tint: Color3?,
	Relief: number?,
	-- 0 dry to 1 streaming, and the height of water the thing stands in.
	Wet: number?,
	Waterline: number?,
	Patches: number?,
	Rough: number?,
	Glow: Color3?,
	-- The colours of the mesh's points count, on top of the tint.
	Points: boolean?,
	-- Bark, planks and rope follow the mesh's own coordinates, which are metres.
	Along: boolean?,
	-- Ground: the surfaces the painted numbers mean.
	Paint: { string }?,
}

local store = Instance.new("Folder")
store.Name = "TuftNature"
store.Parent = ReplicatedStorage
Skins.Store = store

local shader = Instance.new("ShaderScript")
shader.Name = SHADER
shader.Source = SURFACE
shader.Parent = store

local skins: { EditableImage } = {}
local reliefs: { EditableImage } = {}
local worn: { Material } = {}
local made: { [string]: Material } = {}
local painted = 0
-- Set when there is no graphics card to paint with, as on a server: everything keeps its plain colour.
local plain = false

local function Wear(material: Material)
	if painted < #LAYERS then
		return
	end
	local first, second = {}, {}
	for index in LAYERS do
		first[index] = skins[index].ContentId
		second[index] = reliefs[index].ContentId
	end
	material:SetMaterialTexture("skins", first)
	material:SetMaterialTexture("reliefs", second)
end

-- Sets one number row of the shader. The declarations call them colours or vectors and take a list of four as text.
local function Values(material: Material, look: Look)
	local tint = look.Tint or Color3.new(1, 1, 1)
	local glow = look.Glow or Color3.new(0, 0, 0)
	local rows = {
		{ INDEX[look.Skin] or 6, look.Metres or 2, INDEX[look.Top or "Moss"], look.Moss or 0 },
		{ tint.R, tint.G, tint.B, look.Relief or 1 },
		{ look.Wet or 0, look.Waterline or -100000, look.Patches or 0.5, look.Rough or 1 },
		{ glow.R, glow.G, glow.B, if look.Points then 1 else 0 },
	}
	if look.Paint then
		for index = 1, 4 do
			rows[4][index] = INDEX[look.Paint[index] or look.Paint[1]]
		end
	end
	for index, name in { "look", "tint", "damp", "more" } do
		local row = rows[index]
		material:SetMaterialParameter(name, Rect.new(row[1], row[2], row[3], row[4]))
	end
end

-- The material for a look. The same look is the same material, so parts that wear it are drawn together.
function Skins.Make(look: Look): Material
	assert(INDEX[look.Skin], `TuftNature has no surface "{look.Skin}"`)
	local parts = {}
	for key, value in look :: any do
		table.insert(parts, `{key}={if type(value) == "table" then table.concat(value, ",") else tostring(value)}`)
	end
	table.sort(parts)
	local key = table.concat(parts, ";")
	local found = made[key]
	if found then
		return found
	end
	local material = Instance.new("Material")
	material.Name = `Tuft{look.Skin}{#worn + 1}`
	material.Parent = store
	material.Shader = SHADER
	material.Keywords = if look.Paint then "PAINT" elseif look.Along then "ALONG" else ""
	Values(material, look)
	Wear(material)
	made[key] = material
	table.insert(worn, material)
	return material
end

-- True once every surface is painted and worn, or never will be. The show holds its first cut until then.
function Skins.Ready(): boolean
	return painted == #LAYERS or plain
end

-- Paints one surface after another. The card has one job at a time, so no frame waits long for it.
local function StartPainting()
	local compute = game:GetService("ComputeService")
	local texels = SIDE * SIDE
	local function port(name: string, kind: ComputeElement, access: ComputeAccess, set: number, binding: number): ComputePort
		return { Name = name, Type = kind, Access = access, Set = set, Binding = binding }
	end
	local plan: ComputePlan = {
		Buffers = {
			{ Name = "ask", Type = "u32", Capacity = 4, Count = 4, Access = "Read", External = true },
			{ Name = "work", Type = "f32x4", Capacity = texels, Count = texels },
			{ Name = "skin", Type = "u32", Capacity = texels, Count = texels },
			{ Name = "relief", Type = "u32", Capacity = texels, Count = texels },
		},
		Kernels = {
			{
				Name = "tuft-paint",
				Local = { 64, 1, 1 },
				Ports = { port("Ask", "u32", "Read", 0, 0), port("Work", "f32x4", "Write", 1, 0) },
				Source = KERNEL,
			},
			{
				Name = "tuft-finish",
				Local = { 64, 1, 1 },
				Ports = {
					port("Ask", "u32", "Read", 0, 0),
					port("Work", "f32x4", "Read", 0, 1),
					port("Skin", "u32", "Write", 1, 0),
					port("Relief", "u32", "Write", 1, 1),
				},
				Source = (string.gsub(KERNEL, "#version 450", "#version 450\n#define FINISH", 1)),
			},
		},
		Passes = {
			{
				Name = "paint",
				Kernel = "tuft-paint",
				DispatchBuffer = "work",
				Bindings = { { Port = "Ask", Buffer = "ask" }, { Port = "Work", Buffer = "work" } },
			},
			{
				Name = "finish",
				Kernel = "tuft-finish",
				DispatchBuffer = "skin",
				Bindings = {
					{ Port = "Ask", Buffer = "ask" },
					{ Port = "Work", Buffer = "work" },
					{ Port = "Skin", Buffer = "skin" },
					{ Port = "Relief", Buffer = "relief" },
				},
			},
		},
	}
	local GRAPH = "tuft.skins"
	-- The graph itself is the first ticket, then every surface has its own.
	local ticket: ComputeTicket? = compute:DefineGraph(GRAPH, plan)
	local defined, layer = false, 0
	local function read(name: string): buffer
		local whole = buffer.create(texels * 4)
		local own = assert(ticket)
		for offset = 0, texels * 4 - 1, 65536 do
			buffer.copy(whole, offset, compute:ReadGraphResult(own, name, offset, 65536))
		end
		return whole
	end
	local function picture(name: string, pixels: buffer): EditableImage
		local image = Instance.new("EditableImage")
		image.Name = name
		image.ColorSpace = "linear"
		image.Parent = store
		image:Resize(SIDE, SIDE)
		image:FromBuffer(pixels)
		return image
	end
	local wish = buffer.create(16)
	buffer.writeu32(wish, 4, SIDE)
	local request: ComputeRequest = {
		Inputs = { { Name = "ask", Type = "u32", Count = 4 } },
		Outputs = { { Name = "skin", MaximumElements = texels }, { Name = "relief", MaximumElements = texels } },
	}
	local refused = 0
	local connection: RBXScriptConnection
	local function stop(why: string)
		connection:Disconnect()
		plain = true
		warn(`TuftNature paints no surfaces: {why}`)
	end
	local function submit()
		-- The card lets go of a finished job a frame or two later, and until then there may be no room for more.
		buffer.writeu32(wish, 0, layer)
		local taken, answer = pcall(compute.SubmitGraph, compute, GRAPH, request, wish)
		if taken then
			ticket = answer
			refused = 0
		else
			refused += 1
			if refused > 1200 then
				stop(tostring(answer))
			end
		end
	end
	connection = RunService.Heartbeat:Connect(function()
		if ticket == nil then
			submit()
			return
		end
		local reply = compute:PollGraph(ticket)
		if reply.Status == "pending" then
			return
		end
		if reply.Status ~= "complete" then
			stop(`{reply.Code} {reply.Detail}`)
			return
		end
		if defined then
			layer += 1
			skins[layer] = picture(`{LAYERS[layer]}Skin`, read("skin"))
			reliefs[layer] = picture(`{LAYERS[layer]}Relief`, read("relief"))
			painted = layer
		end
		defined = true
		compute:ReleaseGraph(ticket)
		ticket = nil
		if layer == #LAYERS then
			connection:Disconnect()
			for _, material in worn do
				Wear(material)
			end
		else
			submit()
		end
	end)
end
local started, why = pcall(StartPainting)
if not started then
	plain = true
	warn(`TuftNature paints no surfaces here: {why}`)
end

return Skins
