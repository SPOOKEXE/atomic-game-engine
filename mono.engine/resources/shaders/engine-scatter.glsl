// engine/scatter: the plants of a stack of biomes, as things cut into the slices of
// `engine/shell`. `scene/materials/ScatterStyle.hpp` says what each number does; its packer
// writes the texels read here, plants sorted by height and hidden ones left out.
//
// A plant is asked for by its shape first, which is cheap and mostly says no. Only a place that
// something covers reads the biomes, and at the plant's root, so an edge never cuts a plant.
// Everything but grass is a height over the ground: a slice shows it where it lies within one
// gap below the slice, which leaves no steps to a slanted eye, and its normal is worked out.
//
// A driver pastes every call in and unrolls every loop whose end it knows, and then takes minutes
// over this file. So the loops end at numbers out of the texture, and what is long is called from
// as few places as it can be.

#include "engine-scatter-stack.glsl"

// What stands at a fragment.
struct Scattered {
	bool Hit;
	vec3 Colour;
	vec3 Away;        // tilts the normal along the skin, in the mesh's own space
	float Shine;
	float Open;       // how much light reaches here, 0 to 1
	vec4 Ground;      // on the skin: the colour of the biomes there and how much it covers
};

// A thing's surface over one place.
struct ScatterTop {
	float Z;       // how high, metres. Below 0 there is none
	float Thick;   // how far down from there it is solid
	vec2 Slope;    // of Z, along the two ways of the ground
	vec3 Colour;
	vec2 Sheet;    // where in its picture: along and across, 0 to 1
	float Open;
	vec4 Speck;    // where to ask the noise that mixes `Other` in, and how strongly. 0 is not
	vec3 Other;
};

// Whether what is drawn is a quad that stands in the middle of its plant and faces the eye.
bool scatterStands = false;

const ScatterTop SCATTER_NOTHING =
	ScatterTop(-1.0, 0.0, vec2(0.0), vec3(0.0), vec2(0.0), 1.0, vec4(0.0), vec3(0.0));

