#version 450
#extension GL_GOOGLE_include_directive : require

// Paints the surface point behind each pixel of a decal's box, when the point is
// inside the box and the decal takes that kind of surface.
//
// Each surface image blends by the alpha of its own output, which is only a weight:
// the alpha channels of the images are not written.

#include "decal.glsl"

layout(location = 0) flat in uint inRow;

layout(location = 0) out vec4 outAlbedo;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out vec4 outMaterial;
layout(location = 3) out vec4 outEmissive;

layout(set = 2, binding = 0) uniform sampler2D linearDepth;
// The normals as the geometry left them, before any decal.
layout(set = 2, binding = 1) uniform sampler2D surfaceNormal;
layout(set = 2, binding = 2) uniform sampler2D receiverMask;
layout(set = 2, binding = 3) uniform sampler2D colourMap;
layout(set = 2, binding = 4) uniform sampler2D normalMap;
layout(set = 2, binding = 5) uniform sampler2D roughnessMap;
layout(set = 2, binding = 6) uniform sampler2D metalnessMap;
layout(set = 2, binding = 7) uniform sampler2D emissiveMap;

layout(set = 2, binding = 8, std430) readonly buffer Decals {
	DecalRow rows[];
} decals;

layout(set = 3, binding = 0) uniform Pass {
	// The surface point relative to the eye, by pixel and linear depth. See
	// `PixelRays`.
	vec4 Origin[3];
	vec4 Direction[3];
	// xyz: the eye. w: the depth that means no surface.
	vec4 Eye;
	// x: 1 when the receiver mask holds this view.
	vec4 Flags;
} pass;

vec3 RayOrigin(vec2 pixel) {
	return pass.Origin[0].xyz + pixel.x * pass.Origin[1].xyz + pixel.y * pass.Origin[2].xyz;
}

vec3 RayDirection(vec2 pixel) {
	return pass.Direction[0].xyz + pixel.x * pass.Direction[1].xyz + pixel.y * pass.Direction[2].xyz;
}

// The point a neighbouring pixel sees on the plane through `point`. Edge-on, where
// the plane runs away, it stays within a few times the pixel's own depth.
vec3 OnPlane(vec2 pixel, vec3 point, vec3 normal, float depth) {
	vec3 origin = RayOrigin(pixel);
	vec3 direction = RayDirection(pixel);
	float toward = dot(direction, normal);
	float at = abs(toward) > 1.0e-6 ? dot(point - origin, normal) / toward : depth;
	return origin + direction * clamp(at, depth * 0.5, depth * 2.0);
}

void main() {
	DecalRow row = decals.rows[inRow];
	ivec2 texel = ivec2(gl_FragCoord.xy);
	float depth = texelFetch(linearDepth, texel, 0).r;
	if (depth >= pass.Eye.w) discard;
	vec3 point = RayOrigin(gl_FragCoord.xy) + depth * RayDirection(gl_FragCoord.xy);
	vec3 inside = point - (row.Centre.xyz - pass.Eye.xyz);
	vec3 local = vec3(
		dot(inside, row.AxisX.xyz) / row.AxisX.w,
		dot(inside, row.AxisY.xyz) / row.AxisY.w,
		dot(inside, row.AxisZ.xyz) / row.AxisZ.w
	);
	vec3 away = abs(local);
	if (max(away.x, max(away.y, away.z)) >= 1.0) discard;

	if (pass.Flags.x > 0.5) {
		uint receiver = uint(texelFetch(receiverMask, texel, 0).r * 255.0 + 0.5);
		if ((row.Classes[receiver >> 5u] & (1u << (receiver & 31u))) == 0u) discard;
	}
	vec4 stored = texelFetch(surfaceNormal, texel, 0);
	// Below a half the pixel already holds finished light and takes no paint.
	if (stored.a < 0.5) discard;
	vec3 surface = normalize(stored.xyz * 2.0 - 1.0);
	// `LookVector` points out of the surface the decal is meant for.
	vec3 outward = -row.AxisZ.xyz;

	float opacity = row.Centre.w * smoothstep(row.Fades.w, row.Fades.z, dot(surface, outward));
	opacity *= clamp((1.0 - away.z) / max(row.Fades.x, 1.0e-4), 0.0, 1.0);
	if (opacity <= 0.0) discard;

	// How far the picture moves over a pixel, from the surface's own plane. Screen
	// derivatives would jump where two surfaces meet and show a seam there.
	vec3 stepX = OnPlane(gl_FragCoord.xy + vec2(1.0, 0.0), point, surface, depth) - point;
	vec3 stepY = OnPlane(gl_FragCoord.xy + vec2(0.0, 1.0), point, surface, depth) - point;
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
	if (opacity <= 0.0) discard;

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

	outAlbedo = vec4(colour.rgb, opacity * row.Colour.w);
	outNormal = vec4(normal * 0.5 + 0.5, opacity * row.Surface.z);
	outMaterial = vec4(clamp(roughness, 0.045, 1.0), clamp(metalness, 0.0, 1.0), 0.0, opacity * row.Emission.w);
	// Added, over what glow is left where the decal's colour covers the surface.
	outEmissive = vec4(emission * opacity, opacity * row.Colour.w);
}
