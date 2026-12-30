// Every imagegraph node kind as one compute dispatch. The including shader declares
// targetImage with its storage format and defines IMAGEGRAPH_WIDE for 16-bit storage.
// Inputs sample as four channels whatever they store; Control.x from bit 8 names the channel
// each stored component of the target takes, two bits each. What the kinds do is in
// imagegraph-kinds.glsl, but for those that only this shader draws: source, blur and reduce.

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

float StopPosition(int index) {
	return node.StopPositions[index / 4][index % 4];
}
vec4 StopColour(int index) {
	return node.StopColours[index];
}
#include "imagegraph-kinds.glsl"

// Where a generator draws: its own pixel, or where its Vector input points.
vec2 Place(ivec2 pixel) {
	return node.Region.y == 0 ? Centre(pixel) : Position(firstImage, pixel);
}

// The last input of a kind that may lack it, which Region.y says.
vec4 Optional(sampler2D image, ivec2 pixel) {
	return node.Region.y != 0 ? Read(image, pixel) : vec4(0.0);
}
vec4 Input(int index, ivec2 pixel) {
	if (index == 1) return Read(secondImage, pixel);
	if (index == 2) return Read(thirdImage, pixel);
	if (index == 3) return Read(fourthImage, pixel);
	return Read(firstImage, pixel);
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
		result = Resized(firstImage, pixel);
	} else if (kind == 3u) {
		result = Cropped(firstImage, pixel);
	} else if (kind == 4u) {
		result = Transformed(firstImage, pixel);
	} else if (kind == 5u) {
		result = Flipped(firstImage, pixel);
	} else if (kind == 6u) {
		result = Blended(At(firstImage, pixel, false), Read(secondImage, pixel), Optional(thirdImage, pixel));
	} else if (kind == 7u) {
		result = NoiseAt(Place(pixel));
	} else if (kind == 8u) {
		result = VoronoiAt(Place(pixel));
	} else if (kind == 9u) {
		result = GradientAt(Place(pixel));
	} else if (kind == 10u) {
		result = Grey(WaveAt(Place(pixel)));
	} else if (kind == 11u) {
		result = Ramped(At(firstImage, pixel, false));
	} else if (kind == 12u) {
		result = Levelled(At(firstImage, pixel, false));
	} else if (kind == 13u) {
		result = Calculated(At(firstImage, pixel, false), Optional(secondImage, pixel));
	} else if (kind == 14u) {
		// The input times four and its channel, or -1 for zero and -2 for one.
		for (int channel = 0; channel < 4; channel++) {
			int pick = node.Region[channel];
			result[channel] = pick < 0 ? (pick == -1 ? 0.0 : 255.0) : Input(pick >> 2, pixel)[pick & 3];
		}
	} else if (kind == 15u) {
		result = Inverted(At(firstImage, pixel, false));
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
		result = NormalAt(firstImage, pixel);
	} else if (kind == 18u) {
		result = Warped(firstImage, Read(secondImage, pixel), pixel);
	} else if (kind == 20u) {
		result = LookedUp(firstImage, Read(secondImage, pixel));
	} else if (kind == 23u) {
		result = Projected(firstImage, Read(secondImage, pixel), Optional(thirdImage, pixel));
	} else if (kind == 24u) {
		result = Curved(At(firstImage, pixel, false));
	} else if (kind == 25u) {
		result = BlendNormals(At(firstImage, pixel, false), Optional(secondImage, pixel));
	} else if (kind == 26u) {
		uint map = node.Control.w & 15u;
		float covered;
		result = map == REDUCE_CUTOUT ? cutout : Reduced(pixel, map, covered);
	} else if (kind == 27u) {
		result = Scattered(firstImage, secondImage, pixel);
	} else if (kind == 28u) {
		result = Grey(PhasorAt(Place(pixel)));
	} else if (kind == 29u) {
		result = PolarAt(Centre(pixel));
	}
	uint stored = node.Control.x >> 8;
	result = vec4(
		result[stored & 3u], result[(stored >> 2) & 3u], result[(stored >> 4) & 3u], result[(stored >> 6) & 3u]
	);
	imageStore(targetImage, pixel, Quantize(result) / 255.0);
}
