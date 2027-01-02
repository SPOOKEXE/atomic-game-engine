// The world's real geometry for rays (R08): the buffers `RayScene` fills and
// a traversal that finds the hit `GeometryScene::Closest` does: the same tests of a
// triangle and the same choice between two at one distance, over boxes that hold as much.
//
// Define RAY_SCENE_BUFFER as the first of its six storage buffer bindings in
// set 0, and RAY_SCENE_COLOUR as the sampler binding of the colour array, which
// cutouts read.

#include "clear-things.glsl"
#include "ray-tests.glsl"

struct RayNode {
	vec4 Low;  // xyz minimum, w first child or item (bits)
	// xyz maximum, w (bits) the item count, 0 for an inner node, in its low half, and in its
	// high half every bit an instance under it has in its mask
	vec4 High;
};
// `WideNode` in WideNodes.hpp: up to four children, each with a word as `RayWord` makes
// them and a box whose sides are bytes. A child's side is at `origin + scale * byte`.
struct RayWide {
	vec4 Origin; // w the scale along x
	uvec4 Words; // RAY_NO_CHILD past the last
	uvec4 Low;	 // the low sides along x, y and z, a byte a child, then the scale along y (bits)
	uvec4 High;	 // the high sides, then the scale along z (bits)
};
// World to mesh space is `dot(Rows[i].xyz, p - Position.xyz) + Rows[i].w`.
struct RayInstance {
	vec4 Rows[3];
	vec4 Position; // w twice the mesh's first `RayWide` (bits)
	uvec4 Where;   // first triangle, first material, mask, a plant's tint
};
struct RayTriangle {
	vec4 A; // w the triangle's index in its mesh (bits)
	vec4 B; // w its material run (bits)
	vec4 C; // w how much of it is leaf (bits), 0 for a mesh without paint
};
// Matched by `RayMaterial` in RayScene.hpp.
struct RayMaterial {
	vec4 Tint;	   // rgb, w flags (bits)
	vec4 Surface;  // rgb surface colour, w opacity
	vec4 Emission; // rgb radiance, w alpha cutoff, or the index of refraction of what has no cutoff
	vec4 Base;	   // the run's own colour
	// x scale and yz offset of the image in its sheet, w how much of a mirror shows, or the
	// thickness its colour is reached at of what is RAY_SOLID
	vec4 Cell;
	ivec4 Maps;	   // images: colour, normal, roughness, metalness; -1 for none
	ivec4 More;	   // images: emission, packed; roughness and metalness channels
	// specular factor, transmission, rows of tiles and the first (bits), or the mean of a solid's image
	vec4 Values;
};

const uint RAY_ALPHA_MODE = 3u;
const uint RAY_MIRROR = 4u;
const uint RAY_CUTOUT = 8u;
const uint RAY_PIXELATED = 16u;
// Its triangles are in the light list, so a surface may be sampled directly.
const uint RAY_LISTED = 32u;
// A box of plants: `Emission.w` is how much leaf a cubic metre of it has, `Values.y` the
// light a leaf sends out of its far side for each part off the near one, and `Values.x`
// the share of a plant's leaf that lies behind more of the same plant.
const uint RAY_HAZE = 64u;
// Smooth ground: the row heads the rows of its layers, as `RayScene::SyncGround` lays
// them out.
const uint RAY_LAYERS = 128u;
#ifdef RAY_PLANTS
// A plant's mesh, with paint on its corners and a tint on its instances.
const uint RAY_PLANT = 256u;
#endif
// The skin of something clear all the way through, which bends light on its way in and out.
const uint RAY_SOLID = 512u;

