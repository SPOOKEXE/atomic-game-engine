// Every imagegraph node kind as one compute dispatch. The including shader declares
// targetImage with its storage format and defines IMAGEGRAPH_WIDE for 16-bit storage.
// Values are in the CPU evaluator's 0..255 scale. Byte storage rounds every read to
// whole bytes so results match the CPU document's numeric contract; wide storage
// keeps the unorm16 steps. Inputs sample as four channels whatever they store; Control.x
// from bit 8 names the channel each stored component of the target takes, two bits each.
// Hashing mirrors imagegraph/src/Patterns.hpp in float, and noise made of waves WaveNoise.hpp beside it.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
layout(set = 0, binding = 0) uniform sampler2D firstImage;
layout(set = 0, binding = 1) uniform sampler2D secondImage;
layout(set = 0, binding = 2) uniform sampler2D thirdImage;
layout(set = 0, binding = 3) uniform sampler2D fourthImage;
layout(set = 2, binding = 0, std140) uniform Node {
	uvec4 Control;	// kind and stored channels, bilinear, source flags, kind options
	ivec4 Extents;	// output size, first input size
	ivec4 Region;	// crop/flip offsets, seeds, input presence, vector size or channel picks
	vec4 Colour;
	vec4 Affine;
	vec4 Parameters;	// transform offset, blend opacity, first row of this dispatch
	vec4 Values[2];
	vec4 StopPositions[4];
	vec4 StopColours[16];
}
node;

const float PI = 3.14159265358979;
// In Control.w beside a kind's options (noise, voronoi, normal map, warp): the
// node is seamless. A blur carries it in Values[0].y, its Control.w being its pass.
const uint SEAMLESS = 256u;

vec3 Encode(vec3 linear) {
	linear = clamp(linear, vec3(0.0), vec3(1.0));
	return mix(
		12.92 * linear, 1.055 * pow(linear, vec3(1.0 / 2.4)) - 0.055, greaterThan(linear, vec3(0.0031308))
	);
}
vec4 Quantize(vec4 bytes) {
#ifdef IMAGEGRAPH_WIDE
	return floor(clamp(bytes, vec4(0.0), vec4(255.0)) * 257.0 + 0.5) / 257.0;
#else
	return floor(clamp(bytes, vec4(0.0), vec4(255.0)) + 0.5);
#endif
}
vec4 Read(sampler2D image, ivec2 pixel) {
	return Quantize(texelFetch(image, pixel, 0) * 255.0);
}
vec4 At(ivec2 pixel, bool clampEdges) {
	if (clampEdges) pixel = clamp(pixel, ivec2(0), node.Extents.zw - 1);
	if (any(lessThan(pixel, ivec2(0))) || any(greaterThanEqual(pixel, node.Extents.zw))) return vec4(0.0);
	return Read(firstImage, pixel);
}
// `index` wrapped into [0, size): the image or lattice repeating past its edges.
ivec2 WrapIndex(ivec2 index, ivec2 size) {
	return index - size * ivec2(floor(vec2(index) / vec2(size)));
}
vec4 AtWrapped(ivec2 pixel) {
	return Read(firstImage, WrapIndex(pixel, node.Extents.zw));
}
// Sample with the image repeating past its edges. Mirrors detail::SampleWrapped.
vec4 SampleWrapped(vec2 position) {
	if (any(isnan(position)) || any(isinf(position))) return vec4(0.0);
	if (node.Control.y == 0u) return AtWrapped(ivec2(floor(position)));
	position -= 0.5;
	ivec2 corner = ivec2(floor(position));
	vec2 fraction = position - vec2(corner);
	vec4 total = vec4(0.0);
	for (int row = 0; row < 2; row++) {
		for (int column = 0; column < 2; column++) {
			vec4 pixel = AtWrapped(corner + ivec2(column, row));
			float weight =
				(column == 0 ? 1.0 - fraction.x : fraction.x) * (row == 0 ? 1.0 - fraction.y : fraction.y);
			total.rgb += pixel.rgb * (pixel.a / 255.0) * weight;
			total.a += pixel.a * weight;
		}
	}
	if (total.a > 0.0) total.rgb *= 255.0 / total.a;
	return total;
}
vec4 Sample(vec2 position, bool clampEdges) {
	if (any(isnan(position)) || any(isinf(position))) return vec4(0.0);
	if (node.Control.y == 0u) {
		if (any(lessThan(position, vec2(0.0))) || any(greaterThanEqual(position, vec2(node.Extents.zw))))
			return vec4(0.0);
		return At(ivec2(floor(position)), false);
	}
	if (any(lessThan(position, vec2(-0.5))) || any(greaterThan(position, vec2(node.Extents.zw) + 0.5)))
		return vec4(0.0);
	position -= 0.5;
	ivec2 corner = ivec2(floor(position));
	vec2 fraction = position - vec2(corner);
	vec4 total = vec4(0.0);
	for (int row = 0; row < 2; row++) {
		for (int column = 0; column < 2; column++) {
			vec4 pixel = At(corner + ivec2(column, row), clampEdges);
			float weight =
				(column == 0 ? 1.0 - fraction.x : fraction.x) * (row == 0 ? 1.0 - fraction.y : fraction.y);
			total.rgb += pixel.rgb * (pixel.a / 255.0) * weight;
			total.a += pixel.a * weight;
		}
	}
	if (total.a > 0.0) total.rgb *= 255.0 / total.a;
	return total;
}

