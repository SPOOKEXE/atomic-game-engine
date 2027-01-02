--!strict
-- The surfaces the road and the wood's floor are made of, painted on the graphics card as the demo loads.
--
-- Each is one square tile: colour and height in one picture, lean, roughness and shade in another. They are worn as two
-- texture arrays, because an array gets smaller sizes made for it and a single picture made by a script does not, and
-- that one shimmers at speed.

local Paint = {}

local SIDE = 1024
local PATIENCE = 15 -- seconds to wait for one answer of the card

-- The order is that of `Lay` in the kernel and of the shaders in `Look`.
Paint.Layers = { "Asphalt", "Repair", "Breaks", "Gravel", "Litter", "Moss", "Mud", "Macro", "Thatch" }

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
// Stones that do not touch: height in x, the stone's own number in y. `flat_` 0 is a ball, 1 a broken face.
vec2 Stones(vec2 uv, ivec2 cells, int seed, float share, float flat_) {
	vec2 p = uv * vec2(cells);
	ivec2 c = ivec2(floor(p));
	vec2 best = vec2(0.0);
	for (int y = -1; y <= 1; ++y)
		for (int x = -1; x <= 1; ++x) {
			ivec2 at = c + ivec2(x, y), own = Wrap(at, cells);
			if (Hash(own, seed + 31) > share) continue;
			float number = Hash(own, seed + 9);
			vec2 way = p - (vec2(at) + Hash2(own, seed));
			float turn = number * 6.28;
			way = mat2(cos(turn), sin(turn), -sin(turn), cos(turn)) * way / vec2(1.0, mix(0.62, 0.95, fract(number * 5.3)));
			// Broken stone has corners: the outline is a rounded polygon.
			float angle = atan(way.y, way.x) + number * 9.0, sides = 4.0 + floor(fract(number * 3.7) * 3.0);
			float wedge = 6.2831853 / sides;
			float corner = cos(wedge * 0.5) / cos(mod(angle, wedge) - wedge * 0.5);
			float d = length(way) / (mix(0.27, 0.62, Hash(own, seed + 77)) * mix(1.0, corner, 0.75));
			if (d >= 1.0) continue;
			float dome = mix(sqrt(1.0 - d * d), smoothstep(1.0, 0.72, d), flat_);
			// Broken faces lie askew.
			float h = dome * (0.72 + 0.28 * number) * (1.0 + 0.35 * flat_ * dot(way, vec2(cos(number * 40.0), sin(number * 40.0))));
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
			across += (number - 0.5) * 0.22 * along * along / max(reach, 0.2);
			float half_ = wide * mix(0.6, 1.25, number) * (1.0 - 0.45 * abs(along) / reach);
			float d = abs(across) / half_;
			if (abs(along) > reach || d >= 1.0) continue;
			float h = sqrt(1.0 - d * d) * 0.35 + fract(number * 5.7) * 0.65;
			if (h > best.x) best = vec3(h, number, along / reach);
		}
	return best;
}
// Birch leaves lying flat: height in x, the leaf's own number in y, its rib in z.
vec3 Leaves(vec2 uv, ivec2 cells, int seed, float share) {
	vec2 p = uv * vec2(cells);
	ivec2 c = ivec2(floor(p));
	vec3 best = vec3(0.0);
	for (int y = -1; y <= 1; ++y)
		for (int x = -1; x <= 1; ++x) {
			ivec2 at = c + ivec2(x, y), own = Wrap(at, cells);
			if (Hash(own, seed + 31) > share) continue;
			float number = Hash(own, seed + 9), turn = number * 6.2831853;
			vec2 way = p - (vec2(at) + Hash2(own, seed));
			way = mat2(cos(turn), sin(turn), -sin(turn), cos(turn)) * way / mix(0.36, 0.55, fract(number * 11.0));
			// Broad below the middle and pointed at the tip.
			float along = way.x * 0.5 + 0.5;
			if (along <= 0.0 || along >= 1.0) continue;
			float half_ = 0.62 * sqrt(along) * (1.0 - along) * 1.9 * (1.0 + 0.03 * sin(along * 46.0));
			float d = abs(way.y) / max(half_, 1e-3);
			if (d >= 1.0) continue;
			float rib = max(smoothstep(0.05, 0.0, abs(way.y)), 0.6 * smoothstep(0.16, 0.0, abs(fract(along * 6.0 - abs(way.y) * 1.6) - 0.5)));
			float h = 0.45 + 0.4 * fract(number * 3.1) + 0.14 * d * d - 0.06 * rib;
			if (h > best.x) best = vec3(h, fract(number * 7.13), rib);
		}
	return best;
}