layout(set = 0, binding = RAY_SCENE_BUFFER + 0, std430) readonly buffer RayInstanceNodes { RayNode Data[]; } instanceNodes;
layout(set = 0, binding = RAY_SCENE_BUFFER + 1, std430) readonly buffer RayInstances { RayInstance Data[]; } rayInstances;
layout(set = 0, binding = RAY_SCENE_BUFFER + 2, std430) readonly buffer RayMeshNodes { RayWide Data[]; } meshNodes;
layout(set = 0, binding = RAY_SCENE_BUFFER + 3, std430) readonly buffer RayTriangles { RayTriangle Data[]; } rayTriangles;
// xy texture coordinate (bits), z octahedral normal, w paint.
layout(set = 0, binding = RAY_SCENE_BUFFER + 4, std430) readonly buffer RayCorners { uvec4 Data[]; } rayCorners;
layout(set = 0, binding = RAY_SCENE_BUFFER + 5, std430) readonly buffer RayMaterials { RayMaterial Data[]; } rayMaterials;
layout(set = 0, binding = RAY_SCENE_COLOUR) uniform sampler2DArray colourLayers;

const uint RAY_CAMERA = 1u, RAY_BOUNCE = 2u, RAY_SHADOW = 4u;
const uint RAY_CAMERA_BLENDED = 8u, RAY_BOUNCE_BLENDED = 16u, RAY_SHADOW_BLENDED = 32u;
// Ground is in none of those, so whatever else traces does not meet it.
const uint RAY_GROUND = 128u;
// Boxes of haze, which are in none of the others either.
const uint RAY_CAMERA_HAZE = 256u, RAY_BOUNCE_HAZE = 512u, RAY_SHADOW_HAZE = 1024u;
const uint RAY_ANY_HAZE = RAY_CAMERA_HAZE | RAY_BOUNCE_HAZE | RAY_SHADOW_HAZE;

// What `TraceScene` does with haze. A ray that looks for a surface meets a leaf of each
// box at a depth that `hazeSeed` and the box choose, so the nearest of them is as far off
// as it is through plants on average, however the boxes overlap. With `hazeSums` it stops
// at none, and `hazeDepth` grows by the leaf it goes through for each square metre.
uint hazeSeed = 0u;
bool hazeSums = false;
float hazeDepth = 0.0;
// Set once a ray that looks for a surface was in haze, so that where it ends is chance.
bool hazeMet = false;
// Where the haze it went through begins.
float hazeBegins = 1e30;
// Towards where the leaf a ray leaves was seen from, or zero when it leaves something
// else. A plant is no even haze: its own leaves are close round the leaf, on all sides but
// the one it was seen from.
vec3 hazeSeen = vec3(0.0);
// The part of a ray like that which its own plant stops, with `hazeSums`.
float hazeOwn = 0.0;
// With `hazeSums`, the haze that leaves less than a thousandth of the light, where it stops.
const float HAZE_DARK = 6.9078;
// With `coverSums` a ray stops at nothing light can shine through. It takes what each such
// surface leaves of it off `coverLeft`, in whatever order it comes to them, and
// `coverBegins` is how far off the nearest was. To look for them one behind the other would
// walk the trees again for each.
bool coverSums = false;
vec3 coverLeft = vec3(1.0);
float coverBegins = 1e30;
// A solid takes light by the metres in it, which come out in any order too: what a metre takes,
// in nepers, times how far off the ray leaves, less the same times how far off it came in.
// `coverOpen` is what a metre takes of the solids it came into and has not left, and `coverEnds`
// how far off the last side of any was.
vec3 coverDepth = vec3(0.0), coverOpen = vec3(0.0);
float coverEnds = 0.0;
// How many nodes `TraceScene` has read, and how many it may. A ray that would read more
// stops with what it has found so far, and `raySpent` says so.
uint raySteps = 0u, rayStepsMost = 0xffffffffu;
bool raySpent = false;

// The one instance the next rays go by, for whatever else lies at the same place.
const uint RAY_NO_INSTANCE = 0xffffffffu;
uint rayGoesBy = RAY_NO_INSTANCE;