// image.lookup sampling at normalized coordinates. node.Control.w: 0 clamp, 1 repeat,
// 2 transparent outside. Mirrors detail::Lookup in imagegraph/src/Pixels.hpp.
vec4 LookupTexel(ivec2 pixel) {
	ivec2 size = node.Extents.zw;
	if (node.Control.w == 1u) pixel = WrapIndex(pixel, size);
	return At(pixel, true);
}
vec4 Lookup(vec2 uv) {
	if (any(isnan(uv)) || any(isinf(uv))) return vec4(0.0);
	if (node.Control.w == 2u && (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))))
		return vec4(0.0);
	vec2 position = uv * vec2(node.Extents.zw);
	if (node.Control.y == 0u) return LookupTexel(ivec2(floor(position)));
	position -= 0.5;
	ivec2 corner = ivec2(floor(position));
	vec2 fraction = position - vec2(corner);
	vec4 total = vec4(0.0);
	for (int row = 0; row < 2; row++) {
		for (int column = 0; column < 2; column++) {
			vec4 pixel = LookupTexel(corner + ivec2(column, row));
			float weight =
				(column == 0 ? 1.0 - fraction.x : fraction.x) * (row == 0 ? 1.0 - fraction.y : fraction.y);
			total.rgb += pixel.rgb * (pixel.a / 255.0) * weight;
			total.a += pixel.a * weight;
		}
	}
	if (total.a > 0.0) total.rgb *= 255.0 / total.a;
	return total;
}