// A ring of leaves or petals about a seat, one row over another. `off` is from its middle, `rise`
// how far it goes up, `own` its random numbers. `below` picks the highest that is not above `h`.
ScatterTop ScatterRing(ScatterPlant p, vec2 off, float reach, float rise, vec3 own, float h, float thick) {
	ScatterTop top = SCATTER_NOTHING;
	float far = length(off);
	if (far > reach) return top;
	float turn = atan(off.y, off.x) + own.x * 6.2832, step_ = 6.2832 / max(p.Count, 2.0);
	for (int row = 0; row < int(p.Rows); row++) {
		// The next row stands between the leaves of the last, shorter and higher.
		float turned = turn + float(row) * step_ * 0.5;
		float sector = floor(turned / step_);
		float seed = LookHash(vec3(mod(sector, p.Count), float(row), own.y * 91.0));
		float aside = turned - (sector + 0.5 + (seed - 0.5) * 0.25) * step_;
		vec2 at = vec2(cos(aside), sin(aside)) * far;
		float reachOf = reach * (1.0 - 0.24 * float(row)) * (1.0 - 0.35 * p.Uneven * seed);
		float t = at.x / reachOf;
		if (t <= 0.02 || t >= 1.0) continue;
		// Round ends or sharp ones, widest a little past the middle.
		float wide = p.Leaf * 0.5 * reachOf * pow(sin(3.1416 * pow(t, mix(0.95, 0.72, p.Point))), mix(0.55, 1.15, p.Point));
		float across = at.y / max(wide, 1e-5);
		if (p.Picture > 0) across = at.y / (p.Leaf * 0.5 * reachOf);
		if (abs(across) >= 1.0) continue;
		float cup = clamp(p.Cup + 0.22 * float(row), -1.0, 1.0);
		float arch = t * (2.2 - 1.7 * t), archSlope = 2.2 - 3.4 * t;
		float other = cup > 0.0 ? t * (0.4 + 0.6 * t) : -t * t * 0.9, otherSlope = cup > 0.0 ? 0.4 + 1.2 * t : -1.8 * t;
		float up = mix(arch, other, abs(cup)), slope = mix(archSlope, otherSlope, abs(cup));
		float base = 0.18 * float(row) + 0.1, room = 1.0 - 0.1 - 0.18 * (p.Rows - 1.0);
		float fold = 0.16 * wide;
		float z = rise * (base + up * room * (0.75 + 0.25 * seed)) + fold * across * across;
		if (z < 0.0 || h > z || h < z - thick || z <= top.Z) continue;
		top.Z = z;
		top.Thick = thick;
		// The leaf's own axes back in the ground's.
		float along = turn - own.x * 6.2832 - aside;
		vec2 x = vec2(cos(along), sin(along)), y = vec2(-x.y, x.x);
		// A groove down its middle and veins that run off it to the edge.
		float rib = exp(-abs(at.y) / (0.045 * reachOf));
		float vein = 0.5 + 0.5 * sin((t - abs(across) * 0.16) * 44.0);
		float bump = p.Spots * 0.35 * cos((t - abs(across) * 0.16) * 44.0) * (1.0 - rib);
		top.Slope = x * (rise * room * slope / reachOf + bump) + y * (2.0 * fold * across / wide + sign(across) * rib * p.Spots * 0.8);
		vec3 colour = mix(p.Root, p.Tip, smoothstep(0.05, 0.85, t));
		colour *= 1.0 + p.Spots * (0.55 * rib + 0.22 * (vein - 0.5) + 0.25 * smoothstep(0.7, 1.0, abs(across)));
		top.Colour = colour * (0.86 + 0.28 * seed);
		top.Sheet = vec2(t, across * 0.5 + 0.5);
		// Under the next row and near the heart it is dark.
		top.Open = mix(0.3, 1.0, smoothstep(0.0, 0.7, t)) * mix(1.0, 0.6, (p.Rows - 1.0 - float(row)) / max(p.Rows, 1.0));
	}
	return top;
}

// A stalk up to `head`, leaning to `lean` at its top.
bool ScatterStalk(vec2 off, vec2 lean, float thick, float head, float h) {
	float s = h / max(head, 1e-5);
	return h <= head && length(off - lean * s * s) < thick * (1.25 - 0.35 * s);
}