// That part, where plants hide `hides` of themselves. It is what lies in the dark of the
// side one sees of a ball, lit from where the ray goes.
float RayOwnPlant(float hides, vec3 direction) {
	return hazeSeen == vec3(0.0) ? 0.0 : hides * 0.5 * (1.0 - dot(hazeSeen, direction));
}

// How far into its own plant a ray gets, in parts of how far it gets through many.
const float OWN_PLANT_DEPTH = 0.1;

uint RayHash(uint value) {
	value ^= value >> 16;
	value *= 0x21f0aaadu;
	value ^= value >> 15;
	value *= 0xd35a2d97u;
	value ^= value >> 15;
	return value;
}

// From where to where a ray is inside a box of haze. No place comes before its start, and
// the second is not past the first when it misses.
vec2 RayHazeSpan(RayInstance held, vec3 origin, vec3 direction) {
	vec3 offset = origin - held.Position.xyz, from, along;
	for (int axis = 0; axis < 3; ++axis) {
		from[axis] = dot(held.Rows[axis].xyz, offset) + held.Rows[axis].w;
		along[axis] = dot(held.Rows[axis].xyz, direction);
	}
	vec3 over = RayInverse(along), one = (-0.5 - from) * over, two = (0.5 - from) * over;
	vec3 low = min(one, two), high = max(one, two);
	return vec2(max(max(low.x, low.y), max(low.z, 0.0)), min(high.x, min(high.y, high.z)));
}

struct SceneHit {
	float Distance;
	uint Instance;
	uint Row;	   // the triangle's row
	uint Triangle; // its index in its mesh
	uint Material;
	vec2 Weights; // of the second and third corners
};

vec3 RayUnpackNormal(uint bits) {
	vec2 folded = unpackSnorm2x16(bits);
	vec3 normal = vec3(folded, 1.0 - abs(folded.x) - abs(folded.y));
	float fold = max(-normal.z, 0.0);
	normal.x += normal.x >= 0.0 ? -fold : fold;
	normal.y += normal.y >= 0.0 ? -fold : fold;
	return normalize(normal);
}

vec2 RayTexCoord(uint row, vec2 weights) {
	vec2 a = uintBitsToFloat(rayCorners.Data[row * 3u].xy);
	vec2 b = uintBitsToFloat(rayCorners.Data[row * 3u + 1u].xy);
	vec2 c = uintBitsToFloat(rayCorners.Data[row * 3u + 2u].xy);
	return a * (1.0 - weights.x - weights.y) + b * weights.x + c * weights.y;
}

// A material where its surface reads `uv`: a set of tiles has a row for each
// tile, ten across.
RayMaterial RayMaterialAt(uint material, vec2 uv) {
	RayMaterial held = rayMaterials.Data[material];
	uint tiles = floatBitsToUint(held.Values.w), rows = floatBitsToUint(held.Values.z);
	if (rows == 0u) return held;
	ivec2 tile = ivec2(floor(uv));
	if (tile.x < 0 || tile.x > 9 || tile.y < 0 || tile.y >= int(rows)) return held;
	return rayMaterials.Data[tiles + uint(tile.y * 10 + tile.x)];
}

// Bilinear by hand from texels, each image being its own size in its layer's
// corner: the same four texels and weights `GeometryScene` uses, so a cutout's
// edge is where the CPU finds it. `map` is what `RayLayers::MapOf` packs.
vec4 RayTexel(sampler2DArray layers, int map, vec2 uv, bool pixelated) {
	int layer = map & 511;
	ivec2 size = ivec2(map >> 9 & 2047, map >> 20 & 2047) + 1;
	vec2 turned = fract(uv);
	if (pixelated) return texelFetch(layers, ivec3(clamp(ivec2(turned * vec2(size)), ivec2(0), size - 1), layer), 0);
	vec2 at = turned * vec2(size) - 0.5, base = floor(at), part = at - base;
	ivec2 low = clamp((ivec2(base) + size) % size, ivec2(0), size - 1), high = (low + 1) % size;
	return mix(
		mix(texelFetch(layers, ivec3(low, layer), 0), texelFetch(layers, ivec3(high.x, low.y, layer), 0), part.x),
		mix(texelFetch(layers, ivec3(low.x, high.y, layer), 0), texelFetch(layers, ivec3(high, layer), 0), part.x),
		part.y);
}

