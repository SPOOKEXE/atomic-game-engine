// What the pieces of a stack of biomes are shaped like. `scatter-shapes.comp` bakes them with it,
// once, and `engine/scatter` cuts slices with it where no pieces were found ahead.
#ifndef ENGINE_SCATTER_SHAPE
#define ENGINE_SCATTER_SHAPE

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

const ScatterTop SCATTER_NOTHING =
	ScatterTop(-1.0, 0.0, vec2(0.0), vec3(0.0), vec2(0.0), 1.0, vec4(0.0), vec3(0.0));

// A ring of leaves or petals about a seat, one row over another. `off` is from its middle, `rise`
// how far it goes up, `own` its random numbers. `below` picks the highest that is not above `h`.
ScatterTop ScatterRing(ScatterPiece p, vec2 off, float reach, float rise, vec3 own, float h, float thick) {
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

// The four columns of a block of cells around a place in it, a bit for each layer, and how much each
// counts. Beside the block there is nothing.
uvec4 ScatterColumns(sampler2D from, ScatterPiece p, vec2 cell, out vec4 share) {
	ivec2 low = ivec2(floor(cell - 0.5));
	vec2 in_ = cell - 0.5 - vec2(low);
	share = vec4((1.0 - in_.x) * (1.0 - in_.y), in_.x * (1.0 - in_.y), (1.0 - in_.x) * in_.y, in_.x * in_.y);
	uvec4 columns = uvec4(0u);
	for (int index = 0; index < 4; index++) {
		ivec2 at = low + ivec2(index & 1, index >> 1);
		if (min(at.x, at.y) < 0 || max(at.x, at.y) >= int(p.Mask.y)) continue;
		vec2 bits = texelFetch(from, ivec2(at.x, int(p.Mask.x) + at.y), 0).xy;
		columns[index] = uint(bits.x) | uint(bits.y) << 16;
	}
	return columns;
}

// How solid a layer is there, 0 to 1. Under the foot it goes on as it stands on the ground.
float ScatterSolid(uvec4 columns, vec4 share, int layer) {
	return layer > 31 ? 0.0 : dot(share, vec4(columns >> uint(max(layer, 0)) & 1u));
}

float ScatterSolidAt(sampler2D from, ScatterPiece p, vec2 cell, float layer) {
	vec4 share;
	uvec4 columns = ScatterColumns(from, p, cell, share);
	int low = int(floor(layer));
	return mix(ScatterSolid(columns, share, low), ScatterSolid(columns, share, low + 1), layer - float(low));
}

// What a block of cells holds over `off`. It is solid where the cells about a place are so by more than
// half, which rounds their corners and leaves no steps between two layers.
ScatterTop ScatterMask(sampler2D from, ScatterPiece p, vec2 off, float reach, float tall, vec2 lean, vec2 way, float h) {
	ScatterTop top = SCATTER_NOTHING;
	float s = h / max(tall, 1e-5), cells = p.Mask.y, layers = p.Mask.z;
	if (s >= 1.0) return top;
	off -= lean * s * s;
	vec2 at = vec2(dot(off, way), way.x * off.y - way.y * off.x) / reach * vec2(0.5, -0.5) + 0.5;
	if (min(at.x, at.y) <= 0.0 || max(at.x, at.y) >= 1.0) return top;
	vec4 share;
	uvec4 columns = ScatterColumns(from, p, at * cells, share);
	float layer = s * layers - 0.5;
	int low = int(floor(layer));
	float under = ScatterSolid(columns, share, low), over = ScatterSolid(columns, share, low + 1);
	if (mix(under, over, layer - float(low)) <= 0.5) return top;
	// Up to where it ends.
	int next = low + 1;
	for (; next < int(layers) && over > 0.5; next++) {
		under = over;
		over = ScatterSolid(columns, share, next + 1);
	}
	float end = float(next - 1) + clamp((under - 0.5) / max(under - over, 1e-4), 0.0, 1.0);
	top.Z = clamp((end + 0.5) / layers * tall, h, tall);
	top.Thick = tall;
	// Which way it is less solid, over two cells, is out of its surface.
	vec2 across = vec2(
		ScatterSolidAt(from, p, at * cells + vec2(1.0, 0.0), layer) - ScatterSolidAt(from, p, at * cells - vec2(1.0, 0.0), layer),
		ScatterSolidAt(from, p, at * cells - vec2(0.0, 1.0), layer) - ScatterSolidAt(from, p, at * cells + vec2(0.0, 1.0), layer)
	);
	float falls = max(ScatterSolid(columns, share, low - 1) - ScatterSolid(columns, share, low + 2), 0.1);
	vec2 slope = across / falls * (tall / layers * 3.0) / (reach / cells * 4.0);
	slope *= min(1.0, SCATTER_SHAPE_SLOPE / max(length(slope), 1e-5));
	top.Slope = vec2(way.x * slope.x - way.y * slope.y, way.y * slope.x + way.x * slope.y);
	top.Colour = mix(p.Root, p.Tip, s);
	top.Sheet = at;
	top.Open = mix(0.4, 1.0, s);
	return top;
}

// What one piece of any shape but a tuft holds over `off`, metres from its foot. `down` is the way
// scales hang and the rows of a block of cells run, along the ground.
ScatterTop ScatterShape(sampler2D from, ScatterPiece p, vec2 off, float reach, float tall, vec3 own, vec2 down, float h, float gap) {
	ScatterTop top = SCATTER_NOTHING;
	// Two slices thick, so that a leaf seen from the side is no comb.
	float thick = max(gap * 2.1, reach * 0.05);
	vec2 lean = (own.yz - 0.5) * p.Lean * reach * 0.9;
	float far = length(off);
	if (p.Shape == SHELL_SHAPE_RING) return ScatterRing(p, off, reach, tall, own, h, thick);
	if (ScatterMasked(p.Shape)) return ScatterMask(from, p, off, reach, tall, lean, down, h);
	if (p.Shape == SHELL_SHAPE_SCALE) {
		// A leaf from its root up the slope to an end that stands off, over the next one's root.
		vec2 x = normalize(down + (own.yz - 0.5) * p.Lean * 1.6 + 1e-4), y = vec2(-x.y, x.x);
		vec2 at = vec2(dot(off, x), dot(off, y));
		float t = at.x / (reach * 2.0) + 0.5;
		if (t <= 0.0 || t >= 1.0) return top;
		float wide = p.Leaf * reach * pow(sin(3.1416 * pow(t, mix(0.95, 0.62, p.Point))), mix(0.55, 1.2, p.Point));
		float across = at.y / max(p.Picture > 0 ? p.Leaf * reach : wide, 1e-5);
		if (abs(across) >= 1.0) return top;
		float lift = mix(0.55, 1.0, p.Cup * 0.5 + 0.5);
		float z = tall * (SCATTER_SCALE_UNEVEN * own.x + 0.1 + 0.68 * lift * t * (1.35 - 0.35 * t)) - tall * 0.1 * across * across;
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
	if (p.Shape == SHELL_SHAPE_DOME) {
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
	if (p.Shape == SHELL_SHAPE_CAP) {
		float t = wide / reach, sharp = mix(2.2, 0.85, p.Point);
		// The cap: a dome or a cone with a lip that hangs a little under its foot.
		float z = head + headHigh * (1.0 - pow(min(t, 1.0), sharp));
		// Filled, as a quad that stands in its middle would show it hollow.
		if (t < 1.0 && h <= z && h > head - max(headHigh * 0.4, gap * 1.25)) {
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

// The blade at a place: tufts whose blades fall apart from their middle as they rise.
// `to` is the way from here to the tuft's middle along the skin, both in metres.
ScatterTop ScatterBlade(ScatterPiece p, vec3 foot, vec3 to, vec3 normal, float tall, float own, float h, float gap) {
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

// Shows what a slice cut. `along` is the way to the piece's middle, turned and in its spacings,
// `large` how big it is, metres, and `random` its number.
// @return Whether its picture, if it wears one, has no hole here.
bool ScatterWear(sampler2D from, sampler2D pictures, bool pictured, ScatterPiece p, ScatterTop top, float pixel, float large, float random, vec3 along, vec3 right, vec3 ahead, inout Scattered made) {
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
	made.Away = p.Shape == SHELL_SHAPE_TUFT ? -along * 0.8 * SHELL_TURN : -(right * top.Slope.x + ahead * top.Slope.y) * SHELL_TURN;
	made.Shine = p.Shine;
	made.Open = top.Open;
	return true;
}

// The flecks on what a slice shows.
vec3 ScatterSpeckled(vec3 colour, vec4 speck, vec3 other) {
	return speck.w <= 0.0 ? colour : mix(colour, other, speck.w * smoothstep(0.55, 0.8, LookNoise(speck.xyz)));
}

#endif