uint Mix(uint x) {
	x ^= x >> 16;
	x *= 0x7feb352du;
	x ^= x >> 15;
	x *= 0x846ca68bu;
	x ^= x >> 16;
	return x;
}
uint Lattice(ivec2 cell, uint seed) {
	return Mix(uint(cell.x) ^ Mix(uint(cell.y) ^ Mix(seed)));
}
float Unit(uint hash) {
	return float(hash) * (1.0 / 4294967296.0);
}
float Fade(float t) {
	return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
}
// A lattice cell wrapped every `period` cells; 0 leaves it. Mirrors detail::Wrap.
ivec2 WrapCell(ivec2 cell, int period) {
	return period <= 0 ? cell : WrapIndex(cell, ivec2(period));
}
float LatticeNoise(uint type, vec2 position, uint seed, int period) {
	vec2 floored = floor(position);
	ivec2 cell = ivec2(floored);
	vec2 t = position - floored;
	float corners[4];
	for (int index = 0; index < 4; index++) {
		ivec2 offset = ivec2(index & 1, index >> 1);
		uint hash = Lattice(WrapCell(cell + offset, period), seed);
		if (type == 0u)
			corners[index] = Unit(hash);
		else {
			float angle = Unit(hash) * 2.0 * PI;
			corners[index] = dot(vec2(cos(angle), sin(angle)), t - vec2(offset));
		}
	}
	vec2 fade = vec2(Fade(t.x), Fade(t.y));
	float value = mix(mix(corners[0], corners[1], fade.x), mix(corners[2], corners[3], fade.x), fade.y);
	return type == 0u ? value : 0.5 + value * 0.70710678;
}
// Values[1]: direction in radians, cycles per cell, bandwidth, impulses per cell.
// Mirrors detail::GaborField in imagegraph/src/WaveNoise.hpp.
float GaborNoise(vec2 position, uint seed, int period) {
	vec4 options = node.Values[1];
	vec2 along = vec2(cos(options.x), sin(options.x));
	vec2 floored = floor(position);
	ivec2 cell = ivec2(floored);
	vec2 offset = position - floored;
	uint impulses = uint(options.w);
	float falloff = PI * options.z * options.z;
	float sum = 0.0;
	for (int j = -1; j <= 1; j++)
		for (int i = -1; i <= 1; i++) {
			uint hash = Lattice(WrapCell(cell + ivec2(i, j), period), seed);
			for (uint impulse = 0u; impulse < impulses; impulse++) {
				hash = Mix(hash + 0x9e3779b9u);
				float x = Unit(hash);
				hash = Mix(hash);
				vec2 delta = offset - vec2(i, j) - vec2(x, Unit(hash));
				hash = Mix(hash);
				float weight = Unit(hash) * 2.0 - 1.0;
				hash = Mix(hash);
				float phase = Unit(hash);
				float r2 = dot(delta, delta);
				if (r2 >= 1.0) continue;
				float window = (1.0 - r2) * (1.0 - r2) * exp(-falloff * r2);
				sum += weight * window * cos(2.0 * PI * (options.y * dot(delta, along) + phase));
			}
		}
	float deviation = sqrt(options.w / 6.0 / (2.0 * options.z * options.z + 1.6));
	return 0.5 + sum / (6.0 * deviation);
}
float Fractal(uint type, vec2 position, uint octaves, float lacunarity, float gain, uint seed) {
	float sum = 0.0, amplitude = 1.0, norm = 0.0, frequency = 1.0;
	for (uint octave = 0u; octave < octaves; octave++) {
		uint octaveSeed = seed + octave * 0x9e3779b9u;
		sum += amplitude * (type == 2u ? GaborNoise(position * frequency, octaveSeed, 0)
									   : LatticeNoise(type, position * frequency, octaveSeed, 0));
		norm += amplitude;
		amplitude *= gain;
		frequency *= lacunarity;
	}
	return norm > 0.0 ? sum / norm : 0.0;
}
// The whole number of cells a seamless pattern repeats over. Mirrors detail::SeamlessCells.
int SeamlessCells(float cells) {
	return max(1, int(floor(cells + 0.5)));
}
// Seamless fractal noise at normalized `uv`. Mirrors detail::SeamlessNoiseAt.
float SeamlessFractal(uint type, vec2 uv, float scale, uint octaves, float lacunarity, float gain, uint seed) {
	float sum = 0.0, amplitude = 1.0, norm = 0.0, frequency = 1.0;
	for (uint octave = 0u; octave < octaves; octave++) {
		uint octaveSeed = seed + octave * 0x9e3779b9u;
		int period = SeamlessCells(scale * frequency);
		vec2 position = uv * float(period);
		sum += amplitude * (type == 2u ? GaborNoise(position, octaveSeed, period)
									   : LatticeNoise(type, position, octaveSeed, period));
		norm += amplitude;
		amplitude *= gain;
		frequency *= lacunarity;
	}
	return norm > 0.0 ? sum / norm : 0.0;
}
vec2 CellPoint(ivec2 cell, float randomness, uint seed, int period) {
	uint hash = Lattice(WrapCell(cell, period), seed);
	return vec2(0.5) + (vec2(Unit(hash), Unit(Mix(hash))) - 0.5) * randomness;
}
// x F1, y F2, z edge distance, w cell value.
vec4 Cells(vec2 position, float randomness, uint seed, bool edge, int period) {
	vec2 floored = floor(position);
	ivec2 cell = ivec2(floored);
	vec2 offset = position - floored;
	float f1 = 1e30, f2 = 1e30;
	ivec2 best = ivec2(0);
	vec2 near = vec2(0.0);
	for (int j = -1; j <= 1; j++)
		for (int i = -1; i <= 1; i++) {
			vec2 delta = vec2(i, j) + CellPoint(cell + ivec2(i, j), randomness, seed, period) - offset;
			float distance = length(delta);
			if (distance < f1) {
				f2 = f1;
				f1 = distance;
				best = ivec2(i, j);
				near = delta;
			} else if (distance < f2)
				f2 = distance;
		}
	float edgeDistance = 0.0;
	if (edge) {
		edgeDistance = 1e30;
		for (int j = -2; j <= 2; j++)
			for (int i = -2; i <= 2; i++) {
				if (ivec2(i, j) == best) continue;
				vec2 delta = vec2(i, j) + CellPoint(cell + ivec2(i, j), randomness, seed, period) - offset;
				vec2 across = delta - near;
				float span = length(across);
				if (span < 1e-9) continue;
				edgeDistance = min(edgeDistance, dot(0.5 * (near + delta), across) / span);
			}
	}
	return vec4(f1, f2, edgeDistance, Unit(Mix(Lattice(WrapCell(cell + best, period), seed) ^ 0x68bc21ebu)));
}
// A generator's position: normalized pixel centre, or the Vector input's red and green.
vec2 Position(ivec2 pixel) {
	vec2 uv = (vec2(pixel) + 0.5) / vec2(node.Extents.xy);
	if (node.Region.y == 0) return uv;
	ivec2 size = node.Region.zw;
	ivec2 read = clamp(ivec2(floor(uv * vec2(size))), ivec2(0), size - 1);
	return Read(firstImage, read).rg / 255.0;
}
vec4 Grey(float value) {
	return vec4(vec3(clamp(value, 0.0, 1.0) * 255.0), 255.0);
}
float Factor(vec4 pixel, uint channel) {
	if (channel == 4u) return dot(pixel.rgb, vec3(0.2126, 0.7152, 0.0722)) / 255.0;
	return pixel[channel] / 255.0;
}
float BlendChannel(uint mode, float back, float front) {
	if (mode == 1u) return back * front;
	if (mode == 2u) return back + front - back * front;
	if (mode == 3u) return back <= 0.5 ? 2.0 * back * front : 1.0 - 2.0 * (1.0 - back) * (1.0 - front);
	if (mode == 4u) return min(back + front, 1.0);
	if (mode == 5u) return max(back - front, 0.0);
	if (mode == 6u) {
		if (front <= 0.5) return back - (1.0 - 2.0 * front) * back * (1.0 - back);
		float d = back <= 0.25 ? ((16.0 * back - 12.0) * back + 4.0) * back : sqrt(back);
		return back + (2.0 * front - 1.0) * (d - back);
	}
	if (mode == 7u) return abs(back - front);
	return front;
}
float Arithmetic(uint operation, float a, float b) {
	if (operation == 0u) return a + b;
	if (operation == 1u) return a - b;
	if (operation == 2u) return a * b;
	if (operation == 3u) return b == 0.0 ? 0.0 : a / b;
	if (operation == 4u) return min(a, b);
	if (operation == 5u) return max(a, b);
	return pow(max(a, 0.0), b);
}
vec4 Ramp(float factor) {
	int count = node.Region.x;
	float first = node.StopPositions[0].x;
	if (factor <= first) return node.StopColours[0];
	float last = node.StopPositions[(count - 1) / 4][(count - 1) % 4];
	if (factor >= last) return node.StopColours[count - 1];
	int upper = 1;
	while (upper < count && node.StopPositions[upper / 4][upper % 4] <= factor)
		upper++;
	float low = node.StopPositions[(upper - 1) / 4][(upper - 1) % 4];
	float high = node.StopPositions[upper / 4][upper % 4];
	uint interpolation = node.Control.w >> 4;
	if (interpolation == 1u) return node.StopColours[upper - 1];
	float t = (factor - low) / (high - low);
	if (interpolation == 2u) t = t * t * (3.0 - 2.0 * t);
	return mix(node.StopColours[upper - 1], node.StopColours[upper], t);
}
vec4 Input(int index, ivec2 pixel) {
	if (index == 1) return Read(secondImage, pixel);
	if (index == 2) return Read(thirdImage, pixel);
	if (index == 3) return Read(fourthImage, pixel);
	return Read(firstImage, pixel);
}
// One period of a wave, at `d` periods. Mirrors detail::Profiled.
float Profiled(uint profile, float d) {
	float fraction = d - floor(d);
	if (profile == 0u) return 0.5 - 0.5 * cos(2.0 * PI * d);
	if (profile == 1u) return fraction;
	return 1.0 - abs(2.0 * fraction - 1.0);
}
float WaveAt(vec2 uv) {
	uint options = node.Control.w;
	float d = (options & 15u) == 0u ? dot(uv, vec2(cos(node.Values[0].y), sin(node.Values[0].y))) * node.Values[0].x
									 : length(uv - 0.5) * node.Values[0].x;
	if (node.Values[0].w != 0.0)
		d += node.Values[0].w *
			 (Fractal(0u, uv * node.Values[1].x, uint(node.Values[1].y), 2.0, 0.5, uint(node.Region.x)) * 2.0 - 1.0);
	d += node.Values[0].z;
	return Profiled(options >> 4, d);
}
// Values[0]: cells, ridges per cell, bandwidth, waves per cell. Values[1]: direction and most it
// turns, in radians, and the cells of the noise that turns it. Mirrors detail::PhasorField.
float PhasorAt(vec2 uv) {
	vec4 options = node.Values[0];
	bool seamless = (node.Control.w & SEAMLESS) != 0u;
	int period = seamless ? SeamlessCells(options.x) : 0, turns = seamless ? SeamlessCells(node.Values[1].z) : 0;
	float cells = seamless ? float(period) : options.x;
	float turnCells = (seamless ? float(turns) : node.Values[1].z) / cells;
	uint seed = uint(node.Region.x), impulses = uint(options.w);
	vec2 position = uv * cells, floored = floor(position), offset = position - floored;
	ivec2 cell = ivec2(floored);
	float falloff = PI * options.z * options.z;
	vec2 sum = vec2(0.0);
	for (int j = -1; j <= 1; j++)
		for (int i = -1; i <= 1; i++) {
			uint hash = Lattice(WrapCell(cell + ivec2(i, j), period), seed);
			for (uint impulse = 0u; impulse < impulses; impulse++) {
				hash = Mix(hash + 0x9e3779b9u);
				float x = Unit(hash);
				hash = Mix(hash);
				vec2 place = vec2(x, Unit(hash));
				hash = Mix(hash);
				float phase = Unit(hash);
				vec2 delta = offset - vec2(i, j) - place;
				float r2 = dot(delta, delta);
				if (r2 >= 1.0) continue;
				float radians_ = node.Values[1].x;
				if (node.Values[1].y > 0.0)
					radians_ += node.Values[1].y *
								(2.0 * LatticeNoise(
										   1u, (vec2(cell + ivec2(i, j)) + place) * turnCells, seed ^ 0x5bd1e995u, turns
									   ) - 1.0);
				float window = (1.0 - r2) * (1.0 - r2) * exp(-falloff * r2);
				float angle = 2.0 * PI * (options.y * dot(delta, vec2(cos(radians_), sin(radians_))) + phase);
				sum += window * vec2(cos(angle), sin(angle));
			}
		}
	return Profiled(node.Control.w & 15u, dot(sum, sum) > 0.0 ? atan(sum.y, sum.x) / (2.0 * PI) : 0.0);
}