vec2 RayCellCoordinate(RayMaterial material, vec2 uv) {
	return fract(uv) * material.Cell.x + material.Cell.yz;
}

// Whether a cutout has no surface here.
bool RayPasses(uint material, uint row, vec2 weights) {
	uint flags = floatBitsToUint(rayMaterials.Data[material].Tint.w);
	if ((flags & RAY_CUTOUT) == 0u) return false;
	vec2 uv = RayTexCoord(row, weights);
	RayMaterial held = RayMaterialAt(material, uv);
	float alpha = held.Maps.x < 0 ? 1.0 : RayTexel(colourLayers, held.Maps.x, RayCellCoordinate(held, uv), (flags & RAY_PIXELATED) != 0u).a;
	return alpha * held.Base.a < held.Emission.w;
}

// A mesh-space normal in the world.
vec3 RayWorldNormal(RayInstance held, vec3 normal) {
	return normalize(held.Rows[0].xyz * normal.x + held.Rows[1].xyz * normal.y + held.Rows[2].xyz * normal.z);
}
vec3 RayWorldNormal(uint instance, vec3 normal) {
	return RayWorldNormal(rayInstances.Data[instance], normal);
}

vec3 FlatNormal(SceneHit hit) {
	RayTriangle triangle = rayTriangles.Data[hit.Row];
	return RayWorldNormal(hit.Instance, cross(triangle.B.xyz - triangle.A.xyz, triangle.C.xyz - triangle.A.xyz));
}

// Takes off the light of a ray with `coverSums` what one surface on its way does. An image on a
// solid has other colours where the light leaves than where it came in, so the solid has the mean
// of it all through. Without one it takes its colour once, where the light comes in.
void SumCover(SceneHit hit, vec3 direction) {
	vec2 uv = RayTexCoord(hit.Row, hit.Weights);
	RayMaterial material = RayMaterialAt(hit.Material, uv);
	uint flags = floatBitsToUint(material.Tint.w);
	bool solid = (flags & RAY_SOLID) != 0u, imaged = material.Maps.x >= 0;
	uint within = floatBitsToUint(material.Values.z) == 0u ? floatBitsToUint(material.Values.w) : 0u;
	bool byMetres = solid && (!imaged || within != 0u);
	bool leaves = solid && dot(FlatNormal(hit), direction) > 0.0;
	coverBegins = min(coverBegins, hit.Distance);
	if (leaves && !byMetres) return;
	vec4 sampled = vec4(1.0);
	if (imaged && byMetres) {
		sampled = unpackUnorm4x8(within);
		sampled.rgb *= sampled.rgb;
	} else if (imaged) sampled = RayTexel(colourLayers, material.Maps.x, RayCellCoordinate(material, uv), (flags & RAY_PIXELATED) != 0u);
	float opacity = material.Surface.w;
	if ((flags & (RAY_ALPHA_MODE | RAY_CUTOUT)) == 1u) opacity *= sampled.a * material.Base.a;
	vec3 colour = material.Tint.rgb * sampled.rgb * material.Base.rgb * material.Surface.rgb;
	if (byMetres) {
		// What is not there takes nothing.
		vec3 takes = MetreTakes(colour, material.Cell.w) * (leaves ? -opacity : opacity);
		coverDepth -= takes * hit.Distance;
		coverOpen += takes;
		coverEnds = max(coverEnds, hit.Distance);
		if (leaves) return;
		colour = vec3(1.0);
	}
	coverLeft *= 1.0 - opacity + opacity * material.Values.y * colour;
}

