// The world's real geometry for rays (R08): the buffers `RayScene` fills and
// the traversal `GeometryScene::Closest` mirrors term for term, so a ray finds
// the same hit on either side.
//
// Define RAY_SCENE_BUFFER as the first of its six storage buffer bindings in
// set 0, and RAY_SCENE_COLOUR as the sampler binding of the colour array, which
// cutouts read.

#include "ray-tests.glsl"

struct RayNode {
	vec4 Low;  // xyz minimum, w first child or item (bits)
	vec4 High; // xyz maximum, w item count, 0 for an inner node (bits)
};
// World to mesh space is `dot(Rows[i].xyz, p - Position.xyz) + Rows[i].w`.
struct RayInstance {
	vec4 Rows[3];
	vec4 Position; // w the mesh's first node (bits)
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
	vec4 Emission; // rgb radiance, w alpha cutoff
	vec4 Base;	   // the run's own colour
	vec4 Cell;	   // x scale and yz offset of the image in its sheet
	ivec4 Maps;	   // images: colour, normal, roughness, metalness; -1 for none
	ivec4 More;	   // images: emission, packed; roughness and metalness channels
	vec4 Values;   // specular factor, transmission, rows of tiles and the first (bits)
};

const uint RAY_ALPHA_MODE = 3u;
const uint RAY_MIRROR = 4u;
const uint RAY_CUTOUT = 8u;
const uint RAY_PIXELATED = 16u;
// Its triangles are in the light list, so a surface may be sampled directly.
const uint RAY_LISTED = 32u;
// A box of plants: `Emission.w` is how much leaf a cubic metre of it has.
const uint RAY_HAZE = 64u;
// Smooth ground: the row heads the rows of its layers, as `RayScene::SyncGround` lays
// them out.
const uint RAY_LAYERS = 128u;
#ifdef RAY_PLANTS
// A plant's mesh, with paint on its corners and a tint on its instances.
const uint RAY_PLANT = 256u;
#endif

layout(set = 0, binding = RAY_SCENE_BUFFER + 0, std430) readonly buffer RayInstanceNodes { RayNode Data[]; } instanceNodes;
layout(set = 0, binding = RAY_SCENE_BUFFER + 1, std430) readonly buffer RayInstances { RayInstance Data[]; } rayInstances;
layout(set = 0, binding = RAY_SCENE_BUFFER + 2, std430) readonly buffer RayMeshNodes { RayNode Data[]; } meshNodes;
layout(set = 0, binding = RAY_SCENE_BUFFER + 3, std430) readonly buffer RayTriangles { RayTriangle Data[]; } rayTriangles;
// xy texture coordinate (bits), z octahedral normal, w paint.
layout(set = 0, binding = RAY_SCENE_BUFFER + 4, std430) readonly buffer RayCorners { uvec4 Data[]; } rayCorners;
layout(set = 0, binding = RAY_SCENE_BUFFER + 5, std430) readonly buffer RayMaterials { RayMaterial Data[]; } rayMaterials;
layout(set = 0, binding = RAY_SCENE_COLOUR) uniform sampler2DArray colourLayers;

const uint RAY_CAMERA = 1u, RAY_BOUNCE = 2u, RAY_SHADOW = 4u;
const uint RAY_CAMERA_BLENDED = 8u, RAY_BOUNCE_BLENDED = 16u, RAY_SHADOW_BLENDED = 32u;
// Ground is in none of those, so whatever else traces does not meet it.
const uint RAY_GROUND = 128u;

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

// `BVH_MAX_DEPTH` in Bvh.hpp keeps both trees within this.
const int RAY_STACK = 48;