// Unit length, or +Z for a vector too short to have a direction. The three functions below
// mirror imagegraph/src/Surface.hpp.
vec3 UnitVector(vec3 v) {
	float size = length(v);
	return size < 1e-6 ? vec3(0.0, 0.0, 1.0) : v / size;
}
// image.project. Region: shape, normal present. Values: position range, size; sharpness,
// facing, camera reach. StopColours[0..2]: the projector's rows with its centre in w.
vec4 Projected(vec4 position, vec4 normal) {
	if (position.a <= 0.0) return vec4(0.0);
	vec3 centre = vec3(node.StopColours[0].w, node.StopColours[1].w, node.StopColours[2].w);
	vec3 from = node.Values[0].x + position.rgb / 255.0 * (node.Values[0].y - node.Values[0].x) - centre;
	vec3 at = vec3(
		dot(node.StopColours[0].xyz, from), dot(node.StopColours[1].xyz, from), dot(node.StopColours[2].xyz, from)
	);
	vec3 facing = vec3(0.0, 0.0, 1.0);
	if (node.Region.y != 0) {
		vec3 decoded = normal.rgb / 127.5 - 1.0;
		facing = UnitVector(vec3(
			dot(node.StopColours[0].xyz, decoded),
			dot(node.StopColours[1].xyz, decoded),
			dot(node.StopColours[2].xyz, decoded)
		));
	}
	vec2 size = node.Values[0].zw;
	int shape = node.Region.x;
	if (shape == 1) {
		vec3 weights = pow(max(abs(facing), vec3(1e-12)), vec3(node.Values[1].x));
		weights /= weights.x + weights.y + weights.z;
		vec2 sides[3] = vec2[3](
			vec2(facing.x < 0.0 ? at.z : -at.z, -at.y),
			vec2(at.x, facing.y < 0.0 ? -at.z : at.z),
			vec2(facing.z < 0.0 ? -at.x : at.x, -at.y)
		);
		vec4 total = vec4(0.0);
		for (int side = 0; side < 3; side++) {
			vec4 pixel = Lookup(sides[side] / size + 0.5);
			total.rgb += pixel.rgb * (pixel.a / 255.0) * weights[side];
			total.a += pixel.a * weights[side];
		}
		if (total.a > 0.0) total.rgb *= 255.0 / total.a;
		return total;
	}
	vec2 uv = vec2(0.5);
	vec3 back = vec3(0.0, 0.0, 1.0);
	if (shape == 0)
		uv += vec2(at.x, -at.y) / size;
	else if (shape == 2) {
		uv += vec2(atan(at.x, at.z) / (2.0 * PI), -at.y) / size;
		back = UnitVector(vec3(at.x, 0.0, at.z));
	} else if (shape == 3) {
		back = UnitVector(at);
		uv += vec2(atan(at.x, at.z) / (2.0 * PI), -asin(clamp(back.y, -1.0, 1.0)) / PI) / size;
	} else {
		float depth = -at.z;
		if (depth <= 1e-6) return vec4(0.0);
		uv += vec2(at.x, -at.y) / (2.0 * depth * node.Values[1].z) * vec2(size.y / size.x, 1.0);
		back = UnitVector(-at);
	}
	if (node.Values[1].y > -1.0 && dot(facing, back) < node.Values[1].y) return vec4(0.0);
	return Lookup(uv);
}
// image.curves. StopColours hold input, output and slope for each of Region.x points.
float Curve(float x) {
	int count = node.Region.x;
	if (x <= node.StopColours[0].x) return node.StopColours[0].y;
	if (x >= node.StopColours[count - 1].x) return node.StopColours[count - 1].y;
	int upper = 1;
	while (upper + 1 < count && node.StopColours[upper].x <= x)
		upper++;
	vec3 low = node.StopColours[upper - 1].xyz, high = node.StopColours[upper].xyz;
	float width = high.x - low.x, t = (x - low.x) / width;
	float t2 = t * t, t3 = t2 * t;
	return low.y * (2.0 * t3 - 3.0 * t2 + 1.0) + width * low.z * (t3 - 2.0 * t2 + t) +
		   high.y * (3.0 * t2 - 2.0 * t3) + width * high.z * (t3 - t2);
}
// image.normal_blend: the detail turned by the arc from +Z to the base.
vec4 BlendNormals(vec4 base, vec4 detail) {
	vec3 under = UnitVector(base.rgb / 127.5 - 1.0);
	vec3 over = vec3(0.0, 0.0, 1.0);
	if (node.Region.y != 0) {
		over = UnitVector(detail.rgb / 127.5 - 1.0);
		over = UnitVector(vec3(over.xy * node.Values[0].x, over.z));
	}
	vec3 t = vec3(under.xy, max(under.z + 1.0, 1e-4));
	vec3 u = vec3(-over.xy, over.z);
	vec3 normal = UnitVector(t * (dot(t, u) / t.z) - u);
	return vec4((normal * 0.5 + 0.5) * 255.0, base.a);
}