// What one plant of any kind but grass holds over `off`, metres from its foot. `down` is the way
// shingles hang, along the ground.
ScatterTop ScatterShape(ScatterPlant p, vec2 off, float reach, float tall, vec3 own, vec2 down, float h, float gap) {
	ScatterTop top = SCATTER_NOTHING;
	// Two slices thick, so that a leaf seen from the side is no comb.
	float thick = max(gap * 2.1, reach * 0.05);
	vec2 lean = (own.yz - 0.5) * p.Lean * reach * 0.9;
	float far = length(off);
	if (p.Kind == SCATTER_LEAVES) return ScatterRing(p, off, reach, tall, own, h, thick);
	if (p.Kind == SCATTER_SHINGLE) {
		// A leaf from its root up the slope to an end that stands off, over the next one's root.
		vec2 x = normalize(down + (own.yz - 0.5) * p.Lean * 1.6 + 1e-4), y = vec2(-x.y, x.x);
		vec2 at = vec2(dot(off, x), dot(off, y));
		float t = at.x / (reach * 2.0) + 0.5;
		if (t <= 0.0 || t >= 1.0) return top;
		float wide = p.Leaf * reach * pow(sin(3.1416 * pow(t, mix(0.95, 0.62, p.Point))), mix(0.55, 1.2, p.Point));
		float across = at.y / max(p.Picture > 0 ? p.Leaf * reach : wide, 1e-5);
		if (abs(across) >= 1.0) return top;
		float lift = mix(0.55, 1.0, p.Cup * 0.5 + 0.5);
		float z = tall * (0.22 * own.x + 0.1 + 0.68 * lift * t * (1.35 - 0.35 * t)) - tall * 0.1 * across * across;
		if (h > z || h < z - max(thick, tall * 0.16)) return top;
		float rib = exp(-abs(at.y) / (0.07 * reach));
		top.Z = z;
		top.Thick = thick;
		top.Slope = x * (tall * 0.6 * lift / (reach * 2.0)) + y * (-0.45 * across + sign(across) * rib * p.Spots * 0.7);
		top.Colour = mix(p.Root, p.Tip, smoothstep(0.1, 0.9, t)) * (1.0 + 0.4 * p.Spots * rib) * (0.8 + 0.4 * own.x);
		top.Sheet = vec2(t, across * 0.5 + 0.5);
		top.Open = mix(0.2, 1.0, smoothstep(0.15, 0.85, z / tall));
		return top;
	}
	if (p.Kind == SCATTER_ROUND) {
		float in_ = 1.0 - far * far / (reach * reach);
		if (in_ <= 0.0) return top;
		// Lumps are waves that no two share.
		vec3 wave = sin(vec3(dot(off, vec2(3.1, 1.7)), dot(off, vec2(-1.9, 3.7)), dot(off, vec2(4.3, -2.9))) / reach * 1.6 + own * 40.0);
		float lump = (wave.x * wave.y + wave.z * 0.6) * p.Spots * 0.16;
		float z = tall * sqrt(in_) * (1.0 + lump);
		if (h > z) return top;
		top.Z = z;
		top.Thick = z;
		top.Slope = -off / (reach * reach) * tall / max(sqrt(in_), 0.25);
		top.Colour = mix(p.Root, p.Tip, clamp(z / tall + lump, 0.0, 1.0));
		top.Sheet = vec2(1.0 - z / tall, atan(off.y, off.x) / 6.2832 + 0.5);
		top.Open = mix(0.4, 1.0, z / tall);
		return top;
	}
	// A stalk with something on it.
	float headHigh = tall * p.Head, head = tall - headHigh;
	vec2 over = off - lean;
	float wide = length(over);
	if (p.Kind == SCATTER_MUSHROOM) {
		float t = wide / reach, sharp = mix(2.2, 0.85, p.Point);
		// The cap: a dome or a cone with a lip that hangs a little under its foot.
		float z = head + headHigh * (1.0 - pow(min(t, 1.0), sharp));
		// Cut down its middle it is hollow, but from the side the near half hides that.
		float least = (scatterStands ? head : z) - max(headHigh * 0.4, scatterStands ? 0.0 : gap * 1.25);
		if (t < 1.0 && h <= z && h > least) {
			top.Z = z;
			top.Thick = headHigh;
			top.Slope = -over / max(wide, 1e-5) * min(headHigh / reach * sharp * pow(max(t, 0.05), sharp - 1.0), 2.5);
			// Pale flecks, denser to the top, and a few round spots.
			vec3 at = vec3(over, z - head) / reach;
			vec4 seat = ShellSeat(at * 3.4 + own.x * 71.0, normalize(vec3(-top.Slope, 1.0)), 0.6);
			float spot = smoothstep(0.34, 0.24, length(seat.xyz)) * step(seat.w, 0.7);
			top.Colour = mix(mix(p.Tip, p.Root, smoothstep(0.1, 1.0, t)), p.Heart, spot * p.Spots);
			top.Speck = vec4(at * 13.0 + own.y * 33.0, p.Spots * 0.6);
			top.Other = p.Heart;
			top.Sheet = vec2(t, atan(over.y, over.x) / 6.2832 + 0.5);
			top.Open = 1.0;
			return top;
		}
	} else {
		float z = -1.0, petal = headHigh * 0.8;
		// Its heart: a dome in the middle of the petals.
		float in_ = 1.0 - wide * wide / (reach * reach * 0.075);
		float tilt = dot(over, lean) / max(reach, 1e-5) * 0.8;
		if (in_ > 0.0) z = head + headHigh * (0.25 + 0.35 * sqrt(in_)) - tilt;
		if (z > 0.0 && h <= z && h > z - max(headHigh * 0.35, gap * 1.25)) {
			top.Z = z;
			top.Thick = headHigh;
			top.Slope = -over / (reach * 0.27) * 0.8;
			top.Colour = p.Heart;
			top.Speck = vec4(vec3(over / reach * 24.0, 3.0), 0.5);
			top.Other = p.Heart * 0.35;
			top.Sheet = vec2(0.0, 0.5);
			return top;
		}
		if (h > head * 0.8) {
			ScatterTop ring = ScatterRing(p, over, reach, petal, own, h - head + tilt, thick);
			if (ring.Z >= 0.0) {
				ring.Z += head - tilt;
				ring.Open = mix(0.6, 1.0, ring.Open);
				return ring;
			}
		}
	}
	if (p.Stem > 0.0 && ScatterStalk(off, lean, max(p.Stem * reach * 0.5, gap * 0.2), head + headHigh * 0.3, h)) {
		top.Z = h;
		top.Thick = tall;
		top.Slope = off / max(far, 1e-5) * 1.5;
		top.Colour = p.Stalk * mix(0.6, 1.1, h / max(tall, 1e-5));
		top.Sheet = vec2(-1.0);
		top.Open = mix(0.5, 0.85, h / max(tall, 1e-5));
	}
	return top;
}