// What all of those leave of the light of a ray that went `distance`.
vec3 CoverLeaves(float distance) {
	// A solid with no far side ends with the last of the others.
	float ends = distance < 1e29 ? distance : coverEnds;
	return coverLeft * exp(-max(coverDepth + max(coverOpen, vec3(0.0)) * ends, vec3(0.0)));
}

// `BVH_MAX_DEPTH` in Bvh.hpp keeps the scene's tree and a mesh's within this together.
const int RAY_STACK = 96;

// A leaf holds up to four triangles, `BVH_LEAF_SIZE` in Bvh.hpp, or one instance.
const uint RAY_COUNT_SHIFT = 29u, RAY_FIRST = (1u << RAY_COUNT_SHIFT) - 1u;
const uint RAY_NO_CHILD = 0xffffffffu;
// Further off than any box a ray enters.
const float RAY_MISSED = 3.4e38;

uint RayWord(RayNode node) {
	return floatBitsToUint(node.Low.w) | floatBitsToUint(node.High.w) << RAY_COUNT_SHIFT;
}

// Whether a ray of `mask` sees anything under a node. The rays towards lights and those that
// look for glass see few of a world's things, and go by all the others without a look at them.
bool RaySees(RayNode node, uint mask) {
	return (floatBitsToUint(node.High.w) >> 16 & mask) != 0u;
}

// Where a ray enters each child of a node, RAY_MISSED for one it does not or that is not
// there. `RayBox` for four at once: the scales are powers of two, so the sides come out as
// `WideNodes.cpp` checked them.
vec4 RayEnters(RayWide node, vec3 origin, vec3 inverse, float nearest, float farthest) {
	const uvec4 SHIFTS = uvec4(0u, 8u, 16u, 24u);
	vec3 scale = vec3(node.Origin.w, uintBitsToFloat(node.Low.w), uintBitsToFloat(node.High.w));
	vec4 enters = vec4(nearest), leaves = vec4(farthest);
	for (int axis = 0; axis < 3; ++axis) {
		precise vec4 low = node.Origin[axis] + scale[axis] * vec4(uvec4(node.Low[axis]) >> SHIFTS & 255u);
		precise vec4 high = node.Origin[axis] + scale[axis] * vec4(uvec4(node.High[axis]) >> SHIFTS & 255u);
		precise vec4 t0 = (low - origin[axis]) * inverse[axis], t1 = (high - origin[axis]) * inverse[axis];
		enters = max(enters, min(t0, t1));
		leaves = min(leaves, max(t0, t1));
	}
	bvec4 meets = lessThanEqual(enters - abs(enters) * 6e-7, leaves + abs(leaves) * 6e-7);
	return mix(vec4(RAY_MISSED), enters, bvec4(uvec4(meets) & uvec4(notEqual(node.Words, uvec4(RAY_NO_CHILD)))));
}

// Whether a place is in the box round the mesh of an instance.
bool InBoxOf(uint instance, vec3 place) {
	RayInstance held = rayInstances.Data[instance];
	RayWide node = meshNodes.Data[floatBitsToUint(held.Position.w) >> 1];
	vec3 offset = place - held.Position.xyz;
	vec3 scale = vec3(node.Origin.w, uintBitsToFloat(node.Low.w), uintBitsToFloat(node.High.w));
	for (int axis = 0; axis < 3; ++axis) {
		float at = dot(held.Rows[axis].xyz, offset) + held.Rows[axis].w - node.Origin[axis];
		uint low = 255u, high = 0u;
		for (int child = 0; child < 4; ++child) {
			if (node.Words[child] == RAY_NO_CHILD) continue;
			low = min(low, node.Low[axis] >> (8 * child) & 255u);
			high = max(high, node.High[axis] >> (8 * child) & 255u);
		}
		if (at < scale[axis] * float(low) || at > scale[axis] * float(high)) return false;
	}
	return true;
}