vec3 Between(vec3 a, vec3 b, vec3 c, float t) {
	t = clamp(t, 0.0, 1.0);
	return t < 0.5 ? mix(a, b, t * 2.0) : mix(b, c, t * 2.0 - 1.0);
}

// Broken stone rolled into tar. `coarse` is the number of large stones to a side, `bare` how much of them shows.
vec4 Asphalt(vec2 uv, int coarse, float bare, int seed) {
	float grain = Fbm(uv, ivec2(150), 3, seed);
	float broad = Fbm(uv, ivec2(5), 5, seed + 1);
	float worn = clamp(bare + broad * 0.7, 0.0, 1.0);
	float h = 0.2 + grain * 0.22 + broad * 0.12;
	vec3 colour = vec3(0.024, 0.0245, 0.026) * (1.0 + grain * 0.9);
	for (int k = 0; k < 4; ++k) {
		ivec2 cells = ivec2(k == 0 ? coarse : k == 1 ? coarse * 6 / 5 : k == 2 ? coarse * 8 / 5 : coarse * 5 / 2);
		vec2 stone = Stones(uv, cells, seed + 10 + k * 5, k == 0 ? 0.55 : 0.85, 0.65);
		float raised = 0.12 + stone.x * (0.78 - 0.13 * float(k)) + broad * 0.12;
		if (stone.x <= 0.0 || raised <= h) continue;
		vec3 rock = Between(vec3(0.046, 0.048, 0.052), vec3(0.092, 0.092, 0.092), vec3(0.160, 0.153, 0.142), stone.y);
		// A few pale and a few red ones.
		rock = mix(rock, vec3(0.27, 0.262, 0.245), step(0.955, fract(stone.y * 9.7)));
		rock = mix(rock, vec3(0.115, 0.075, 0.058), step(0.94, fract(stone.y * 17.3)));
		// Tar still coats the sides, and the tops of some.
		float tops = smoothstep(0.42, 0.7, stone.x) * smoothstep(0.0, 0.35, worn - 0.45 * fract(stone.y * 31.0));
		colour = mix(vec3(0.028, 0.0285, 0.030), rock * (0.85 + grain * 0.5), tops);
		h = raised;
	}
	return vec4(colour, clamp(h, 0.0, 1.0));
}