// The blade of grass at a place: tufts whose blades fall apart from their middle as they rise.
// `seat` is the way from here to the tuft's middle along the skin, both in metres.
ScatterTop ScatterBlade(ScatterPlant p, vec3 foot, vec3 to, vec3 normal, float tall, float own, float h, float gap) {
	ScatterTop top = SCATTER_NOTHING;
	float s = h / max(tall, 1e-5);
	if (s > 1.0) return top;
	float fall = p.Lean * 2.4, spread = 1.0 + fall * s * s;
	vec3 root = to * (1.0 - 1.0 / spread);
	float cell = p.Spacing / max(p.Count, 2.0);
	vec4 blade = ShellSeat((foot + root) / cell + own * 37.0, normal, 0.9);
	float far = length(to) / spread / (p.Spacing * 0.5);
	float high = (1.0 - p.Uneven * fract(blade.w * 61.7) * 0.75) * (1.0 - 0.45 * far * far * p.Uneven);
	if (far > max(p.Width, 0.1) * 1.3 || s > high) return top;
	float along = s / high;
	// Cut slantwise a leaning blade is long, and between two slices it goes on.
	vec3 out_ = to / max(length(to), 1e-5), off = blade.xyz * cell * spread;
	float lying = 1.0 + length(root) * 2.0 / max(tall, 1e-5) * 1.5 * gap / max(cell * p.Leaf * 0.5, 1e-5) * 0.5;
	float radial = dot(off, out_);
	off -= out_ * radial * (1.0 - 1.0 / clamp(lying, 1.0, 6.0));
	float wide = p.Leaf * cell * 0.62 * pow(1.0 - along, 0.7);
	if (length(off) > max(wide, 0.0)) return top;
	top.Z = h;
	top.Thick = tall;
	top.Colour = mix(p.Root, p.Tip, smoothstep(0.0, 0.95, along)) * (0.75 + 0.5 * blade.w);
	top.Sheet = vec2(along, 0.5);
	top.Open = mix(0.3, 1.0, smoothstep(0.0, 0.8, s));
	return top;
}

// How much of a plant is told apart. Finer than a pixel and a half it is a colour on the ground.
float ScatterSeen(ScatterPlant p, float pixel) {
	float feature = p.Kind == SCATTER_GRASS ? p.Spacing / p.Count * 1.4 : p.Spacing * p.Width * 0.5;
	return 1.0 - smoothstep(0.35, 0.9, pixel / feature);
}

// How far apart the slices are: the renderer takes one for each pixel and a half.
float ScatterGap(Shell k, float most) {
	return k.Height / clamp(k.Height / max(k.Pixel, 1e-6) / 1.5, 1.0, most);
}