// image.reduce. Mirrors imagegraph/src/Reduce.hpp.
const uint REDUCE_COLOUR = 0u, REDUCE_DATA = 1u, REDUCE_NORMAL = 2u, REDUCE_ROUGHNESS = 3u, REDUCE_CUTOUT = 4u;
// A cutout's alpha for each pixel of this workgroup's 8 by 8 tile, or -1 outside the image.
shared float tileAlpha[64];
shared float tileCovered[64];

vec3 Decode(vec3 encoded) {
	return mix(encoded / 12.92, pow((encoded + 0.055) / 1.055, vec3(2.4)), greaterThan(encoded, vec3(0.04045)));
}
float LostVariance(float length) {
	if (length >= 1.0) return 0.0;
	float lost = 2.0 * (1.0 - length * length) / max(length * (3.0 - length * length), 1e-6);
	return max(lost - 2e-5, 0.0);
}
// The block `pixel` stands for, and in `covered` its share at or above the threshold.
vec4 Reduced(ivec2 pixel, uint map, out float covered) {
	ivec2 size = node.Extents.zw, first = pixel * size / node.Extents.xy;
	ivec2 last = max(first + 1, (pixel + 1) * size / node.Extents.xy);
	bool colour = map == REDUCE_COLOUR || map == REDUCE_CUTOUT;
	bvec4 rough = bvec4(false);
	if (map == REDUCE_ROUGHNESS)
		for (int channel = 0; channel < 4; channel++)
			rough[channel] = (node.Control.w & (16u << channel)) != 0u;
	vec4 total = vec4(0.0);
	vec3 plain = vec3(0.0), direction = vec3(0.0);
	covered = 0.0;
	for (int row = first.y; row < last.y; row++)
		for (int column = first.x; column < last.x; column++) {
			vec4 value = Read(firstImage, ivec2(column, row));
			if (value.a >= node.Values[0].x * 255.0) covered += 1.0;
			if (colour) {
				vec3 linear = Decode(value.rgb / 255.0);
				total += vec4(linear * value.a, value.a);
				plain += linear;
			} else if (map == REDUCE_NORMAL) {
				direction += UnitVector(value.rgb / 127.5 - 1.0);
				total.a += value.a;
			} else {
				vec4 square = value * value / 65025.0;
				total += mix(value, square * square, rough);
				if (map == REDUCE_ROUGHNESS && node.Region.y != 0)
					direction += UnitVector(Read(secondImage, ivec2(column, row)).rgb / 127.5 - 1.0);
			}
		}
	float weight = float((last.x - first.x) * (last.y - first.y));
	covered /= weight;
	vec4 result = total / weight;
	if (colour)
		result.rgb = Encode(total.a > 0.0 ? total.rgb / total.a : plain / weight) * 255.0;
	else if (map == REDUCE_NORMAL)
		result.rgb = (UnitVector(direction / weight) * 0.5 + 0.5) * 255.0;
	else if (map == REDUCE_ROUGHNESS) {
		float lost = node.Region.y != 0 ? LostVariance(length(direction) / weight) : 0.0;
		result = mix(result, sqrt(sqrt(min(result + lost, vec4(1.0)))) * 255.0, rough);
	}
	return result;
}
// Keeps as many pixels of the tile as the input had share above the threshold, the most
// opaque first. Every invocation of the workgroup must come here.
vec4 ReducedCutout(ivec2 pixel, bool inside) {
	uint index = gl_LocalInvocationIndex;
	float covered = 0.0;
	vec4 result = vec4(0.0);
	if (inside) {
		result = Reduced(pixel, REDUCE_CUTOUT, covered);
		result.a = floor(result.a * 257.0 + 0.5) / 257.0;
	}
	tileAlpha[index] = inside ? result.a : -1.0;
	tileCovered[index] = covered;
	memoryBarrierShared();
	barrier();
	float share = 0.0, rank = 0.0;
	for (uint other = 0u; other < 64u; other++) {
		if (tileAlpha[other] < 0.0) continue;
		share += tileCovered[other];
		if (tileAlpha[other] > result.a || (tileAlpha[other] == result.a && other < index)) rank += 1.0;
	}
	float threshold = node.Values[0].x * 255.0;
	result.a = rank < floor(share + 0.5) ? max(result.a, min(threshold + 1.0, 255.0))
										 : min(result.a, max(threshold - 1.0, 0.0));
	return result;
}

