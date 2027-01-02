#version 450
#extension GL_GOOGLE_include_directive : require

// Paints the surface point behind each pixel of a decal's box, when the point is
// inside the box and the decal takes that kind of surface.
//
// Each surface image blends by the alpha of its own output, which is only a weight:
// the alpha channels of the images are not written.

layout(location = 0) flat in uint inRow;

layout(location = 0) out vec4 outAlbedo;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out vec4 outMaterial;
layout(location = 3) out vec4 outEmissive;

layout(set = 2, binding = 0) uniform sampler2D linearDepth;
// The normals as the geometry left them, before any decal.
layout(set = 2, binding = 1) uniform sampler2D surfaceNormal;
layout(set = 2, binding = 2) uniform sampler2D receiverMask;
#define DECAL_MAPS_BINDING 3
#define DECAL_ROWS_BINDING 8
#include "decal-paint.glsl"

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

vec3 Neighbour(vec2 pixel, vec3 point, vec3 normal, float depth) {
	return OnPlane(RayOrigin(pixel), RayDirection(pixel), point, normal, depth);
}

vec3 PointAt(ivec2 texel) {
	vec2 pixel = vec2(texel) + 0.5;
	return RayOrigin(pixel) + texelFetch(linearDepth, texel, 0).r * RayDirection(pixel);
}

// The step from `point` to the surface a pixel to one side, taken on the side that
// lies closer, so an edge does not bend the shape beside it.
vec3 StepAlong(ivec2 texel, ivec2 side, vec3 point) {
	ivec2 after = min(texel + side, textureSize(linearDepth, 0) - 1), before = max(texel - side, ivec2(0));
	vec3 forward = PointAt(after) - point, back = point - PointAt(before);
	if (after == texel) return back;
	if (before == texel) return forward;
	return dot(forward, forward) < dot(back, back) ? forward : back;
}

// Which way the surface itself faces, without the relief of its material.
vec3 ShapeNormal(ivec2 texel, vec3 point, vec3 surface) {
	vec3 across = cross(StepAlong(texel, ivec2(1, 0), point), StepAlong(texel, ivec2(0, 1), point));
	float size = length(across);
	return size > 0.0 ? across * (dot(across, surface) < 0.0 ? -1.0 : 1.0) / size : surface;
}

void main() {
	DecalRow row = decals.rows[inRow];
	ivec2 texel = ivec2(gl_FragCoord.xy);
	float depth = texelFetch(linearDepth, texel, 0).r;
	if (depth >= pass.Eye.w) discard;
	vec3 point = RayOrigin(gl_FragCoord.xy) + depth * RayDirection(gl_FragCoord.xy);
	vec3 local = DecalLocal(row, point, pass.Eye.xyz);
	if (pass.Flags.x > 0.5 && !DecalTakes(row, uint(texelFetch(receiverMask, texel, 0).r * 255.0 + 0.5), local))
		discard;
	if (!DecalReaches(local)) discard;
	vec4 stored = texelFetch(surfaceNormal, texel, 0);
	// Below a half the pixel already holds finished light and takes no paint.
	if (stored.a < 0.5) discard;
	vec3 surface = normalize(stored.xyz * 2.0 - 1.0);

	// A cover lies on the ground, and not on the blades that stand in it.
	if (stored.a < 0.9 && DecalHeightMix(row) > 0.0) discard;

	// A tiled picture is read by the way the surface lies. By its relief, it would be
	// read from another side at every bump.
	vec3 shape = DecalTile(row) > 0.0 ? ShapeNormal(texel, point, surface) : surface;
	vec3 stepX = Neighbour(gl_FragCoord.xy + vec2(1.0, 0.0), point, shape, depth) - point;
	vec3 stepY = Neighbour(gl_FragCoord.xy + vec2(0.0, 1.0), point, shape, depth) - point;
	DecalPaint paint;
	if (!PaintDecal(row, local, surface, shape, stepX, stepY, paint)) discard;

	outAlbedo = vec4(paint.Colour, paint.Opacity * row.Colour.w);
	outNormal = vec4(paint.Normal * 0.5 + 0.5, paint.Opacity * row.Surface.z);
	outMaterial = vec4(paint.Roughness, paint.Metalness, 0.0, paint.Opacity * row.Emission.w);
	// Added, over what glow is left where the decal's colour covers the surface.
	outEmissive = vec4(paint.Emission * paint.Opacity, paint.Opacity * row.Colour.w);
}