// The two ways of the ground at a place, and the way shingles hang there: down the slope, and on
// the level each its own way.
vec2 ScatterDown(vec3 normal, float level, out vec3 right, out vec3 ahead) {
	ScatterFrame(normal, right, ahead);
	vec3 fall = SHELL_TURN * vec3(0.0, -1.0, 0.0);
	return vec2(dot(fall, right), dot(fall, ahead)) * smoothstep(0.05, 0.3, 1.0 - abs(level));
}

// Shows what a slice cut. `along` is the way to the plant's middle, turned and in its spacings,
// `large` how big it is, metres, and `random` its number.
// @return Whether its picture, if it wears one, has no hole here.
bool ScatterWear(sampler2D from, sampler2D pictures, bool pictured, ScatterPlant p, ScatterTop top, float pixel, float large, float random, vec3 along, vec3 right, vec3 ahead, inout Scattered made) {
	vec3 colour = top.Colour;
	if (p.Picture > 0 && pictured && top.Sheet.x >= 0.0) {
		float cellAt = float(p.Picture - 1);
		vec2 texels = vec2(textureSize(pictures, 0)) * 0.25;
		float level = max(log2(pixel * texels.x / max(large, 1e-5)), 0.0);
		vec2 uv = (vec2(mod(cellAt, 4.0), floor(cellAt / 4.0)) + clamp(top.Sheet, 0.02, 0.98)) * 0.25;
		vec4 sheet = textureLod(pictures, uv, min(level, 4.0));
		if (sheet.a < 0.5) return false;
		vec3 tint = p.In >= 0 ? texelFetch(from, ivec2(SCATTER_BIOME + p.In * SCATTER_BIOME_TEXELS + 3, 0), 0).rgb : vec3(1.0);
		colour = sheet.rgb * tint * (0.8 + 0.4 * random);
	}
	made.Hit = true;
	made.Colour = colour * (1.0 + (random - 0.5) * p.Vary * 1.4);
	made.Away = p.Kind == SCATTER_GRASS ? -along * 0.8 * SHELL_TURN : -(right * top.Slope.x + ahead * top.Slope.y) * SHELL_TURN;
	made.Shine = p.Shine;
	made.Open = top.Open;
	return true;
}

// The flecks on what a slice shows.
vec3 ScatterSpeckled(vec3 colour, vec4 speck, vec3 other) {
	return speck.w <= 0.0 ? colour : mix(colour, other, speck.w * smoothstep(0.55, 0.8, LookNoise(speck.xyz)));
}

// Whether the engine draws each plant of this part by itself, found ahead by `scatter-points.glsl`.
// It does so for a surface with `#pragma points` once it knows them all.
bool ScatterPointed() {
	return lighting.ParameterState.w > 0.5;
}

