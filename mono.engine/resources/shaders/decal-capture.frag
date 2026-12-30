#version 450
#extension GL_GOOGLE_include_directive : require

// A projected decal in a picture the forward shaders drew: a mirror's, or a face of
// a wormhole's cube. Such a picture holds finished light and no surface images, so
// the painted point is lit here, by `picture-lighting.glsl`, and laid over what is
// there.
//
// The normal comes from the depth around the pixel. What the surface was made of is
// not known, so only a decal's colour and glow show: one that changes nothing but
// the normal, roughness or metalness is not seen in these pictures.

layout(location = 0) flat in uint inRow;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D depthImage;
layout(set = 2, binding = 1) uniform sampler2D receiverMask;
layout(set = 2, binding = 2) uniform sampler2D shadowImage;
#define WEATHER_SHADOW_SAMPLER_BINDING 3
#define DECAL_MAPS_BINDING 4
#define DECAL_ROWS_BINDING 9
#define CROWN_ROWS_BINDING 10
#include "decal-paint.glsl"
#include "scene-depth.glsl"

#include "picture-lighting.glsl"

vec3 PointAt(vec2 pixel, float depth) {
	vec2 within = (pixel - pass.Area.xy) / pass.Area.zw;
	vec4 at = pass.ClipToEye * vec4(within.x * 2.0 - 1.0, 1.0 - within.y * 2.0, depth, 1.0);
	return at.xyz / at.w;
}

// The step from `point` to the surface a pixel to one side, taken on the side that
// lies closer, so an edge does not bend the normal beside it.
vec3 StepAlong(ivec2 texel, ivec2 side, vec3 point) {
	ivec2 low = ivec2(pass.Area.xy), high = ivec2(pass.Area.xy + pass.Area.zw) - 1;
	ivec2 after = min(texel + side, high), before = max(texel - side, low);
	vec3 forward = PointAt(vec2(after) + 0.5, texelFetch(depthImage, after, 0).r) - point;
	vec3 back = point - PointAt(vec2(before) + 0.5, texelFetch(depthImage, before, 0).r);
	if (after == texel) return back;
	if (before == texel) return forward;
	return dot(forward, forward) < dot(back, back) ? forward : back;
}

void main() {
	DecalRow row = decals.rows[inRow];
	ivec2 texel = ivec2(gl_FragCoord.xy);
	float depth = texelFetch(depthImage, texel, 0).r;
	if (NothingDrawn(depth)) discard;
	vec3 point = PointAt(gl_FragCoord.xy, depth);
	vec3 local = DecalLocal(row, point, pass.Eye.xyz);
	if (pass.Eye.w > 0.5 && !DecalTakes(row, uint(texelFetch(receiverMask, texel, 0).r * 255.0 + 0.5), local))
		discard;
	if (!DecalReaches(local)) discard;

	vec3 across = cross(StepAlong(texel, ivec2(1, 0), point), StepAlong(texel, ivec2(0, 1), point));
	float size = length(across);
	if (size <= 0.0) discard;
	// Towards the eye, whichever way round the picture is.
	vec3 surface = across * (dot(across, point) > 0.0 ? -1.0 : 1.0) / size;
	float away = length(point);
	vec3 rightward = normalize(PointAt(gl_FragCoord.xy + vec2(1.0, 0.0), depth));
	vec3 downward = normalize(PointAt(gl_FragCoord.xy + vec2(0.0, 1.0), depth));
	vec3 stepX = OnPlane(vec3(0.0), rightward, point, surface, away) - point;
	vec3 stepY = OnPlane(vec3(0.0), downward, point, surface, away) - point;
	DecalPaint paint;
	if (!PaintDecal(row, local, surface, surface, stepX, stepY, paint)) discard;

	vec3 world = point + pass.Eye.xyz;
	vec3 normal = normalize(mix(surface, paint.Normal, paint.Opacity * row.Surface.z));
	// The forward shader's own values for a surface that names none.
	float roughness = mix(0.65, paint.Roughness, row.Emission.w);
	float metalness = mix(0.0, paint.Metalness, row.Emission.w);
	vec3 view = -point / away;
	vec3 lit = PictureLight(world, normal, surface, view, paint.Colour, roughness, metalness, 1.0, 1.0);
	float fog = PictureFog(away);
	float cover = paint.Opacity * row.Colour.w;
	outColour = vec4(
		ThroughAir(mix(lit, pass.FogColour.rgb, fog), world) * cover + paint.Emission * (paint.Opacity * (1.0 - fog)), cover
	);
}