// image.scatter. Mirrors imagegraph/src/Scatter.hpp from the pixel's side: every copy near enough is
// asked whether it covers the pixel. Region: seed, density present, copies in a cell, cells along a
// side. Values: size and its share of chance, turn either way; turn, depth, lean, cells to look round.
float Draw(inout uint hash) {
	hash = Mix(hash + 0x9e3779b9u);
	return Unit(hash);
}
vec4 Scattered(ivec2 pixel) {
	int cells = node.Region.w, reach = int(node.Values[1].w);
	vec2 place = (vec2(pixel) + 0.5) / vec2(node.Extents.xy) * float(cells);
	ivec2 own = ivec2(floor(place));
	vec2 within = place - vec2(own);
	vec4 options = node.Values[0], result = vec4(0.0);
	float highest = -1e30;
	uint best = 0u;
	for (int j = -reach; j <= reach; j++)
		for (int i = -reach; i <= reach; i++) {
			ivec2 cell = WrapCell(own + ivec2(i, j), cells);
			uint hash = Lattice(cell, uint(node.Region.x));
			for (int index = 0; index < node.Region.z; index++) {
				vec2 middle, size, lean;
				middle.x = Draw(hash);
				middle.y = Draw(hash);
				size.x = options.x * (1.0 - options.z * Draw(hash));
				size.y = options.y * (1.0 - options.z * Draw(hash));
				float turn = node.Values[1].x + options.w * (Draw(hash) * 2.0 - 1.0);
				float level = node.Values[1].y * Draw(hash);
				lean.x = node.Values[1].z * (Draw(hash) * 2.0 - 1.0);
				lean.y = node.Values[1].z * (Draw(hash) * 2.0 - 1.0);
				float chance = Draw(hash);
				Draw(hash);
				vec2 away = within - vec2(i, j) - middle;
				vec2 along = vec2(cos(turn), sin(turn));
				vec2 at = vec2(dot(along, away), along.x * away.y - along.y * away.x) / size;
				if (any(greaterThan(abs(at), vec2(0.5)))) continue;
				if (node.Region.y != 0) {
					ivec2 canvas = textureSize(secondImage, 0);
					ivec2 read = ivec2((vec2(cell) + middle) / float(cells) * vec2(canvas));
					if (chance >= Read(secondImage, clamp(read, ivec2(0), canvas - 1)).r / 255.0) continue;
				}
				vec4 stamp = Lookup(at + 0.5);
				if (stamp.a < 127.5) continue;
				float height = level + (1.0 - node.Values[1].y) * stamp.r / 255.0 + 2.0 * dot(lean, at);
				if (height < highest || (height == highest && hash <= best)) continue;
				highest = height;
				best = hash;
				result = vec4(height * 255.0, stamp.g, Unit(hash) * 255.0, 255.0);
			}
		}
	return result;
}

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy) + ivec2(0, int(node.Parameters.w));
	bool inside = all(lessThan(pixel, node.Extents.xy));
	vec4 cutout = vec4(0.0);
	if ((node.Control.x & 255u) == 26u && (node.Control.w & 15u) == REDUCE_CUTOUT)
		cutout = ReducedCutout(pixel, inside);
	if (!inside) return;
	vec4 result = vec4(0.0);
	uint kind = node.Control.x & 255u;
	if (kind == 0u) {
		vec4 sampled = texelFetch(firstImage, pixel, 0);
		if ((node.Control.z & 2u) != 0u) sampled = vec4(sampled.rrr, 1.0);
		if ((node.Control.z & 4u) != 0u) sampled = vec4(sampled.r, 0.0, 0.0, 1.0);
		if ((node.Control.z & 1u) != 0u) sampled.rgb = Encode(sampled.rgb);
		result = sampled * 255.0;
	} else if (kind == 1u) {
		result = node.Colour;
	} else if (kind == 2u) {
		vec2 position = (vec2(pixel) + 0.5) * vec2(node.Extents.zw) / vec2(node.Extents.xy);
		result = Sample(position, true);
	} else if (kind == 3u) {
		result = At(node.Region.xy + pixel, false);
	} else if (kind == 4u) {
		vec2 centre = vec2(pixel) + 0.5;
		vec2 position = vec2(dot(node.Affine.xy, centre), dot(node.Affine.zw, centre)) + node.Parameters.xy;
		result = Sample(position, false);
	} else if (kind == 5u) {
		ivec2 source = pixel;
		if (node.Region.x != 0) source.x = node.Extents.z - 1 - pixel.x;
		if (node.Region.y != 0) source.y = node.Extents.w - 1 - pixel.y;
		result = At(source, false);
	} else if (kind == 6u) {
		vec4 background = At(pixel, false);
		vec4 foreground = Read(secondImage, pixel);
		float opacity = node.Parameters.z;
		if (node.Region.y != 0) opacity *= Read(thirdImage, pixel).r / 255.0;
		uint mode = node.Control.w;
		if (mode == 0u) {
			float front = foreground.a / 255.0 * opacity;
			float back = background.a / 255.0 * (1.0 - front);
			float alpha = front + back;
			if (alpha > 0.0)
				result = vec4((foreground.rgb * front + background.rgb * back) / alpha, alpha * 255.0);
		} else {
			float source = foreground.a / 255.0 * opacity;
			float backdrop = background.a / 255.0;
			float alpha = source + backdrop * (1.0 - source);
			if (alpha > 0.0) {
				for (int channel = 0; channel < 3; channel++) {
					float cb = background[channel] / 255.0, cs = foreground[channel] / 255.0;
					float mixed = (1.0 - source) * backdrop * cb + (1.0 - backdrop) * source * cs +
								  source * backdrop * BlendChannel(mode, cb, cs);
					result[channel] = mixed / alpha * 255.0;
				}
				result.a = alpha * 255.0;
			}
		}
	} else if (kind == 7u) {
		vec2 uv = Position(pixel);
		uint type = node.Control.w & 15u;
		if ((node.Control.w & SEAMLESS) != 0u)
			result = Grey(SeamlessFractal(
				type, uv, node.Values[0].x, uint(node.Values[0].y), node.Values[0].z, node.Values[0].w, uint(node.Region.x)
			));
		else
			result = Grey(Fractal(
				type, uv * node.Values[0].x, uint(node.Values[0].y), node.Values[0].z, node.Values[0].w, uint(node.Region.x)
			));
	} else if (kind == 8u) {
		vec2 uv = Position(pixel);
		uint feature = node.Control.w & 15u;
		int period = (node.Control.w & SEAMLESS) != 0u ? SeamlessCells(node.Values[0].x) : 0;
		float cellsAcross = period > 0 ? float(period) : node.Values[0].x;
		vec4 cells = Cells(uv * cellsAcross, node.Values[0].y, uint(node.Region.x), feature == 3u, period);
		float value = feature == 0u   ? cells.x
					  : feature == 1u ? cells.y
					  : feature == 2u ? cells.y - cells.x
					  : feature == 3u ? cells.z
									  : cells.w;
		result = Grey(value);
	} else if (kind == 9u) {
		vec2 uv = Position(pixel);
		vec2 start = node.Values[0].xy, along = node.Values[0].zw - start;
		float t = node.Control.w == 0u ? dot(uv - start, along) / dot(along, along) : length(uv - start) / length(along);
		result = Grey(t);
	} else if (kind == 10u) {
		result = Grey(WaveAt(Position(pixel)));
	} else if (kind == 11u) {
		result = Ramp(Factor(At(pixel, false), node.Control.w & 15u));
	} else if (kind == 12u) {
		result = At(pixel, false);
		for (int channel = 0; channel < 4; channel++) {
			if ((node.Control.w & (1u << channel)) == 0u) continue;
			float t = (result[channel] / 255.0 - node.Values[0].x) / (node.Values[0].y - node.Values[0].x);
			if (node.Values[1].y != 0.0) t = clamp(t, 0.0, 1.0);
			if (t > 0.0) t = pow(t, 1.0 / node.Values[1].x);
			result[channel] = (node.Values[0].z + t * (node.Values[0].w - node.Values[0].z)) * 255.0;
		}
	} else if (kind == 13u) {
		result = At(pixel, false);
		vec4 other = node.Region.y != 0 ? Read(secondImage, pixel) / 255.0 : node.Values[0];
		uint operation = node.Control.w & 15u, mask = node.Control.w >> 4;
		for (int channel = 0; channel < 4; channel++)
			if ((mask & (1u << channel)) != 0u)
				result[channel] = Arithmetic(operation, result[channel] / 255.0, other[channel]) * 255.0;
	} else if (kind == 14u) {
		for (int channel = 0; channel < 4; channel++) {
			int pick = node.Region[channel];
			if (pick == -1)
				result[channel] = 0.0;
			else if (pick == -2)
				result[channel] = 255.0;
			else
				result[channel] = Input(pick >> 2, pixel)[pick & 3];
		}
	} else if (kind == 15u) {
		result = At(pixel, false);
		for (int channel = 0; channel < 4; channel++)
			if ((node.Control.w & (1u << channel)) != 0u) result[channel] = 255.0 - result[channel];
	} else if (kind == 16u) {
		// Pass 0 premultiplies and blurs rows into wide scratch; pass 1 blurs columns of
		// the scratch and unpremultiplies.
		int reach = int(ceil(node.Values[0].x));
		float sigma = node.Values[0].x / 3.0;
		bool vertical = node.Control.w == 1u;
		vec4 sum = vec4(0.0);
		float total = 0.0;
		for (int offset = -reach; offset <= reach; offset++) {
			float weight = exp(-float(offset * offset) / (2.0 * sigma * sigma));
			total += weight;
			ivec2 at = pixel + (vertical ? ivec2(0, offset) : ivec2(offset, 0));
			at = node.Values[0].y != 0.0 ? WrapIndex(at, node.Extents.zw) : clamp(at, ivec2(0), node.Extents.zw - 1);
			vec4 texel = texelFetch(firstImage, at, 0);
			if (!vertical) {
				texel = Quantize(texel * 255.0) / 255.0;
				texel.rgb *= texel.a;
			}
			sum += texel * weight;
		}
		sum /= total;
		if (!vertical)
			result = sum * 255.0;
		else {
			result.a = sum.a * 255.0;
			if (sum.a > 0.0) result.rgb = sum.rgb / sum.a * 255.0;
		}
	} else if (kind == 17u) {
		uint channel = node.Control.w & 15u;
		float strength = node.Values[0].x;
		bool seamless = (node.Control.w & SEAMLESS) != 0u;
		vec4 right = seamless ? AtWrapped(pixel + ivec2(1, 0)) : At(pixel + ivec2(1, 0), true);
		vec4 left = seamless ? AtWrapped(pixel - ivec2(1, 0)) : At(pixel - ivec2(1, 0), true);
		vec4 below = seamless ? AtWrapped(pixel + ivec2(0, 1)) : At(pixel + ivec2(0, 1), true);
		vec4 above = seamless ? AtWrapped(pixel - ivec2(0, 1)) : At(pixel - ivec2(0, 1), true);
		float dx = (Factor(right, channel) - Factor(left, channel)) * 0.5 * strength;
		float dy = (Factor(below, channel) - Factor(above, channel)) * 0.5 * strength;
		vec3 normal = normalize(vec3(-dx, ((node.Control.w >> 4) & 15u) != 0u ? -dy : dy, 1.0));
		result = vec4((normal * 0.5 + 0.5) * 255.0, 255.0);
	} else if (kind == 18u) {
		vec2 vector = Read(secondImage, pixel).rg / 255.0;
		vec2 position = vec2(pixel) + 0.5 + (vector * 2.0 - 1.0) * node.Values[0].x;
		if ((node.Control.w & SEAMLESS) != 0u)
			result = SampleWrapped(position);
		else
			result = Sample(clamp(position, vec2(0.5), vec2(node.Extents.zw) - 0.5), true);
	} else if (kind == 20u) {
		vec4 vector = Read(secondImage, pixel);
		if (vector.a > 0.0) result = Lookup(vector.rg / 255.0 * node.Values[0].xy + node.Values[0].zw);
	} else if (kind == 23u) {
		result = Projected(Read(secondImage, pixel), node.Region.y != 0 ? Read(thirdImage, pixel) : vec4(0.0));
	} else if (kind == 24u) {
		result = At(pixel, false);
		for (int channel = 0; channel < 4; channel++)
			if ((node.Control.w & (1u << channel)) != 0u) result[channel] = Curve(result[channel] / 255.0) * 255.0;
	} else if (kind == 25u) {
		result = BlendNormals(At(pixel, false), node.Region.y != 0 ? Read(secondImage, pixel) : vec4(0.0));
	} else if (kind == 26u) {
		uint map = node.Control.w & 15u;
		float covered;
		result = map == REDUCE_CUTOUT ? cutout : Reduced(pixel, map, covered);
	} else if (kind == 27u) {
		result = Scattered(pixel);
	} else if (kind == 28u) {
		result = Grey(PhasorAt(Position(pixel)));
	} else if (kind == 29u) {
		vec2 away = (vec2(pixel) + 0.5) / vec2(node.Extents.xy) - node.Values[0].xy;
		float turn = (dot(away, away) > 0.0 ? atan(away.y, away.x) / (2.0 * PI) : 0.0) - node.Values[0].z;
		result = vec4((turn - floor(turn)) * 255.0, min(length(away) / node.Values[0].w, 1.0) * 255.0, 0.0, 255.0);
	}
	uint stored = node.Control.x >> 8;
	result = vec4(
		result[stored & 3u], result[(stored >> 2) & 3u], result[(stored >> 4) & 3u], result[(stored >> 6) & 3u]
	);
	imageStore(targetImage, pixel, Quantize(result) / 255.0);
}