// Colour in linear light, and height.
vec4 Lay(int layer, vec2 uv) {
	if (layer == 0) return Asphalt(uv, 118, 0.62, 1);
	if (layer == 1) return Asphalt(uv, 170, 0.3, 40);
	if (layer == 2) { // Breaks: r fine nets of cracks, g long cracks, b seams of tar. 1 in the middle of each.
		vec2 bent = uv + 0.006 * vec2(Fbm(uv, ivec2(22), 4, 80), Fbm(uv, ivec2(22), 4, 81));
		vec3 net = Cells(bent, ivec2(34, 26), 82);
		vec3 wide = Cells(bent, ivec2(13, 10), 83);
		float fine = max(1.0 - (net.y - net.x) / 0.16, 0.8 * (1.0 - (wide.y - wide.x) / 0.09));
		vec2 far_ = uv + vec2(0.05, 0.035) * vec2(Fbm(uv, ivec2(4), 6, 84), Fbm(uv, ivec2(4), 6, 85));
		vec3 run = Cells(far_, ivec2(3, 2), 86);
		// A crack opens and closes along its way, and here and there it is shut.
		float open = clamp(0.42 + 1.5 * Fbm(uv, ivec2(6), 4, 92), 0.0, 1.0);
		float long_ = (1.0 - (run.y - run.x) / mix(0.004, 0.017, open * open * open)) * smoothstep(0.10, 0.22, open);
		vec2 other = uv + vec2(0.04, 0.03) * vec2(Fbm(uv, ivec2(3), 5, 87), Fbm(uv, ivec2(3), 5, 88));
		vec3 seal = Cells(other, ivec2(2, 3), 89);
		float tar = 1.0 - (seal.y - seal.x) / (0.015 * (1.0 + 1.6 * Fbm(uv, ivec2(30), 3, 90)));
		vec3 masks = clamp(vec3(fine, long_, tar), 0.0, 1.0);
		float deep = max(smoothstep(0.1, 0.9, masks.r) * 0.6, smoothstep(0.1, 0.9, masks.g));
		return vec4(masks * masks, clamp(0.6 - 0.55 * deep + 0.3 * smoothstep(0.05, 0.5, masks.b), 0.0, 1.0));
	}
	if (layer == 3) { // Gravel: broken stone and grit pressed into mud
		float lump = Fbm(uv, ivec2(4), 5, 121), grain = Fbm(uv, ivec2(120), 3, 122);
		float h = 0.24 + lump * 0.3 + grain * 0.12;
		vec3 colour = Between(vec3(0.030, 0.023, 0.016), vec3(0.066, 0.052, 0.037), vec3(0.112, 0.093, 0.069), 0.5 + lump + grain * 0.8);
		for (int k = 0; k < 5; ++k) {
			ivec2 cells = ivec2(k == 0 ? 17 : k == 1 ? 29 : k == 2 ? 48 : k == 3 ? 80 : 140);
			vec2 stone = Stones(uv, cells, 123 + k * 5, k == 0 ? 0.24 : k == 1 ? 0.5 : 0.68, 0.45);
			float raised = 0.08 + lump * 0.24 + stone.x * (0.88 - 0.15 * float(k));
			if (stone.x <= 0.0 || raised <= h) continue;
			vec3 rock = Between(vec3(0.045, 0.045, 0.046), vec3(0.105, 0.099, 0.090), vec3(0.205, 0.192, 0.170), stone.y);
			rock = mix(rock, vec3(0.13, 0.085, 0.06), step(0.88, fract(stone.y * 9.7)));
			colour = mix(colour, rock * (0.8 + grain * 0.7), smoothstep(0.08, 0.4, stone.x));
			h = raised;
		}
		return vec4(colour, clamp(h, 0.0, 1.0));
	}
	if (layer == 4) { // Litter: needles, birch leaves and twigs on black earth
		float lump = Fbm(uv, ivec2(5), 5, 151), grain = Fbm(uv, ivec2(90), 3, 152);
		float h = 0.22 + lump * 0.3 + grain * 0.12;
		vec3 colour = Between(vec3(0.010, 0.007, 0.004), vec3(0.024, 0.016, 0.010), vec3(0.046, 0.031, 0.019), 0.5 + lump + grain);
		for (int k = 0; k < 3; ++k) {
			vec3 needle = Straws(uv, ivec2(74 + 17 * k), 153 + k * 4, 1.5, 0.085, 6.28, 0.0);
			float raised = 0.14 + lump * 0.3 + needle.x * 0.32;
			if (needle.x <= 0.0 || raised <= h) continue;
			colour = Between(vec3(0.030, 0.016, 0.008), vec3(0.074, 0.039, 0.018), vec3(0.128, 0.081, 0.040), needle.y) * (0.4 + 0.85 * needle.x);
			h = raised;
		}
		vec3 twig = Straws(uv, ivec2(9), 170, 1.3, 0.035, 6.28, 0.0);
		if (twig.x > 0.0 && twig.y > 0.62) {
			colour = mix(vec3(0.026, 0.019, 0.013), vec3(0.075, 0.060, 0.046), 0.5 + 0.5 * twig.z) * (0.75 + 0.8 * grain);
			h = max(h, 0.4 + twig.x * 0.3);
		}
		for (int k = 0; k < 2; ++k) {
			vec3 leaf = Leaves(uv, ivec2(k == 0 ? 25 : 34), 180 + k * 5, 0.2);
			if (leaf.x <= 0.0) continue;
			// Most have lain for a while and gone brown, a few fell today.
			vec3 dead = Between(vec3(0.036, 0.020, 0.011), vec3(0.088, 0.048, 0.020), vec3(0.165, 0.098, 0.036), fract(leaf.y * 5.1));
			vec3 fresh = mix(vec3(0.235, 0.158, 0.032), vec3(0.165, 0.142, 0.038), fract(leaf.y * 13.0));
			colour = mix(dead, fresh, step(0.86, leaf.y)) * (0.8 + 0.3 * leaf.z) * (0.85 + grain * 0.8);
			h = max(h, 0.42 + leaf.x * 0.35);
		}
		return vec4(colour, clamp(h, 0.0, 1.0));
	}
	if (layer == 5) { // Moss: cushions of small stars, needles caught in them
		float lump = Fbm(uv, ivec2(6), 4, 201);
		vec2 bent = uv + 0.012 * vec2(Noise(uv, ivec2(20), 203), Noise(uv, ivec2(20), 204));
		vec3 tuft = Cells(bent, ivec2(24), 205);
		vec3 star = Cells(bent, ivec2(92), 206);
		vec3 hair = Straws(uv, ivec2(84), 207, 0.9, 0.15, 6.28, 0.0);
		float h = clamp(0.32 + lump * 0.55 + (0.55 - tuft.x) * 0.42 + (0.5 - star.x) * 0.24 + hair.x * 0.2, 0.0, 1.0);
		vec3 colour = Between(vec3(0.010, 0.013, 0.005), vec3(0.037, 0.045, 0.012), vec3(0.084, 0.092, 0.026), h * 1.05 + (tuft.z - 0.5) * 0.3);
		colour = mix(colour, vec3(0.075, 0.058, 0.018) * (0.4 + h), smoothstep(0.05, 0.4, Fbm(uv, ivec2(4), 4, 209)) * 0.6);
		vec3 needle = Straws(uv, ivec2(40), 215, 1.0, 0.04, 6.28, 0.0);
		if (needle.x > 0.0 && needle.y > 0.55) {
			colour = Between(vec3(0.035, 0.019, 0.010), vec3(0.083, 0.045, 0.021), vec3(0.14, 0.092, 0.045), fract(needle.y * 7.0));
			h = min(h + 0.12, 1.0);
		}
		return vec4(colour, h);
	}
	if (layer == 6) { // Mud: wet earth with grit, a rotting leaf here and there
		float lump = Fbm(uv, ivec2(4), 6, 231), grain = Fbm(uv, ivec2(70), 4, 232);
		float h = 0.42 + lump * 0.55 + grain * 0.16;
		vec3 colour = Between(vec3(0.018, 0.013, 0.008), vec3(0.047, 0.035, 0.022), vec3(0.086, 0.068, 0.046), 0.45 + lump * 1.1 + grain * 0.5);
		vec2 grit = Stones(uv, ivec2(76), 233, 0.16, 0.4);
		if (grit.x > 0.45) {
			colour = Between(vec3(0.034, 0.030, 0.025), vec3(0.062, 0.055, 0.045), vec3(0.108, 0.098, 0.082), grit.y);
			h += grit.x * 0.16;
		}
		vec3 leaf = Leaves(uv, ivec2(22), 240, 0.16);
		if (leaf.x > 0.0) {
			colour = Between(vec3(0.028, 0.017, 0.010), vec3(0.066, 0.038, 0.018), vec3(0.18, 0.12, 0.035), leaf.y) * (0.8 + 0.3 * leaf.z);
			h = max(h, 0.45 + leaf.x * 0.25);
		}
		return vec4(colour, clamp(h, 0.0, 1.0));
	}
	if (layer == 7) { // Macro: four fields of broad patches, for where things lie and how strong
		vec4 field = 0.5 + 1.05 * vec4(
			Fbm(uv, ivec2(5), 6, 261), Fbm(uv, ivec2(7), 6, 281), Fbm(uv, ivec2(11), 5, 301), Fbm(uv, ivec2(4), 7, 321));
		field = clamp(field, 0.0, 1.0);
		// Colours are kept as roots, and this one is read as it is.
		return vec4(field.rgb * field.rgb, field.a);
	}
	// Thatch: last year's grass, laid down and wet, with green coming through
	float lump = Fbm(uv, ivec2(4), 5, 341);
	vec3 colour = vec3(0.018, 0.015, 0.008);
	float h = 0.12 + lump * 0.2;
	for (int k = 0; k < 5; ++k) {
		float turn = 1.1 * Fbm(uv, ivec2(3), 2, 345) + float(k) * 1.4;
		vec3 blade = Straws(uv, ivec2(44 + 13 * k), 350 + k * 4, 1.95, 0.065, 2.2, turn);
		float raised = 0.1 + lump * 0.3 + blade.x * (0.75 - 0.08 * float(k));
		if (blade.x <= 0.0 || raised <= h) continue;
		vec3 dry = Between(vec3(0.036, 0.026, 0.013), vec3(0.092, 0.068, 0.034), vec3(0.168, 0.131, 0.070), blade.y);
		vec3 green = Between(vec3(0.017, 0.022, 0.007), vec3(0.041, 0.052, 0.015), vec3(0.078, 0.090, 0.030), blade.y);
		colour = mix(green, dry, step(0.42 - lump * 0.8, fract(blade.y * 9.1))) * (0.3 + 0.85 * blade.x);
		h = raised;
	}
	return vec4(colour, clamp(h, 0.0, 1.0));
}