// The nearest hit between `nearest` and `farthest`, or any with `any`, among
// instances sharing a bit of `mask`. At one distance the lower instance wins,
// then the lower triangle.
bool TraceScene(vec3 origin, vec3 direction, float nearest, float farthest, uint mask, bool any, out SceneHit hit) {
	hit = SceneHit(farthest, 0u, 0u, 0u, 0u, vec2(0.0));
	bool found = false;
	vec3 inverse = RayInverse(direction);
	uint stack[RAY_STACK];
	float entries[RAY_STACK];
	int depth = 0;
	float entry;
	if (!RayBox(origin, inverse, instanceNodes.Data[0].Low.xyz, instanceNodes.Data[0].High.xyz, nearest, hit.Distance, entry)) return false;
	uint at = 0u;
	while (true) {
		RayNode node = instanceNodes.Data[at];
		uint first = floatBitsToUint(node.Low.w), count = floatBitsToUint(node.High.w);
		bool descended = false;
		if (count == 0u) {
			RayNode left = instanceNodes.Data[first], right = instanceNodes.Data[first + 1u];
			float leftEntry, rightEntry;
			bool hitLeft = RayBox(origin, inverse, left.Low.xyz, left.High.xyz, nearest, hit.Distance, leftEntry);
			bool hitRight = RayBox(origin, inverse, right.Low.xyz, right.High.xyz, nearest, hit.Distance, rightEntry);
			if (hitLeft && hitRight) {
				bool leftFirst = leftEntry <= rightEntry;
				stack[depth] = leftFirst ? first + 1u : first;
				entries[depth++] = leftFirst ? rightEntry : leftEntry;
				at = leftFirst ? first : first + 1u;
				descended = true;
			} else if (hitLeft || hitRight) {
				at = hitLeft ? first : first + 1u;
				descended = true;
			}
		} else if ((rayInstances.Data[first].Where.z & mask) != 0u) {
			RayInstance instance = rayInstances.Data[first];
			precise vec3 offset = origin - instance.Position.xyz;
			precise vec3 from, along;
			for (int axis = 0; axis < 3; ++axis) {
				vec4 row = instance.Rows[axis];
				from[axis] = row.x * offset.x + row.y * offset.y + row.z * offset.z + row.w;
				along[axis] = row.x * direction.x + row.y * direction.y + row.z * direction.z;
			}
			vec3 over = RayInverse(along);
			RayShear shear = RayShearOf(along);
			uint root = floatBitsToUint(instance.Position.w);
			uint innerStack[RAY_STACK];
			float innerEntries[RAY_STACK];
			int innerDepth = 0;
			uint inner = root;
			bool inside = RayBox(from, over, meshNodes.Data[root].Low.xyz, meshNodes.Data[root].High.xyz, nearest, hit.Distance, entry);
			while (inside) {
				RayNode mesh = meshNodes.Data[inner];
				uint meshFirst = floatBitsToUint(mesh.Low.w), meshCount = floatBitsToUint(mesh.High.w);
				if (meshCount == 0u) {
					uint leftNode = root + meshFirst;
					RayNode left = meshNodes.Data[leftNode], right = meshNodes.Data[leftNode + 1u];
					float leftEntry, rightEntry;
					bool hitLeft = RayBox(from, over, left.Low.xyz, left.High.xyz, nearest, hit.Distance, leftEntry);
					bool hitRight = RayBox(from, over, right.Low.xyz, right.High.xyz, nearest, hit.Distance, rightEntry);
					if (hitLeft && hitRight) {
						bool leftFirst = leftEntry <= rightEntry;
						innerStack[innerDepth] = leftFirst ? leftNode + 1u : leftNode;
						innerEntries[innerDepth++] = leftFirst ? rightEntry : leftEntry;
						inner = leftFirst ? leftNode : leftNode + 1u;
						continue;
					}
					if (hitLeft || hitRight) {
						inner = hitLeft ? leftNode : leftNode + 1u;
						continue;
					}
				}
				for (uint item = 0u; item < meshCount; ++item) {
					uint row = instance.Where.x + meshFirst + item;
					RayTriangle triangle = rayTriangles.Data[row];
					float t;
					vec2 weights;
					if (!RayMeetsTriangle(from, shear, triangle.A.xyz, triangle.B.xyz, triangle.C.xyz, nearest, hit.Distance, t, weights)) continue;
					uint source = floatBitsToUint(triangle.A.w);
					bool nearer = t < hit.Distance || !found || first < hit.Instance ||
						(first == hit.Instance && source < hit.Triangle);
					uint material = instance.Where.y + floatBitsToUint(triangle.B.w);
					if (!nearer || RayPasses(material, row, weights)) continue;
					hit = SceneHit(t, first, row, source, material, weights);
					found = true;
					if (any) return true;
				}
				inside = false;
				while (innerDepth > 0) {
					--innerDepth;
					if (innerEntries[innerDepth] * (1.0 - 1e-6) > hit.Distance) continue;
					inner = innerStack[innerDepth];
					inside = true;
					break;
				}
			}
		}
		if (descended) continue;
		bool waiting = false;
		while (depth > 0) {
			--depth;
			if (entries[depth] * (1.0 - 1e-6) > hit.Distance) continue;
			at = stack[depth];
			waiting = true;
			break;
		}
		if (!waiting) return found;
	}
	return found;
}

// The part of a ray inside the box of plants it hit: from where, and for how long.
// Nothing for the far side of a box the ray came into from outside, which its near
// side has answered for.
vec2 RayHazeSpan(uint held, float hit, vec3 origin, vec3 direction) {
	RayInstance instance = rayInstances.Data[held];
	vec3 offset = origin - instance.Position.xyz, from, along;
	for (int axis = 0; axis < 3; ++axis) {
		from[axis] = dot(instance.Rows[axis].xyz, offset) + instance.Rows[axis].w;
		along[axis] = dot(instance.Rows[axis].xyz, direction);
	}
	vec3 over = RayInverse(along), one = (-0.5 - from) * over, two = (0.5 - from) * over;
	vec3 low = min(one, two), high = max(one, two);
	float enters = max(low.x, max(low.y, low.z)), leaves = min(high.x, min(high.y, high.z));
	if (enters <= 0.0) return vec2(0.0, max(leaves, 0.0));
	return abs(hit - enters) <= abs(hit - leaves) ? vec2(enters, max(leaves - enters, 0.0)) : vec2(hit, 0.0);
}

// A mesh-space normal in the world.
vec3 RayWorldNormal(uint instance, vec3 normal) {
	RayInstance held = rayInstances.Data[instance];
	return normalize(held.Rows[0].xyz * normal.x + held.Rows[1].xyz * normal.y + held.Rows[2].xyz * normal.z);
}
