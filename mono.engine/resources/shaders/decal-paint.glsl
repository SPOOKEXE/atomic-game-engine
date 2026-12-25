// What one projected decal makes of one surface point: how much of it shows there,
// and the colour, normal, roughness, metalness and emission it brings.
//
// `decal.frag` writes the answer to the surface images. `decal-capture.frag` lights
// it, for pictures that have none. The includer defines DECAL_MAPS_BINDING, the
// first of five samplers, and DECAL_ROWS_BINDING.

#include "decal.glsl"

layout(set = 2, binding = DECAL_MAPS_BINDING) uniform sampler2D colourMap;
layout(set = 2, binding = DECAL_MAPS_BINDING + 1) uniform sampler2D normalMap;
layout(set = 2, binding = DECAL_MAPS_BINDING + 2) uniform sampler2D roughnessMap;
layout(set = 2, binding = DECAL_MAPS_BINDING + 3) uniform sampler2D metalnessMap;
layout(set = 2, binding = DECAL_MAPS_BINDING + 4) uniform sampler2D emissiveMap;

layout(set = 2, binding = DECAL_ROWS_BINDING, std430) readonly buffer Decals {
	DecalRow rows[];
} decals;

struct DecalPaint {
	vec3 Colour;
	float Opacity;
	vec3 Normal;
	float Roughness;
	float Metalness;
	vec3 Emission;
};

// Where a point relative to the eye is in the box, each axis -1 to 1.
vec3 DecalLocal(DecalRow row, vec3 point, vec3 eye) {
	vec3 inside = point - (row.Centre.xyz - eye);
	return vec3(
		dot(inside, row.AxisX.xyz) / row.AxisX.w,
		dot(inside, row.AxisY.xyz) / row.AxisY.w,
		dot(inside, row.AxisZ.xyz) / row.AxisZ.w
	);
}

bool DecalReaches(vec3 local) {
	vec3 away = abs(local);
	return max(away.x, max(away.y, away.z)) < 1.0;
}

// Whether the decal takes what a mark of `DecalReceiverPlan` stands for: a receiver
// class, and a high bit on ground that may be off its true place. There the point is
// moved along the box by as much as it may be off, towards the middle.
bool DecalTakes(DecalRow row, uint mark, inout vec3 local) {
	uint receiver = mark & 127u;
	if (mark > 127u) local.z = sign(local.z) * max(abs(local.z) - DecalSlack(row) / row.AxisZ.w, 0.0);
	return (row.Classes[receiver >> 5u] & (1u << (receiver & 31u))) != 0u;
}

// The point the ray from `origin` along `direction` sees on the plane through
// `point`. Edge-on, where the plane runs away, it stays within a few times the
// depth `point` has on its own ray.
vec3 OnPlane(vec3 origin, vec3 direction, vec3 point, vec3 normal, float depth) {
	float toward = dot(direction, normal);
	float at = abs(toward) > 1.0e-6 ? dot(point - origin, normal) / toward : depth;
	return origin + direction * clamp(at, depth * 0.5, depth * 2.0);
}

// Paints a point inside the box.
//
// @param surface      The surface's normal there.
// @param stepX, stepY How far the surface moves over a pixel. From its own plane,
//                     because screen derivatives jump where two surfaces meet and
//                     would show a seam there.
// @return false when nothing of the decal shows.
bool PaintDecal(DecalRow row, vec3 local, vec3 surface, vec3 stepX, vec3 stepY, out DecalPaint paint) {
	vec3 away = abs(local);
	// `LookVector` points out of the surface the decal is meant for.
	vec3 outward = -row.AxisZ.xyz;
	float opacity = row.Centre.w * smoothstep(row.Fades.w, row.Fades.z, dot(surface, outward));
	opacity *= clamp((1.0 - away.z) / max(row.Fades.x, 1.0e-4), 0.0, 1.0);
	if (opacity <= 0.0) return false;

	vec2 localX = vec2(dot(stepX, row.AxisX.xyz) / row.AxisX.w, dot(stepX, row.AxisY.xyz) / row.AxisY.w);
	vec2 localY = vec2(dot(stepY, row.AxisX.xyz) / row.AxisX.w, dot(stepY, row.AxisY.xyz) / row.AxisY.w);

	// The outline fades over a pixel at least, so it has no stairs.
	if (row.Cell.w > 0.5) {
		float reach = length(local.xy);
		vec2 radial = reach > 1.0e-4 ? local.xy / reach : vec2(1.0, 0.0);
		float footprint = length(vec2(dot(localX, radial), dot(localY, radial)));
		opacity *= clamp((1.0 - reach) / max(row.Fades.y, footprint), 0.0, 1.0);
	} else {
		vec2 footprint = vec2(length(vec2(localX.x, localY.x)), length(vec2(localX.y, localY.y)));
		vec2 edge = clamp((1.0 - away.xy) / max(vec2(row.Fades.y), footprint), 0.0, 1.0);
		opacity *= edge.x * edge.y;
	}

	// The picture is read by someone looking along the box's +Z, whose right is -X.
	vec2 flat01 = 0.5 - 0.5 * local.xy;
	vec2 cell = flat01 * row.Cell.x + row.Cell.yz;
	vec2 cellX = -0.5 * localX * row.Cell.x;
	vec2 cellY = -0.5 * localY * row.Cell.x;
	// Stay clear of the next frame of a sheet by half of what the filter reads.
	if (row.Cell.x < 1.0) {
		vec2 room = min(0.5 * (abs(cellX) + abs(cellY)) + 0.002 * row.Cell.x, vec2(0.5 * row.Cell.x));
		cell = clamp(cell, row.Cell.yz + room, row.Cell.yz + row.Cell.x - room);
	}
	uint maps = row.Maps.x;

	vec4 colour = vec4(row.Colour.rgb, 1.0);
	if ((maps & DECAL_COLOUR_MAP) != 0u) colour *= textureGrad(colourMap, cell, cellX, cellY);
	opacity *= colour.a;
	if (opacity <= 0.0) return false;

	vec3 normal = normalize(mix(surface, outward, row.Surface.w));
	if ((maps & DECAL_NORMAL_MAP) != 0u) {
		vec3 mapped = textureGrad(normalMap, cell, cellX, cellY).xyz * 2.0 - 1.0;
		// The picture's right and up, laid into the surface.
		vec3 right = -row.AxisX.xyz - normal * dot(normal, -row.AxisX.xyz);
		right = dot(right, right) > 1.0e-8 ? normalize(right) : -row.AxisX.xyz;
		normal = normalize(right * mapped.x + cross(normal, right) * mapped.y + normal * mapped.z);
	}
	float roughness = row.Surface.x;
	float metalness = row.Surface.y;
	if ((maps & DECAL_ROUGHNESS_MAP) != 0u) roughness *= textureGrad(roughnessMap, cell, cellX, cellY).r;
	if ((maps & DECAL_METALNESS_MAP) != 0u) metalness *= textureGrad(metalnessMap, cell, cellX, cellY).r;
	vec3 emission = row.Emission.rgb;
	if ((maps & DECAL_EMISSIVE_MAP) != 0u) emission *= textureGrad(emissiveMap, cell, cellX, cellY).rgb;

	paint.Colour = colour.rgb;
	paint.Opacity = opacity;
	paint.Normal = normal;
	paint.Roughness = clamp(roughness, 0.045, 1.0);
	paint.Metalness = clamp(metalness, 0.0, 1.0);
	paint.Emission = emission;
	return true;
}