// How far the height of a layer stands out of its tile, and its roughness low down and high up.
vec3 Shape(int layer) {
	const vec3 SHAPES[9] = vec3[9](
		vec3(0.0026, 0.62, 0.50), vec3(0.0015, 0.60, 0.50), vec3(0.0016, 0.7, 0.5), vec3(0.016, 0.62, 0.42),
		vec3(0.012, 0.75, 0.55), vec3(0.022, 0.92, 0.82), vec3(0.018, 0.30, 0.52), vec3(0.01, 0.5, 0.5),
		vec3(0.022, 0.85, 0.62));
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
		float turn = float(k) * 2.39996, reach = float(side) * 0.0022 * sqrt(float(k) + 0.6) * 2.0;
		over += max(HEIGHT(int(cos(turn) * reach), int(sin(turn) * reach)) - here.w, 0.0);
	}
	float open = clamp(1.0 - over / 24.0 * 2.4, 0.0, 1.0);
	vec3 normal = normalize(vec3(-slope, 1.0));
	skin.Data[index] = packUnorm4x8(vec4(sqrt(clamp(here.rgb, 0.0, 1.0)), here.w));
	relief.Data[index] = packUnorm4x8(vec4(normal.xy * 0.5 + 0.5, mix(shape.y, shape.z, here.w), open));