// Puts the nearer of two children first.
#define RAY_IN_ORDER(a, b) \
	if (enters.b < enters.a) { \
		enters.a##b = enters.b##a; \
		words.a##b = words.b##a; \
	}

// The nearest hit between `nearest` and `farthest`, or any with `any`, among
// instances sharing a bit of `mask`. At one distance the lower instance wins,
// then the lower triangle.
//
// One loop walks the scene's tree and the meshes' trees alike, a node each time round.
// Threads run in groups that wait for one another at a loop's end, so with a loop for
// the mesh inside the scene's, all would stand still while one of them is in a mesh.
bool TraceScene(vec3 origin, vec3 direction, float nearest, float farthest, uint mask, bool any, out SceneHit hit) {
	hit = SceneHit(farthest, 0u, 0u, 0u, 0u, vec2(0.0));
	bool found = false;
	vec3 inverse = RayInverse(direction);
	uint stack[RAY_STACK];
	float entries[RAY_STACK];
	int depth = 0;
	float entry;
	RayNode top = instanceNodes.Data[0];
	if (!RaySees(top, mask) || !RayBox(origin, inverse, top.Low.xyz, top.High.xyz, nearest, hit.Distance, entry)) return false;
	// A node's word, which its parent's reader has in hand: where its children or what it
	// holds begin, and in the top bits how many it holds, none for a node with children.
	uint word = RayWord(top);
	// The space of the tree the ray is in, and the instance whose mesh that is.
	vec3 from = origin, over = inverse;
	RayShear shear = RayShear(ivec3(0, 1, 2), vec3(0.0));
	uint inside = 0u, root = 0u, firstRow = 0u, firstMaterial = 0u;
	// With `coverSums`, whether light shines through that instance.
	bool covers = false;
	// Where that mesh's entries on the stack begin, or below zero in the scene's tree.
	int meshBegins = -1;
	while (true) {
		if (++raySteps > rayStepsMost) {
			raySpent = true;
			return found;
		}
		uint first = word & RAY_FIRST, count = word >> RAY_COUNT_SHIFT;
		bool goesOn = false;
		if (count == 0u && meshBegins >= 0) {
			RayWide node = meshNodes.Data[root + first];
			vec4 enters = RayEnters(node, from, over, nearest, hit.Distance);
			uvec4 words = node.Words;
			RAY_IN_ORDER(x, y)
			RAY_IN_ORDER(z, w)
			RAY_IN_ORDER(x, z)
			RAY_IN_ORDER(y, w)
			RAY_IN_ORDER(y, z)
			// The others wait on the stack, the furthest lowest.
			for (int child = 3; child > 0; --child) {
				if (enters[child] >= RAY_MISSED) continue;
				stack[depth] = words[child];
				entries[depth++] = enters[child];
			}
			word = words.x;
			goesOn = enters.x < RAY_MISSED;
		} else if (count == 0u) {
			RayNode left = instanceNodes.Data[first], right = instanceNodes.Data[first + 1u];
			float leftEntry, rightEntry;
			bool hitLeft = RaySees(left, mask) && RayBox(from, over, left.Low.xyz, left.High.xyz, nearest, hit.Distance, leftEntry);
			bool hitRight = RaySees(right, mask) && RayBox(from, over, right.Low.xyz, right.High.xyz, nearest, hit.Distance, rightEntry);
			bool leftFirst = hitLeft && (!hitRight || leftEntry <= rightEntry);
			if (hitLeft && hitRight) {
				stack[depth] = RayWord(leftFirst ? right : left);
				entries[depth++] = leftFirst ? rightEntry : leftEntry;
			}
			word = RayWord(leftFirst ? left : right);
			goesOn = hitLeft || hitRight;
		} else if (meshBegins >= 0) {
			for (uint item = 0u; item < count; ++item) {
				uint row = firstRow + first + item;
				RayTriangle triangle = rayTriangles.Data[row];
				float t;
				vec2 weights;
				if (!RayMeetsTriangle(from, shear, triangle.A.xyz, triangle.B.xyz, triangle.C.xyz, nearest, hit.Distance, t, weights)) continue;
				uint source = floatBitsToUint(triangle.A.w);
				bool nearer = t < hit.Distance || !found || inside < hit.Instance ||
					(inside == hit.Instance && source < hit.Triangle);
				uint material = firstMaterial + floatBitsToUint(triangle.B.w);
				if (!nearer || RayPasses(material, row, weights)) continue;
				if (covers) {
					SumCover(SceneHit(t, inside, row, source, material, weights), direction);
					if (max(coverLeft.r, max(coverLeft.g, coverLeft.b)) <= 0.0) return found;
					continue;
				}
				hit = SceneHit(t, inside, row, source, material, weights);
				found = true;
				if (any) return true;
			}
		} else {
			RayInstance instance = rayInstances.Data[first];
			if ((instance.Where.z & mask & RAY_ANY_HAZE) != 0u) {
				vec2 span = RayHazeSpan(instance, origin, direction);
				if (span.y > span.x) {
					RayMaterial leaves = rayMaterials.Data[instance.Where.y];
					float thick = leaves.Emission.w;
					// One plant, however many boxes meet where it is.
					float own = span.x <= 0.0 ? RayOwnPlant(leaves.Values.x, direction) : 0.0;
					if (hazeSums) {
						hazeOwn = max(hazeOwn, own);
						hazeDepth += thick * max(min(span.y, farthest) - span.x, 0.0);
						hazeBegins = min(hazeBegins, span.x);
						if (hazeDepth > HAZE_DARK) return found;
					} else {
						hazeMet = hazeMet || span.x < hit.Distance;
						float pick = float(RayHash(hazeSeed ^ first * 0x9e3779b9u)) * 2.3283064365386963e-10;
						float leaf = span.x - log(max(1.0 - pick, 1e-7)) / max(thick, 1e-7);
						if (own > 0.0 && float(RayHash(hazeSeed)) * 2.3283064365386963e-10 < own)
							leaf = min(leaf, min(OWN_PLANT_DEPTH / max(thick, 1e-7), span.y * 0.5));
						if (leaf < span.y && leaf < hit.Distance && leaf >= nearest) {
							hit = SceneHit(leaf, first, instance.Where.x, 0u, instance.Where.y, vec2(0.0));
							found = true;
							if (any) return true;
						}
					}
				}
			} else {
				if ((instance.Where.z & mask) != 0u && first != rayGoesBy) {
					precise vec3 offset = origin - instance.Position.xyz;
					precise vec3 start, along;
					for (int axis = 0; axis < 3; ++axis) {
						vec4 row = instance.Rows[axis];
						start[axis] = row.x * offset.x + row.y * offset.y + row.z * offset.z + row.w;
						along[axis] = row.x * direction.x + row.y * direction.y + row.z * direction.z;
					}
					from = start;
					over = RayInverse(along);
					shear = RayShearOf(along);
					inside = first;
					root = floatBitsToUint(instance.Position.w) >> 1;
					firstRow = instance.Where.x;
					firstMaterial = instance.Where.y;
					covers = coverSums && (instance.Where.z & RAY_SHADOW_BLENDED) != 0u;
					meshBegins = depth;
					word = 0u;
					goesOn = true;
				}
			}
		}
		if (goesOn) continue;
		// The nearest thing put off that may still hold something nearer.
		do {
			if (depth == meshBegins) {
				meshBegins = -1;
				from = origin;
				over = inverse;
			}
			if (depth == 0) return found;
			--depth;
		} while (entries[depth] * (1.0 - 1e-6) > hit.Distance);
		word = stack[depth];
	}
	return found;
}