// The one plant a small quad of a slice is of. `seat` and `own` are what `PlacePlant` in
// fin-corner.glsl put into the vertex channels 2 and 3. Ask it where `surfacePoint` is set.
Scattered ReadScatterPoint(sampler2D from, sampler2D pictures, bool pictured, Shell k, float size, vec4 seat, vec4 own) {
	Scattered made = Scattered(false, vec3(0.0), vec3(0.0), 0.0, 1.0, vec4(0.0));
	// Whole numbers, two to a channel, as what lies between corners is not exact.
	vec3 packed_ = floor(vec3(seat.zw, own.x) + 0.5), high = floor(packed_ / 256.0);
	vec3 low = (packed_ - high * 256.0) / 255.0, turned = vec3(low.x, high.y / 255.0, low.y);
	float large = low.z, random = high.z / 255.0;
	// A quad that stands up has no width along the skin to tell a pixel's from.
	scatterStands = own.z > 0.5;
	if (scatterStands) k.Pixel = sqrt(max(dot(k.Across[0], k.Across[0]), dot(k.Across[1], k.Across[1])));
	int texel = SCATTER_PLANT + int(high.x) * SCATTER_PLANT_TEXELS;
	vec4 head = texelFetch(from, ivec2(0, 0), 0);
	ScatterPlant p = ReadPlant(from, texel, texelFetch(from, ivec2(texel, 0), 0), size, k.Height);
	if (ScatterSeen(p, k.Pixel) <= 0.02) return made;
	ReadShape(from, texel, p);
	bool grass = p.Kind == SCATTER_GRASS;
	float h = k.S * k.Height, tall = p.Tall * large, gap = ScatterGap(k, head.z);
	float reach = (p.Kind == SCATTER_SHINGLE ? 0.66 : 0.4) * p.Width * p.Spacing * large;
	vec3 normal = SHELL_TURN * k.N, right, ahead;
	vec2 down = ScatterDown(normal, k.N.y, right, ahead);
	vec3 along = -(right * seat.x + ahead * seat.y);
	ScatterTop top;
	if (grass) {
		// No neighbour cuts a tuft of its own off, so its blades fall less far.
		p.Lean *= SCATTER_POINT_LEAN;
		top = ScatterBlade(p, SHELL_TURN * k.P, along, normal, tall, random, h, gap);
		// Its outer blades stand among those of the next tuft.
		top.Open *= 1.0 - 0.45 * smoothstep(0.2, 0.65, length(seat.xy) / p.Spacing);
	} else {
		top = ScatterShape(p, seat.xy, reach, tall, turned, down, h, gap);
	}
	if (top.Z < 0.0) return made;
	if (!ScatterWear(from, pictures, pictured, p, top, k.Pixel, grass ? tall : reach, random, along / p.Spacing, right, ahead, made)) return made;
	if (p.Picture == 0 || !pictured) made.Colour = ScatterSpeckled(made.Colour, top.Speck, top.Other);
	made.Open *= mix(1.0, max(1.0 - own.y, 0.15), head.w);
	return made;
}