#else
	work.Data[index] = Lay(layer, (vec2(at) + 0.5) / float(side));
#endif
}
]==]

-- Paints every surface, one after another so that no frame waits long for the card, and puts them on `materials`.
-- `parent` holds the pictures. It comes back when all is worn, with the pattern of patches for `Puddle` and its side.
function Paint.Run(parent: Instance, materials: { Material }): (buffer, number)
	local compute = game:GetService("ComputeService")
	local texels = SIDE * SIDE
	local function Port(
		name: string,
		kind: ComputeElement,
		access: ComputeAccess,
		set: number,
		binding: number
	): ComputePort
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
				Name = "rally-lay",
				Local = { 64, 1, 1 },
				Ports = { Port("Ask", "u32", "Read", 0, 0), Port("Work", "f32x4", "Write", 1, 0) },
				Source = KERNEL,
			},
			{
				Name = "rally-finish",
				Local = { 64, 1, 1 },
				Ports = {
					Port("Ask", "u32", "Read", 0, 0),
					Port("Work", "f32x4", "Read", 0, 1),
					Port("Skin", "u32", "Write", 1, 0),
					Port("Relief", "u32", "Write", 1, 1),
				},
				Source = (string.gsub(KERNEL, "#version 450", "#version 450\n#define FINISH", 1)),
			},
		},
		Passes = {
			{
				Name = "lay",
				Kernel = "rally-lay",
				DispatchBuffer = "work",
				Bindings = { { Port = "Ask", Buffer = "ask" }, { Port = "Work", Buffer = "work" } },
			},
			{
				Name = "finish",
				Kernel = "rally-finish",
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
	local GRAPH = "rally.ground"
	local skins: { string } = {}
	local reliefs: { string } = {}
	local pattern = buffer.create(0)

	local function Await(ticket: ComputeTicket)
		-- Not by `os.clock`: it jumps between the first moment of a script and its first tick.
		local waited = 0
		local reply = compute:PollGraph(ticket)
		while reply.Status == "pending" do
			-- A plain grey road is better than a loading picture that never goes.
			if waited > PATIENCE then
				error(`rally track: the card gave no answer in {PATIENCE} seconds`, 0)
			end
			waited += task.wait()
			reply = compute:PollGraph(ticket)
		end
		if reply.Status ~= "complete" then
			error(`rally track: the surfaces could not be painted: {reply.Code} {reply.Detail}`)
		end
	end

	-- One surface fills all the room the engine keeps for answers, and a released answer gives its room back only when
	-- the renderer comes round, so a refusal for want of room means ask again.
	local function Submit(wish: buffer): ComputeTicket
		local request = {
			Inputs = { { Name = "ask", Type = "u32" :: ComputeElement, Count = 4 } },
			Outputs = {
				{ Name = "skin", MaximumElements = texels },
				{ Name = "relief", MaximumElements = texels },
			},
		}
		for _ = 1, 600 do
			local taken, answer = pcall(function()
				return compute:SubmitGraph(GRAPH, request, wish)
			end)
			if taken then
				return answer
			elseif not string.find(tostring(answer), "limit exceeded", 1, true) then
				error(answer, 0)
			end
			task.wait()
		end
		error("rally track: no room to paint the surfaces, another script holds the card's answers")
	end

	-- A picture takes a tick to be taken in, so the card's answers are copied out before the first one is made.
	local function Copy(ticket: ComputeTicket, output: string): buffer
		local whole = buffer.create(texels * 4)
		for offset = 0, texels * 4 - 1, 65536 do
			buffer.copy(whole, offset, compute:ReadGraphResult(ticket, output, offset, 65536))
		end
		return whole
	end

	local function Picture(name: string, pixels: buffer): string
		local image = Instance.new("EditableImage")
		image.Name = name
		image.ColorSpace = "linear"
		image.Parent = parent
		image:Resize(SIDE, SIDE)
		assert(image:FromBuffer(pixels), `{name}: the picture was refused`)
		return image.ContentId
	end

	local definition = compute:DefineGraph(GRAPH, plan)
	Await(definition)
	compute:ReleaseGraph(definition)
	for layer, name in Paint.Layers do
		local wish = buffer.create(16)
		buffer.writeu32(wish, 0, layer - 1)
		buffer.writeu32(wish, 4, SIDE)
		local ticket = Submit(wish)
		Await(ticket)
		local skin, relief = Copy(ticket, "skin"), Copy(ticket, "relief")
		compute:ReleaseGraph(ticket)
		if name == "Macro" then
			pattern = skin
		end
		skins[layer] = Picture(`{name}Skin`, skin)
		reliefs[layer] = Picture(`{name}Relief`, relief)
	end
	for _, material in materials do
		material:SetMaterialTexture("skins", skins)
		material:SetMaterialTexture("reliefs", reliefs)
	end
	return pattern, SIDE
end

return Paint
