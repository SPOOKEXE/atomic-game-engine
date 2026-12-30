// Smooth ground as rays find it: its layers' colours, or the averages of their maps,
// over the weights the drawn ground has. Include after `ray-scene.glsl` and
// `path-scatter.glsl`.
//
// The row a ground triangle names heads those of its layers: `Base` is the anchor of
// `terrain-weights.glsl`, `Cell` its `Round`, and `Emission` has the height of the ground past the last
// triangle, how far from the camera the ground is as drawn, and how far off it is past
// that, a metre of the way. Layer `n` has row `n + 1` after it: its rule in `Cell`, `Base` and
// `Emission`, its colour and roughness in `Surface`, and its specular factor in `Values.x`.

uint groundHead;
#define TERRAIN_ANCHOR rayMaterials.Data[groundHead].Base
#define TERRAIN_ROUND rayMaterials.Data[groundHead].Cell
#define TERRAIN_RULE(index) \
	TerrainRule( \
		rayMaterials.Data[groundHead + 1u + uint(index)].Cell, rayMaterials.Data[groundHead + 1u + uint(index)].Base, \
		rayMaterials.Data[groundHead + 1u + uint(index)].Emission \
	)
#include "terrain-weights.glsl"

// Metres of ground a ray stands for, a metre of its way: a pixel's, and that of light
// off all of a surface's surroundings, which needs no small patches.
const float GROUND_SEEN = 0.002, GROUND_LIT = 0.02;
float groundSpread = GROUND_LIT;

// The colour and roughness at a place relative to the world's origin, and how strongly the
// ground reflects there, as `terrain.frag` draws it.
//
// `away` is its distance from the camera, by which far layers show, and `along` that
// from where the ray began.
vec4 GroundCover(uint head, vec3 place, vec3 normal, vec4 painted[4], float away, float along, out float strength) {
	groundHead = head;
	float width = along * groundSpread;
	uvec4 ids;
	vec4 weights;
	uint farId;
	float farShare;
	// Rays do not know the banks of rivers.
	TerrainWeightsWide(place, normal, painted, TERRAIN_NO_WORKS, 1e9, width, ids, weights, farId, farShare);
	weights /= weights.x + weights.y + weights.z + weights.w;
	vec4 cover = vec4(0.0);
	float factor = 0.0;
	for (int rank = 0; rank < 4; ++rank) {
		cover += rayMaterials.Data[head + 1u + ids[rank]].Surface * weights[rank];
		factor += rayMaterials.Data[head + 1u + ids[rank]].Values.x * weights[rank];
	}
	// The patches of `TerrainAt`.
	vec2 wrapped = place.xz + TERRAIN_ANCHOR.xz;
	float patches = TerrainNoise(wrapped, 8.0, width) * 0.35 + TerrainNoise(wrapped, 64.0, width) * 0.65;
	cover.rgb *= mix(0.78, 1.2, patches) * mix(vec3(1.08, 1.0, 0.86), vec3(0.92, 1.0, 1.02), TerrainNoise(wrapped, 512.0, width));
	if (farShare > 0.0) {
		float start = TERRAIN_RULE(farId).Height.w;
		vec4 far = rayMaterials.Data[head + 1u + farId].Surface;
		far.rgb *= mix(0.7, 1.25, TerrainNoise(wrapped, 16.0, width) * 0.5 + TerrainNoise(wrapped, 128.0, width) * 0.5);
		float share = farShare * smoothstep(start * 0.75, start * 1.25, away);
		cover = mix(cover, far, share);
		factor = mix(factor, rayMaterials.Data[head + 1u + farId].Values.x, share);
	}
	strength = TERRAIN_SPECULAR * factor;
	return cover;
}

Surface GroundSurface(SceneHit hit, vec3 origin, vec3 direction, vec3 eye) {
	RayTriangle triangle = rayTriangles.Data[hit.Row];
	Surface surface;
	surface.Flags = RAY_LAYERS;
	surface.Index = 1.5;
	surface.Thickness = 0.0;
	surface.Position = origin + direction * hit.Distance;
	surface.Away = hit.Distance;
	vec3 outward = RayWorldNormal(hit.Instance, cross(triangle.B.xyz - triangle.A.xyz, triangle.C.xyz - triangle.A.xyz));
	surface.Facing = dot(outward, direction) > 0.0 ? -outward : outward;
	vec3 parts = vec3(1.0 - hit.Weights.x - hit.Weights.y, hit.Weights), smoothed = vec3(0.0);
	vec4 painted[4] = vec4[4](vec4(0.0), vec4(0.0), vec4(0.0), vec4(0.0));
	for (uint corner = 0u; corner < 3u; ++corner) {
		uvec4 held = rayCorners.Data[hit.Row * 3u + corner];
		smoothed += RayUnpackNormal(held.z) * parts[corner];
		uint paint = uint(uintBitsToFloat(held.x));
		if (paint < 16u) painted[paint >> 2][paint & 3u] += parts[corner];
	}
	vec3 normal = dot(smoothed, smoothed) > 1e-8 ? RayWorldNormal(hit.Instance, smoothed) : outward;
	float strength;
	vec4 cover = GroundCover(hit.Material, surface.Position, normal, painted, distance(surface.Position, eye), hit.Distance, strength);
	if (dot(normal, surface.Facing) < 0.0) normal = -normal;
	float seen = dot(normal, -direction);
	if (seen < 1e-3) normal = normalize(normal - direction * (1e-3 - seen));
	surface.Normal = normal;
	surface.Albedo = cover.rgb;
	surface.Opacity = 1.0;
	float roughness = clamp(cover.a, 0.045, 1.0);
	surface.Alpha = roughness * roughness;
	surface.Metal = 0.0;
	// As `DrawnSurface` has it.
	surface.Base = vec3(0.04 * strength);
	surface.Grazing = clamp(50.0 * surface.Base.r, 0.0, 1.0);
	surface.Emission = vec3(0.0);
	surface.Passing = 0.0;
	surface.MirrorShare = 0.0;
#ifdef RAY_PLANTS
	surface.Through = 0.0;
#endif
	return surface;
}