// The plants and the ground at a fragment. `base` is how high above the skin their feet are, metres,
// `up` how far the skin faces up. `pictures` is a sheet of four by four, or unbound. With `pointed`
// the plants are drawn by themselves, and this is the skin under them.
Scattered ReadScatter(sampler2D from, sampler2D pictures, bool pictured, Shell k, float size, float base, float up, bool pointed) {
	Scattered made = Scattered(false, vec3(0.0), vec3(0.0), 0.0, 1.0, vec4(0.0));
	vec4 head = texelFetch(from, ivec2(0, 0), 0);
	int biomes = int(head.x), plants = int(head.y);
	vec4 more_ = texelFetch(from, ivec2(1, 0), 0);
	float seed = more_.x;
	int corners = int(more_.y);
	float h = k.S * k.Height - base;
	// Under the feet of the plants there is only the colour they have from far off.
	bool under = h < -1e-5;
	float room = max(k.Height - base, 1e-5);
	float gap = ScatterGap(k, head.z);
	vec3 foot = SHELL_TURN * k.P, normal = SHELL_TURN * k.N, right, ahead;
	vec2 down = ScatterDown(normal, k.N.y, right, ahead);

	bool skin = under || k.S <= 1e-4;
	float here[SCATTER_MOST_BIOMES], root[SCATTER_MOST_BIOMES], laid[SCATTER_MOST_BIOMES];
	if (skin && biomes > 0) {
		ReadBiomes(from, biomes, ~0, corners, foot / size, up, here, laid);
		for (int index = 0; index < biomes; index++) {
			vec4 ground = texelFetch(from, ivec2(SCATTER_BIOME + index * SCATTER_BIOME_TEXELS + 4, 0), 0);
			// What a biome claims keeps the ground it had, unless the claimer brings its own.
			made.Ground = mix(made.Ground, vec4(ground.rgb, 1.0), laid[index] * ground.a);
		}
	}
	float shade = 1.0, best = -1.0;
	vec4 speck = vec4(0.0);
	vec3 other = vec3(0.0);
	// First every seat near this place is noted, a bit for each, and only then are plants worked
	// out, one noted seat after another. Pixels are shaded in batches that wait for one another, so
	// a plant worked out inside the search would cost as if every seat had one.
	uvec4 near = uvec4(0u);
	uvec2 whose = uvec2(0u);
	int sets = 0;
	for (int index = 0; index < plants && sets < 16; index++) {
		int texel = SCATTER_PLANT + index * SCATTER_PLANT_TEXELS;
		vec4 first = texelFetch(from, ivec2(texel, 0), 0);
		// They come tallest first, so none after this one reaches here either.
		if (h > first.y * room) break;
		ScatterPlant p = ReadPlant(from, texel, first, size, room);
		bool grass = p.Kind == SCATTER_GRASS, shingle = p.Kind == SCATTER_SHINGLE;
		float seen = ScatterSeen(p, k.Pixel);
		if (skin && (seen < 1.0 || grass || shingle)) {
			ReadShape(from, texel, p);
			float there = p.In >= 0 ? here[p.In] : 1.0;
			float covers = clamp(p.Density * there * (grass || shingle ? 1.0 : p.Width * p.Width * 0.5), 0.0, 1.0);
			if (grass || shingle) {
				shade *= 1.0 - covers * seen * 0.55;
				made.Ground = mix(made.Ground, vec4(p.Root, 1.0), covers * seen * 0.8);
			}
			made.Ground = mix(made.Ground, vec4(mix(p.Root, p.Tip, 0.55), 1.0), covers * (1.0 - seen));
		}
		// The slices show all that covers the skin, and only the shade of tall plants is left to find.
		if (under || seen <= 0.02 || (pointed && (grass || shingle))) continue;
		// Shingles lie over one another, so they have a set of seats for each row.
		for (int row = 0; row < (shingle ? int(p.Rows) : 1) && sets < 16; row++) {
			vec3 cells = ScatterCells(p, foot, index, row, seed), corner = floor(cells - 0.5);
			float nearest = 1e9;
			uint found = 0u;
			for (int seat = 0; seat < corners; seat++) {
				vec3 cell = corner + vec3(seat & 1, seat >> 1 & 1, seat >> 2 & 1);
				vec3 to = cell + 0.5 + (LookHash3(cell) - 0.5) * ScatterStray(p) - cells;
				float off = dot(to, normal), far = dot(to, to) - off * off;
				if (grass) {
					// Grass is of its nearest tuft.
					far += off * off * 0.4;
					if (far < nearest) found = 1u << seat;
					nearest = min(nearest, far);
				} else if (far < 0.36 * p.Width * p.Width * (shingle ? 2.73 : 1.0) && abs(off) < 0.75) {
					found |= 1u << seat;
				}
			}
			near[sets >> 2] |= found << (sets & 3) * 8;
			whose[sets >> 3] |= uint(index) << (sets & 7) * 4;
			// Which row it is follows from how many sets before it are of the same plant.
			sets++;
		}
	}
	// The plant that shades this place most. Whether it grows is asked at the end: a slice with
	// nothing on it needs no shade.
	float over = 0.0, overLeast = 0.0;
	vec3 overRoot = vec3(0.0);
	int overIn = -1, overNeeds = 0;
	for (int word = 0; word < 4;) {
		if (near[word] == 0u) {
			word++;
			continue;
		}
		int bit = findLSB(near[word]);
		near[word] &= near[word] - 1u;
		int set = word * 4 + (bit >> 3), seat = bit & 7;
		int index = int(whose[set >> 3] >> (set & 7) * 4 & 15u), row = 0;
		while (row < 3 && set - row > 0 && int(whose[set - row - 1 >> 3] >> (set - row - 1 & 7) * 4 & 15u) == index) row++;
		int texel = SCATTER_PLANT + index * SCATTER_PLANT_TEXELS;
		ScatterPlant p = ReadPlant(from, texel, texelFetch(from, ivec2(texel, 0), 0), size, room);
		bool grass = p.Kind == SCATTER_GRASS, shingle = p.Kind == SCATTER_SHINGLE;

		vec3 cells = ScatterCells(p, foot, index, row, seed);
		vec3 cell = floor(cells - 0.5) + vec3(seat & 1, seat >> 1 & 1, seat >> 2 & 1);
		vec3 own = LookHash3(cell), more = LookHash3(cell + 53.0);
		vec3 along = cell + 0.5 + (own - 0.5) * ScatterStray(p) - cells;
		float off = dot(along, normal);
		along -= normal * off;
		// Every seat has its own distance from the skin at which it still grows. They are
		// spread so that skin between two sheets of seats has as many as skin along one.
		float close = 0.5 + (fract(more.z * 43.0) - 0.5) * (shingle ? 0.2 : 0.5) - abs(off);
		if ((!grass && close <= 0.0) || more.y > p.Density) continue;
		float tall = p.Tall, reach = 0.0, far = length(along) * p.Spacing;
		if (grass) {
			if (best >= h + gap) continue;
			tall *= 1.0 - p.Uneven * 0.5 * more.x;
			// Blades have not fallen further apart than this at the slice.
			float rise = h / max(tall, 1e-5);
			if (rise > 1.0 || far > p.Spacing * 0.65 * max(p.Width, 0.1) * (1.0 + p.Lean * 2.4 * rise * rise)) continue;
		} else {
			// Those that are nearly another part's are small, so that none is ever cut.
			float large = (1.0 - p.Uneven * 0.6 * more.x) * smoothstep(0.0, 0.12, close);
			reach = (shingle ? 0.66 : 0.4) * p.Width * p.Spacing * large;
			tall *= large;
			if (far > reach * 1.5 || h > tall * 1.2) continue;
		}
		ReadShape(from, texel, p);
		ScatterTop top;
		if (grass) {
			top = ScatterBlade(p, foot, along * p.Spacing, normal, tall, more.z, h, gap);
		} else {
			vec2 at = -vec2(dot(along, right), dot(along, ahead)) * p.Spacing;
			top = ScatterShape(p, at, reach, tall, fract(own * 7.0 + more), down, h, gap);
		}
		if (top.Z < 0.0) {
			// What it stands over is in its shade, whether the slice meets it or not.
			if (grass || shingle || h >= tall * (p.Kind == SCATTER_LEAVES ? 0.35 : 0.7)) continue;
			float dark = 0.5 * (1.0 - smoothstep(reach * 0.35, reach * 1.45, far));
			if (dark <= over) continue;
			over = dark;
			overLeast = more.y / p.Density;
			overRoot = (foot + along * p.Spacing) / size;
			overIn = p.In;
			overNeeds = p.Needs;
			continue;
		}
		if (top.Z <= best) continue;

		// Something covers this place. Whether it grows there is asked at its root.
		float there = 1.0;
		if (p.In >= 0) {
			ReadBiomes(from, biomes, p.Needs, corners, (foot + along * p.Spacing) / size, up, root, laid);
			there = root[p.In];
		}
		if (more.y > p.Density * there) continue;
		if (p.Gather > 0.0) {
			float group = LookNoise((cells + along) * 0.31 + 5.0);
			if (more.y > p.Density * there * mix(1.0, smoothstep(0.45, 0.62, group), p.Gather)) continue;
		}
		// Tufts at the edge of their place are low, and then gone.
		if (grass && h > tall * mix(0.45, 1.0, there)) continue;
		if (!ScatterWear(from, pictures, pictured, p, top, k.Pixel, grass ? tall : reach, more.z, along, right, ahead, made)) continue;
		best = top.Z;
		speck = p.Picture > 0 && pictured ? vec4(0.0) : top.Speck;
		other = top.Other;
	}
	if (over > 0.0 && (made.Hit || skin)) {
		bool grows = true;
		if (overIn >= 0) {
			ReadBiomes(from, biomes, overNeeds, corners, overRoot, up, root, laid);
			grows = overLeast <= root[overIn];
		}
		if (grows) shade *= 1.0 - over;
	}
	made.Colour = ScatterSpeckled(made.Colour, speck, other);
	made.Open *= mix(1.0, max(shade, 0.15), head.w);
	return made;
}
